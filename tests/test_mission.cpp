// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/IqHistory.h"
#include "DscTestWords.h"
#include <QFile>
#include <QtEndian>
#include <cstdlib>
#include "radio/SignalAnalysis.h"
#include "radio/NativeChannel.h"
#include "radio/Transmit.h"
#include "dsp/Constellation.h"
#include <catch2/catch_test_macros.hpp>
#include <QJsonDocument>
#include <algorithm>
#include <cmath>
#include <random>

using namespace sdrx;
using namespace sdrx::radio;
namespace {
constexpr double rf=100e6,rate=48000;
cf32 tone(double cycles) {return cf32(std::polar(1.,kTwoPi*cycles));}
std::string describe(const QVariantMap& value) {
    return QJsonDocument::fromVariant(value).toJson(QJsonDocument::Compact).toStdString();
}
}

TEST_CASE("Survey isolates an off-center AM carrier beside a stronger station and merges CFAR hits","[mission][survey]") {
    constexpr double fs=192000;
    std::mt19937 gen(472);
    std::normal_distribution<float> noise(0,.004f);
    std::vector<cf32> x(160000);
    for (std::size_t i=0;i<x.size();++i) {
        const double t=i/fs;
        const float envelope=float(.09*(1+.5*std::cos(kTwoPi*790*t)));
        x[i]=.6f*tone(46000*t)+envelope*tone(-35105.4*t)+cf32(noise(gen),noise(gen));
    }
    const SurveyPeak hits[]={{rf-35100,200,-21,35,20,8},{rf+28000,90,-37,18,20,4},
                             {rf+96000,1500,-12,40,20,7},{rf-9000,200,-90,8,20,3}};
    const auto peaks=findSignals(x,fs,rf,14,hits);
    REQUIRE(peaks.size()==3);
    CHECK(std::abs(peaks[0].hz-rf-46000)<15);
    CHECK(std::abs(peaks[1].hz-rf+35105.4)<20);
    CHECK(peaks[1].windows==8);
    CHECK(peaks[2].windows==4);
    const auto result=identifySignal(x,fs,rf,{rf-35000,6000});
    INFO(describe(result));
    CHECK(result["modulation"]=="AM");
    CHECK(result["synchronization"]=="carrier");
    CHECK(std::abs(result["offsetHz"].toDouble()+105.4)<.2);
    CHECK(!result["decode"].toMap()["validated"].toBool());
    CHECK(identifySignal(x,fs,rf,{rf+94000,6000})["error"]=="outside-passband");
}

TEST_CASE("A short snapshot carries its true sample clock and stops at a gap","[mission][survey]") {
    IqHistory ring(1.);
    ring.enable(true);
    RfBlockState origin;
    origin.captureUtcNs=1000000000;origin.sourceIndex=600;origin.revision=44;origin.deviceTimeNs=7000000;
    std::vector<cf32> x(65200);
    for (unsigned i=0;i<x.size();++i) x[i]=cf32(float(i),0);
    ring.push(x,40000,rf,origin);
    auto frozen=ring.freeze(10200);
    origin.gap.add(Gap::Device,1000);
    ring.push(std::span(x).first(2000),40000,rf,origin);
    REQUIRE(ring.freeze().count==2000);
    auto capture=frozen.copy();
    REQUIRE(capture.iq.size()==10200);
    CHECK(capture.iq.front().real()==55000);
    CHECK(capture.iq.back().real()==65199);
    REQUIRE(capture.first);
    CHECK(capture.first->sourceIndex==55600);
    CHECK(capture.first->captureUtcNs==2375000000);
    CHECK(capture.first->deviceTimeNs==1382000000);
    CHECK(capture.first->revision==44);
}

TEST_CASE("APT rejects an isolated sync and recovers line UTC from a fractional pixel start","[mission][aptclock]") {
    constexpr int fs=125000, skip=15638;
    constexpr std::int64_t originMs=1770000000000;
    RfBlockState clock;
    clock.captureUtcNs=originMs*1000000;
    NativeChannel receiver(RxKind::Apt);
    receiver.followDoppler(true);
    std::vector<cf32> iq(3179);
    double phase=0;
    for (int pos=0;pos<fs*3+fs/4;) {
        const int count=std::min(int(iq.size()),fs*3+fs/4-pos);
        for (int i=0;i<count;++i) {
            const int sample=pos+i+skip;
            const int column=int(sample*4160LL/fs%2080);
            const bool sync=column>=4 && column<32 && sample/(fs/2)!=2;
            const double level=sync ? (column%4<2 ? 1. : .03) : .22+.58*(column%1040)/1040.;
            phase+=kTwoPi*(170+13000*level*std::sin(kTwoPi*2400*sample/fs))/fs;
            iq[i]=cf32(std::polar(.8,phase));
        }
        receiver.feed(std::span(iq).first(count),fs,137100000.-38*(pos/fs),40000,advanceRf(clock,pos,fs));
        pos+=count;
        if (pos>=fs*6/5 && pos-count<fs*6/5) CHECK(receiver.reading().frames==0);
    }
    int rows=0,width=0;
    std::int64_t first=0;
    const auto scan=receiver.image(rows,&width,&first);
    REQUIRE(rows==3);
    CHECK(width==2080);
    CHECK(scan.size()==3*2080);
    CHECK(std::abs(first-originMs-1625)<=2);
    CHECK(receiver.reading().frames==3);
}

TEST_CASE("Blind classification recovers clock, frequency and bit evidence before assigning a protocol","[mission][clock]") {
    std::mt19937 rng(8309);
    std::normal_distribution<float> noise(0,.002f);
    for (const auto mode:{VectorMode::Qpsk,VectorMode::Qam16,VectorMode::Fsk2,VectorMode::Fsk4,VectorMode::Gmsk}) {
        constexpr int period=10;
        const bool frequency=frequencyMode(mode);
        std::vector<cf32> x(32000);
        std::vector<double> levels(x.size()/period+7);
        for (auto& z:levels) z=(mode==VectorMode::Fsk4 ? 2.*(rng()%4)/3 : 2.*(rng()%2))-1;
        const double deviation=mode==VectorMode::Fsk4 ? 2500 : mode==VectorMode::Gmsk ? 1200 : 950;
        cf32 point{};
        double phase=.13;
        for (int i=0;i<int(x.size());++i) {
            if (frequency) {
                const auto j=i/period+3;
                auto f=levels[j];
                if (mode==VectorMode::Gmsk) {
                    const double t=double(i%period)/period;
                    constexpr double a=1.600933877;
                    f=0;
                    for (int k=-2;k<=2;++k) f+=.5*levels[j+k]*(std::erf(a*(t-k))-std::erf(a*(t-k-1)));
                }
                point=cf32(.35f,0);
                phase+=deviation*f/rate;
            } else if (i%period==0) {
                if (mode==VectorMode::Qpsk) point=.35f*tone(.125+(rng()%4)/4.);
                else point=cf32(2*int(rng()%4)-3,2*int(rng()%4)-3)*.11f;
            }
            phase-=102.7/rate;
            x[i]=point*tone(phase)+cf32(noise(rng),noise(rng));
        }
        const auto r=identifySignal(x,rate,rf,{rf,42000,{},{"ais","ax25","rs41","dmr","m17","p25p1","ysf"}});
        CAPTURE(int(mode));
        INFO(describe(r));
        const char* label=mode==VectorMode::Qpsk ? "QPSK" : mode==VectorMode::Qam16 ? "16-QAM" :
                          mode==VectorMode::Fsk4 ? "4-FSK" : mode==VectorMode::Gmsk ? "GMSK" : "2-FSK";
        CHECK(r["modulation"]==label);
        CHECK(r["synchronization"]==(frequency ? "frequency-levels" : "carrier-clock"));
        CHECK(std::abs(r["symbolRate"].toDouble()-4800)<2);
        CHECK(std::abs(r["offsetHz"].toDouble()+102.7)<4);
        CHECK(r["bitsPreview"].toString().size()==96);
        CHECK_FALSE(r["decode"].toMap()["validated"].toBool());
        if (mode==VectorMode::Fsk4) CHECK(r["decision"]=="review");
    }
}

TEST_CASE("OFDM prefix synchronization reports symbol duration and a fractional carrier offset","[mission][ofdm]") {
    std::mt19937 gen(31);
    std::normal_distribution<float> q(0,.15f);
    std::vector<cf32> x(23);
    for (int j=0;j<72;++j) {
        std::vector<cf32> body(128);
        for (auto& v:body) v={q(gen),q(gen)};
        x.insert(x.end(),body.end()-16,body.end());
        x.insert(x.end(),body.begin(),body.end());
    }
    for (std::size_t i=0;i<x.size();++i) x[i]*=tone(43.75*i/rate);
    const auto r=identifySignal(x,rate,rf,{rf,42000});
    INFO(describe(r));
    CHECK(r["modulation"]=="OFDM");
    CHECK(r["synchronization"]=="cyclic-prefix");
    CHECK(r["prefixSamples"].toInt()==16);
    CHECK(std::abs(r["symbolRate"].toDouble()-rate/144)<.01);
    CHECK(std::abs(r["offsetHz"].toDouble()-43.75)<.01);
    CHECK(r["decision"]=="unknown");
}

TEST_CASE("Conflicting protocols, rate limits and output quality keep separate verdicts","[mission][evidence]") {
    SignalRequest req{rf,16000,"",{"ais","ax25","rs41","dmr","m17","p25p1","ysf"}};
    const QVariantMap digital{{"modulation","4-FSK"},{"symbolRate",4800},{"occupiedHz",11500}};
    auto rows=protocolCandidates(digital,req,48000);
    REQUIRE(rows.size()>=5);
    CHECK(selectDecoder(rows).isEmpty());
    req.band="AIS";
    const QVariantMap wrong{{"modulation","GMSK"},{"symbolRate",4800},{"occupiedHz",10000}};
    auto mismatch=protocolCandidates(wrong,req,48000);
    CHECK(selectDecoder(mismatch)!="ais");
    const QVariantMap match{{"modulation","GMSK"},{"symbolRate",9600},{"occupiedHz",10000}};
    CHECK(selectDecoder(protocolCandidates(match,req,24000)).isEmpty());
    CHECK(selectDecoder(protocolCandidates(match,req,48000))=="ais");
    CHECK_FALSE(decodeEvidence("ais",0)["validated"].toBool());
    CHECK_FALSE(decodeEvidence("apt",120)["validated"].toBool());
    CHECK_FALSE(decodeEvidence("rtty",200)["validated"].toBool());
    CHECK_FALSE(decodeEvidence("ax25",5,1,true)["validated"].toBool());
    CHECK(decodeEvidence("ax25",5,1)["score"].toDouble()>decodeEvidence("ax25",5,75)["score"].toDouble());
    for (auto key:{"ais","ax25"}) rows.append(QVariantMap{{"decoder",key},{"trial",decodeEvidence(key,1)},{"usable",true}});
    CHECK(selectDecoder(rows).isEmpty());
}

TEST_CASE("A real AX.25 frame can override an inaccurate band hint, silence cannot","[mission][frames]") {
    std::vector<cf32> samples(84000);
    SignalRequest req{rf,16000,"AIS / APRS",{"ais","ax25","rs41"}};
    CHECK(identifySignal(samples,rate,rf,req)["error"]=="no-signal");
    CHECK(findSignals(samples,rate,rf,10).empty());
    TxChannel channel;channel.mode=TxMode::Packet;channel.source="LAB-7";channel.text="!4903.50N/07201.75W-Test";
    TxMixer tx(std::span(&channel,1),rate);
    for (std::size_t i=0;i<samples.size();i+=500) tx.read(std::span(samples).subspan(i,500));
    const auto r=identifySignal(samples,rate,rf,req);
    INFO(describe(r));
    REQUIRE(r["decoder"]=="ax25");
    CHECK(r["decision"]=="validated");
    auto evidence=r["decode"].toMap();
    CHECK(evidence["validated"].toBool());
    CHECK(evidence["text"].toString().contains("LAB-7"));
    CHECK(std::abs(evidence["lat"].toDouble()-49.058333)<.001);
    CHECK(std::abs(evidence["lon"].toDouble()+72.0291667)<.001);
}

TEST_CASE("A short AIS transmission survives a much longer silent tail","[mission-burst][ais]") {
    constexpr double hz=161975000;
    std::vector<cf32> samples(100000);
    TxChannel c;
    c.mode=TxMode::Ais;c.source="123456789";c.dac=1;c.function=17;c.text="FE FF 53";
    TxMixer tx(std::span(&c,1),50000);
    for (int i=5000;i<11000;i+=200) tx.read(std::span(samples).subspan(i,200));
    const auto result=identifySignal(samples,50000,hz,{hz,24000,"AIS",{"ais"}});
    INFO(describe(result));
    REQUIRE(result["decision"]=="validated");
    CHECK(result["decoder"]=="ais");
    CHECK(result["attempts"].toInt()==1);
    CHECK(result["decode"].toMap()["frames"].toInt()==1);
    CHECK(result["decode"].toMap()["text"].toString().contains("MMSI 123456789"));
    CHECK(result["featureOffsetSamples"].toInt()<6000);
}

TEST_CASE("Mode S pulse pairs early in a wide channel require valid frames","[mission-burst][adsb]") {
    constexpr double hz=1090e6;
    const SignalRequest req{hz,1600000,"ADS-B",{"adsb"}};
    std::vector<cf32> x(210000);
    auto emitPulses=[&](int n,const char* text) {
        for (auto i:{0,2,7,9}) x[n+i]=1;
        n+=16;
        for (auto b:QByteArray::fromHex(text)) for (int i=7;i>=0;--i) {
            x[n+((b>>i)&1?0:1)]=1;
            n+=2;
        }
    };
    emitPulses(1000,"8D4840D6202CC371C32CE0576099");
    const auto bad=identifySignal(x,2e6,hz,req);
    CHECK_FALSE(bad["decode"].toMap()["validated"].toBool());
    CHECK(bad["attempts"].toInt()==1);
    emitPulses(9500,"8D40621D58C386435CC412692AD6");
    emitPulses(15000,"8D40621D58C382D690C8AC2863A7");
    const auto result=identifySignal(x,2e6,hz,req);
    INFO(describe(result));
    REQUIRE(result["decision"]=="validated");
    CHECK(result["decoder"]=="adsb");
    CHECK(result["decode"].toMap()["frames"].toInt()==2);
    CHECK(std::abs(result["decode"].toMap()["lat"].toDouble()-52.25720)<.0001);
    CHECK(std::abs(result["decode"].toMap()["lon"].toDouble()-3.91937)<.0001);
}

TEST_CASE("A high-rate snapshot keeps enough narrow-band samples and handles missing alternatives","[mission-burst][rate]") {
    std::vector<cf32> x(900000);
    for (std::size_t i=0;i<x.size();++i) x[i]=.4f*tone(320065.2*i/1e7);
    const auto r=identifySignal(x,1e7,rf,{rf+320000,3000});
    INFO(describe(r));
    CHECK(r["samples"].toInt()>=4096);
    CHECK(r["modulation"]=="CW");
    CHECK(std::abs(r["offsetHz"].toDouble()-65.2)<.1);
    const QVariantList candidates{
        QVariantMap{{"decoder","rs41"},{"usable",true},{"score",.82},{"reasons",QStringList{"symbol-rate","modulation"}}},
        QVariantMap{{"decoder","dmr"},{"usable",false},{"score",.80}}};
    CHECK(selectDecoder(candidates).isEmpty());
}

TEST_CASE("Maritime VHF DSC and Bell 202 share a bit rate but only the right receiver accepts the call","[mission-maritime]") {
    constexpr double hz=156525000;
    std::vector<cf32> x(5000);
    double audio=0,phase=.9;
    auto bit=[&](bool one) {
        for (int i=0;i<40;++i) {
            audio=std::remainder(audio+kTwoPi*(one ? 2100 : 1300)/rate,kTwoPi);
            phase=std::remainder(phase+kTwoPi*2900*std::cos(audio)/rate,kTwoPi);
            x.emplace_back(std::polar(.8f,float(phase)));
        }
    };
    for (int i=0;i<48;++i) bit(i%2);
    for (auto word:test::dscCall) for (int i=9;i>=0;--i) bit((word>>i)&1);
    for (int i=0;i<20;++i) bit(i%2);
    x.resize(48000);
    SignalRequest req{hz,16000,"海事 VHF / AX.25",{"ax25","dsc_vhf","ais"}};
    const auto result=identifySignal(x,rate,hz,req);
    INFO(describe(result));
    CHECK(result["attempts"].toInt()>=2);
    REQUIRE(result["decision"]=="validated");
    CHECK(result["decoder"]=="dsc_vhf");
    CHECK(result["decode"].toMap()["text"].toString().contains("009876540"));
    req.trials=false;
    const auto features=identifySignal(x,rate,hz,req);
    CHECK(features["attempts"].toInt()==0);
    CHECK(features["decode"].toMap()["state"]=="not-attempted");
    CHECK(features["decoder"].toString().isEmpty());
}

TEST_CASE("The independent ACARS capture supplies checked evidence beyond an AM band hint","[mission-air]") {
    const auto* input=std::getenv("SDRX_ACARS_CAPTURE");
    if (!input) SKIP("Optional acarsdec recording not installed");
    QFile file(QString::fromLocal8Bit(input));
    REQUIRE(file.open(QIODevice::ReadOnly));
    const auto bytes=file.readAll();
    const auto start=bytes.indexOf("data",36);
    REQUIRE(start>=36);
    constexpr double hz=131550000;
    QString messages;
    for (int lane=0;lane<4;++lane) {
        std::vector<cf32> iq;
        for (qsizetype i=start+8+lane*2;i+1<bytes.size();i+=8) {
            const auto level=.6f+qFromLittleEndian<qint16>(bytes.constData()+i)/65536.f;
            iq.insert(iq.end(),2,cf32(level,0));
        }
        const auto air=identifySignal(iq,25000,hz,{hz,12500,"航空语音",{"acars","ais","ax25"}});
        INFO(describe(air));
        if (air["decision"]=="validated") {
            CHECK(air["decoder"]=="acars");
            messages+=air["decode"].toMap()["text"].toString();
        }
    }
    CHECK(messages.contains(".F-GTAE"));
    CHECK(messages.contains(".LN-DYY"));
    const QVariantMap am{{"modulation","AM"},{"occupiedHz",7200}};
    CHECK(selectDecoder(protocolCandidates(am,{hz,12500,"航空语音",{"acars"}},25000)).isEmpty());
}

TEST_CASE("A short off-center burst recovers the clock without mistaking all following silence for symbols","[mission-burst-timing]") {
    constexpr double hz=162025000;
    std::vector<cf32> x(64000);
    TxChannel c;
    c.mode=TxMode::Ais;c.source="987654321";c.dac=1;c.function=17;c.text="01 23 45 67 89 AB CD EF";
    TxMixer tx(std::span(&c,1),48000);
    tx.read(std::span(x).subspan(12562,3000));
    for (int i=0;i<int(x.size());++i) x[i]*=tone(137.2*i/rate);
    const auto result=identifySignal(x,rate,hz,{hz,24000,"AIS 2",{"ais","dsc_vhf"}});
    INFO(describe(result));
    REQUIRE(result["decision"]=="validated");
    CHECK(result["burstSamples"].toInt()>500);
    CHECK(result["burstSamples"].toInt()<1600);
    CHECK(result["synchronization"]=="frequency-levels");
    CHECK(std::abs(result["symbolRate"].toDouble()-9600)<90);
    CHECK(std::abs(result["offsetHz"].toDouble()-137.2)<50);
}

TEST_CASE("Noise and lone impulses on a known RF marker do not select an aircraft decoder","[mission-pulse]") {
    constexpr double hz=1090e6;
    const SignalRequest req{hz,1600000,"ADS-B / Mode S",{"adsb"}};
    std::mt19937 random(297);
    std::normal_distribution<float> noise(0,.012f);
    std::vector<cf32> samples(90000);
    for (auto& s:samples) s={noise(random),noise(random)};
    auto gaussian=identifySignal(samples,2000000,hz,req);
    INFO(describe(gaussian));
    CHECK_FALSE(gaussian["pulsed"].toBool());
    CHECK(gaussian["decoder"].toString().isEmpty());
    for (int i:{34000,34002,34007,34009}) samples[i]+=cf32(.9f,0);
    const auto interference=identifySignal(samples,2000000,hz,req);
    INFO(describe(interference));
    REQUIRE(interference["pulsed"].toBool());
    CHECK(interference["decoder"].toString().isEmpty());
    CHECK(interference["decision"]=="review");
    CHECK_FALSE(interference["decode"].toMap()["validated"].toBool());
    const auto rows=interference["candidates"].toList();
    const auto it=std::find_if(rows.begin(),rows.end(),[](const auto& v){return v.toMap().value("decoder")=="adsb";});
    REQUIRE(it!=rows.end());
    CHECK(it->toMap()["reasons"].toStringList().contains("pulse-mismatch"));
}

TEST_CASE("A noisy Mode S waveform provides timing evidence even before a valid frame","[mission-pulse]") {
    constexpr double hz=1090e6;
    const SignalRequest req{hz,1600000,"ADS-B / Mode S",{"adsb"}};
    std::mt19937 random(17);
    std::normal_distribution<float> noise(0,.009f);
    std::vector<cf32> x(55000);
    for (auto& s:x) s={noise(random),noise(random)};
    auto addFrame=[&](int start,const char* bytes) {
        auto pulse=[&](int i) {
            for (int n=0;n<2;++n) {
                const int pos=start+2*i+n;
                x[pos]+=.75f*tone((125000.+2200)*pos/4000000.);
            }
        };
        for (int i:{0,2,7,9}) pulse(i);
        int j=16;
        for (auto b:QByteArray::fromHex(bytes)) for (int bit=7;bit>=0;--bit) {
            pulse(j+((b>>bit)&1 ? 0 : 1));j+=2;
        }
    };
    addFrame(2050,"8D4840D6202CC371C32CE0576099");
    const auto trial=identifySignal(x,4e6,hz-125000,req);
    INFO(describe(trial));
    CHECK(trial["modulation"]=="PPM");
    CHECK(trial["synchronization"]=="pulse-pairs");
    CHECK(trial["symbolRate"].toDouble()==1e6);
    CHECK(trial["decision"]=="trial");
    CHECK_FALSE(trial["decode"].toMap()["validated"].toBool());
    addFrame(8832,"8D4840D6202CC371C32CE0576098");
    const auto checked=identifySignal(x,4e6,hz-125000,req);
    INFO(describe(checked));
    REQUIRE(checked["decision"]=="validated");
    CHECK(checked["decode"].toMap()["pulseTrains"].toInt()>=2);
    CHECK(checked["decode"].toMap()["frames"].toInt()==1);
    CHECK(checked["decode"].toMap()["rejected"].toInt()>=1);
}

TEST_CASE("History cursors isolate acquisition epochs across a reset and partial page","[mission-cursor]") {
    IqHistory history;
    history.enable(true);
    std::vector<cf32> x(17253,cf32(.1f,.2f));
    history.push(x,48000,rf);
    const auto opened=history.freeze(0);
    CHECK(opened.cursor==x.size());
    CHECK(history.freeze(30000,opened.cursor).count==0);
    const std::vector<cf32> tail(256,cf32(.4f,.5f));
    history.push(tail,48000,rf);
    const auto observation=history.freeze(30000,opened.cursor);
    CHECK(observation.copy().iq==tail);
    history.reset();
    history.push(tail,48000,rf+25000);
    const auto fresh=history.freeze(30000,observation.cursor);
    CHECK(fresh.cursor==observation.cursor+tail.size());
    CHECK(fresh.count==tail.size());
    CHECK(fresh.center==rf+25000);
}
