#include "app/BroadcastSchedule.h"
#include "app/RdsAfFollower.h"
#include "app/ScanPolicy.h"
#include "app/SigMfImport.h"
#include "core/WavRecorder.h"
#include "dsp/AnalysisBank.h"
#include "dsp/BurstDetector.h"
#include "dsp/LoadGuard.h"
#include "dsp/ProtocolSlice.h"
#include "dsp/ReferenceCanceller.h"
#include "dsp/Subtone.h"
#include "radio/P25Control.h"
#include "radio/Navigation.h"
#include <QTemporaryDir>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <limits>
#include <random>
using namespace sdrx;

TEST_CASE("Preroll larger than live queue and live tail form one exact SigMF stream","[workflows]") {
    QTemporaryDir tmp; auto path=std::filesystem::path(tmp.filePath("capture.sigmf-data").toStdWString());
    Preroll pre; std::vector<cf32> block(4096); constexpr int blocks=550; constexpr double rate=1024000;
    auto rf=[](int j) {return RfBlockState{95e6,0,1800000000000000000LL+4000000LL*j};};
    for(int j=0;j<blocks;++j) {std::fill(block.begin(),block.end(),cf32(j,-j));pre.append(block.data(),block.size(),rate,10,rf(j));}
    REQUIRE(pre.seconds()==Catch::Approx(2.2)); WavRecorder writer;
    REQUIRE(writer.start(path,rate,2,95e6,{},pre.take())); REQUIRE(pre.seconds()==0);
    std::fill(block.begin(),block.end(),cf32(-3,4)); REQUIRE(writer.pushIq(block.data(),block.size(),rf(blocks))); writer.stop();
    REQUIRE(writer.lastError().empty()); SigMfMetadata meta; QString why;
    REQUIRE(loadSigMfMetadata(tmp.filePath("capture.sigmf-meta"),meta,&why)); REQUIRE(meta.select(-1,0));
    RawIqSource source(meta.dataPath,meta.settings,false,false); REQUIRE(source.isOpen());
    for(int j=0;j<=blocks;++j) { REQUIRE(source.read(block.data(),block.size())==4096);
        const auto expected=j==blocks?cf32(-3,4):cf32(j,-j); REQUIRE(std::all_of(block.begin(),block.end(),[&](auto x){return x==expected;})); }
    QFile metadata(tmp.filePath("capture.sigmf-meta")); REQUIRE(metadata.open(QIODevice::ReadOnly)); REQUIRE(metadata.readAll().contains("1800000000000000000"));
    pre.append(block.data(),4096,rate,10,rf(0)); pre.append(block.data(),4096,rate,10,rf(2)); REQUIRE(pre.seconds()==Catch::Approx(.004));
    pre.clear(); auto a=rf(0),b=a; *b.deviceTimeNs+=68267; // 4096 frames at 60 MSa/s, Unix-sized ns epoch
    pre.append(block.data(),4096,60e6,10,a); pre.append(block.data(),4096,60e6,10,b); REQUIRE(pre.seconds()==Catch::Approx(8192./60e6));
}
TEST_CASE("UTC schedule honors midnight, effective dates and last good data","[workflows]") {
    BroadcastSchedule db; REQUIRE(db.parse("kHz;Time;Days;ITU;Station;Lng;Target;Remarks;P;Start;Stop;\n6000;2300-0100;Fr;TST;Fixture;E;;A;6;0412;0412;\n6000;0000-2400;;TST;Inactive;E;;;8;;;\n"));
    auto query=[&](const char* utc){return db.active(QDateTime::fromString(utc,Qt::ISODate),5.99e6,6.01e6);};
    REQUIRE(query("2026-12-05T00:59:00Z").size()==1); REQUIRE(query("2026-12-05T01:00:00Z").empty()); REQUIRE(query("2026-12-04T00:55:00Z").empty());
    REQUIRE_FALSE(db.parse("<!DOCTYPE html>")); REQUIRE(db.size()==1); REQUIRE(BroadcastSchedule::season(QDate(2027,1,1))=="b26");
}
TEST_CASE("Burst clustering detects two new peaks but ignores baseline carriers and DC","[workflows]") {
    SpectrumFrame f; f.sampleRate=2e6; f.centerFrequency=100e6; f.db.assign(2048,-100);f.db[82]=-48;f.db[1024]=-1;
    BurstDetector d; d.observe(f,12500,14,0); REQUIRE(d.rising.empty());
    f.db[520]=f.db[521]=-43; f.db[1300]=-47;d.observe(f,12500,14,.6);REQUIRE(d.rising.size()==2);
    d.observe(f,12500,14,.7);REQUIRE(d.rising.empty()); REQUIRE(d.present.size()==3);
}
TEST_CASE("FFT guard backs off quickly and recovers with hysteresis","[workflows]") {
    LoadGuard g;for(int j=0;j<4;++j)g.observe(true);REQUIRE(g.fps(30)==4);for(int j=0;j<9;++j)g.observe(false);REQUIRE(g.level==2);
    for(int j=0;j<11;++j)g.observe(false);REQUIRE(g.level==0);REQUIRE(g.fps(0)==0);
}
TEST_CASE("FFT scan skipping checks the selected sideband and keeps transient peaks", "[fft][workflows]") {
    SpectrumFrame frame;
    frame.db.assign(1024, -100);
    frame.maxDb = frame.db;
    const auto quiet = [&](std::string_view mode, double offset = 0) {
        return ScanPolicy::quietPassband(frame.peakInput(), 102400, offset, 3000, mode, -100);
    };
    REQUIRE(quiet("USB"));
    REQUIRE_FALSE(quiet("USB", 50000));
    frame.maxDb[512 + 24] = -75; // +2400 Hz in an earlier trace of the UI batch
    REQUIRE_FALSE(quiet("USB"));
    REQUIRE(quiet("LSB"));
    REQUIRE(quiet("AM"));
    frame.maxDb[512 - 25] = -91;
    REQUIRE_FALSE(quiet("LSB"));
    frame.maxDb[512] = std::numeric_limits<float>::quiet_NaN();
    REQUIRE_FALSE(quiet("AM"));
}
TEST_CASE("Slow spectra do not repeatedly trigger burst capture for a continuous carrier","[fft][workflows]") {
    SpectrumFrame frame;
    frame.sampleRate = 1024000;
    frame.centerFrequency = 94770000;
    frame.db.assign(4096, -100);
    frame.db[2700] = -40;
    BurstDetector detector;
    for (double seconds : {0., 4.096, 8.192}) {
        detector.observe(frame, 12500, 14, seconds);
        REQUIRE(detector.present.size() == 1);
        REQUIRE(detector.rising.empty());
    }
    frame.db[2700] = -100;
    detector.observe(frame, 12500, 14, 12.288);
    REQUIRE(detector.present.empty());
    frame.db[2700] = -40;
    detector.observe(frame, 12500, 14, 16.384);
    REQUIRE(detector.rising.size() == 1);
}
TEST_CASE("Polyphase bank separates positive and negative bin tones across chunks","[workflows]") {
    AnalysisBank b; std::vector<cf32> iq(8192);for(size_t n=0;n<iq.size();++n)iq[n]=std::polar(.7f,float(kTwoPi*5*n/32)) + std::polar(.25f,float(-kTwoPi*9*n/32));
    int rows=0; auto sink=[&](const auto& bins){if(++rows<=20)return;REQUIRE(std::abs(bins[5])==Catch::Approx(.7).margin(.002));REQUIRE(std::abs(bins[23])==Catch::Approx(.25).margin(.002));REQUIRE(std::abs(bins[6])<.001);};
    b.process(std::span(iq).first(77),sink); b.process(std::span(iq).subspan(77),sink); REQUIRE(rows==256);
}
TEST_CASE("Slicer finds baud and alternating preamble in OOK and FSK","[workflows]") {
    for(bool fsk:{false,true}) { std::vector<cf32> iq;double phase=0;std::string bits="000010101010101011001101011101000";
        for(char bit:bits) for(int j=0;j<20;++j) {phase+=bit=='1'?.3:-.2;iq.push_back(std::polar((fsk||bit=='1')?.8f:.1f,float(phase)));}
        auto s=sliceProtocol(iq,24000,fsk,.5,0);REQUIRE(s.baud==Catch::Approx(1200));REQUIRE(s.bits==bits);REQUIRE(s.preamble>=0);
    }
}
TEST_CASE("Coherent noise-reference cancellation preserves independent wanted signal","[workflows]") {
    ReferenceCanceller c;std::mt19937 rng(43);std::normal_distribution<float> noise(0,.3f);
    std::vector<cf32> primary(8000),ref(8000),wanted(8000);double before=0,after=0,kept=0;
    for(int i=0;i<8000;++i){ref[i]={noise(rng),noise(rng)};wanted[i]=std::polar(.1f,float(.18*i));primary[i]=wanted[i]+cf32(.6f,.4f)*ref[i];if(i>3000)before+=std::norm(primary[i]-wanted[i]);}
    c.process(primary.data(),ref.data(),primary.size());for(int i=3001;i<8000;++i){after+=std::norm(primary[i]-wanted[i]);kept+=(primary[i]*std::conj(wanted[i])).real();}
    REQUIRE(after<before*.02);REQUIRE(kept>45);
}
TEST_CASE("NFM CTCSS and standard D023N discriminator fixtures","[workflows]") {
    REQUIRE(SubtoneGate::dcsWord(0023)==0x763813); std::vector<float> x(48000);
    for(int i=0;i<48000;++i)x[i]=float(std::sin(kTwoPi*i*100/48000)); SubtoneGate gate;
    REQUIRE(gate.process(*Subtone::parse("100.0"),48000,x));REQUIRE_FALSE(gate.process(*Subtone::parse("123.0"),48000,x));
    for(int i=0;i<48000;++i)x[i]= ((0x763813>>(int(i*134.4/48000)%23))&1)?1.f:-1.f;
    REQUIRE(gate.process(*Subtone::parse("D023N"),48000,x)); REQUIRE_FALSE(gate.process(*Subtone::parse("D023I"),48000,x));
}
TEST_CASE("C4FM FDMA control IF yields mapped talkgroup grant from two CRC-valid TSDUs","[workflows]") {
    radio::P25Control receiver(19200);std::vector<cf32> iq;double phase=0;
    auto symbol=[&](int dibit){const int levels[]{600,1800,-600,-1800};for(int i=0;i<4;++i){phase+=kTwoPi*levels[dibit]/19200;iq.push_back(std::polar(1.f,float(phase)));}};
    auto unit=[&](const char* encoded){QByteArray sync=QByteArray::fromHex("5575f5ff77ff2937");std::vector<int> d;
        for(unsigned char b:sync)for(int j=6;j>=0;j-=2)d.push_back((b>>j)&3);
        d.resize(56,0);for(char c:std::string(encoded)){auto x=c<='9'?c-'0':c-'a'+10;d.push_back(x>>2);d.push_back(x&3);}
        d.resize(175,0);for(size_t i=0;i<d.size();++i){symbol(d[i]);if(i%35==34)symbol(1);}};
    for(int i=0;i<30;++i)symbol(0);
    unit("1e22229d8f2fe42c2222785f682e2212d82b4b2222ac452eb");
    unit("12222229220be922cc2122230222e02a2228e2222e2a22c8c");
    std::vector<radio::VoiceGrant> grants;
    for(size_t n=0;n<iq.size();n+=71)receiver.feed(std::span(iq).subspan(n,std::min<size_t>(71,iq.size()-n)),[&](auto g){grants.push_back(g);});
    REQUIRE_FALSE(grants.empty());REQUIRE(grants.back().group==42);REQUIRE(grants.back().hz==double(0x019bfcc0)*5+20*1250);
}

TEST_CASE("RDS AF validates fresh identity and returns from an unmatched candidate", "[rds][workflows]") {
    RdsAfFollower policy;
    RdsStatus r; r.tunedHz=95000000; r.pi=42; r.synced=true; r.goodGroups=4; r.afKhz={95000,96000};
    REQUIRE_FALSE(policy.update(0,95000000,r,-40));
    REQUIRE_FALSE(policy.update(100,95000000,r,-55));
    REQUIRE(policy.update(2200,95000000,r,-55)==96000000);
    REQUIRE_FALSE(policy.update(2500,96000000,r,-38)); // stale snapshot
    r.tunedHz=96000000; r.pi=99;
    REQUIRE(policy.update(2900,96000000,r,-38)==95000000);
    r.tunedHz=95000000; r.pi=42;
    REQUIRE_FALSE(policy.update(34000,95000000,r,-55));
    REQUIRE(policy.update(36200,95000000,r,-55)==96000000);
    r.tunedHz=96000000;
    REQUIRE_FALSE(policy.update(37200,96000000,r,-43));
    REQUIRE_FALSE(policy.probing());
}

TEST_CASE("Historical TLE match chooses the closest valid epoch of the requested satellite", "[aptmap]") {
    const QString first="1 00005U 58002B   00179.78495062  .00000023  00000-0  28098-4 0  4753";
    const QString second="2 00005  34.2682 348.7242 1859667 331.7664  19.3264 10.82419157413667";
    auto older=first; older.replace("00179", "00178"); older[68]='2';
    auto utc=QDateTime::fromString("2000-06-27T18:50:19Z",Qt::ISODate);
    const QString archive=older+'\n'+second+'\n'+first+'\n'+second;
    REQUIRE(radio::matchTleEpoch(archive,5,utc)["tle"].toString()==first+'\n'+second);
    REQUIRE(radio::matchTleEpoch(archive,12345,utc).contains("error"));
    REQUIRE(radio::matchTleEpoch(archive,5,utc.addDays(-1))["tle"].toString()==older+'\n'+second);
}
