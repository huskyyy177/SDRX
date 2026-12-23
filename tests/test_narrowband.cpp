#include "Deployment.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "radio/NativeChannel.h"
#include "radio/Transmit.h"
#include <cmath>
#include <QtEndian>
#include <QFile>
#include <thread>

using namespace sdrx;
using namespace sdrx::radio;

TEST_CASE("Radio clocks recover the calendar and UTC offset from streamed RF", "[clock]") {
    struct Example { RxKind kind; std::string_view symbols, utc; };
    const Example cases[]{
        {RxKind::Dcf77,"000000000000000000101001011010100100100101001010000010010012","2024-02-29 11:34 UTC"},
        {RxKind::Tdf,"000000000000000000101001011010100100100101001010000010010012","2024-02-29 11:34 UTC"},
        {RxKind::Wwvb,"201100100200010001020000001102000000000200000001020100010002","2024-02-29 12:34 UTC"},
        {RxKind::Jjy,"201100100200010001020000001102000000010200010010021000000002","2024-02-29 03:34 UTC"},
        {RxKind::Msf,"400000000000000000010010000010101001100010010011010001331110","2024-02-29 12:34 UTC"},
    };
    for (auto [kind, symbols, utc] : cases) {
        CAPTURE(int(kind));
        NativeChannel rx(kind);
        // Start halfway through an unrelated second, use a non-integer number
        // of samples per 5 ms receiver tick, and vary the carrier phase.
        constexpr int rate=2003;
        std::array<cf32,197> block{};
        int used=0;
        double phase=0;
        for (int second=-3;second<=60;++second) {
            int word=second<0 ? 0 : symbols[second%60]-'0';
            for (int k=0;k<rate;++k) {
                double t=double(k)/rate, amp=1, hz=1.3;
                if (kind==RxKind::Tdf) {
                    double offset=std::fmod(t,.1);
                    if (word!=2 && t<.1*(word+1)) hz+=offset<.025 || offset>=.075 ? 6.37 : -6.37;
                } else if (kind==RxKind::Msf) {
                    const bool low=word==4 ? t<.5 : t<.1 || ((word&1) && t<.2) || ((word&2) && t>=.2 && t<.3);
                    amp=low ? .08 : .9;
                } else if (kind==RxKind::Jjy) amp=t<(word==0 ? .8 : word==1 ? .5 : .2) ? .9 : .08;
                else if (kind==RxKind::Wwvb) amp=t<(word==0 ? .2 : word==1 ? .5 : .8) ? .08 : .9;
                else amp=word<2 && t<.1*(word+1) ? .08 : .9;
                phase+=kTwoPi*hz/rate; block[used++]=std::polar(float(amp),float(phase));
                if (used==int(block.size())) {rx.feed(block,rate,60000,400); used=0;}
            }
        }
        const auto reading=rx.reading(); INFO(reading.text);
        REQUIRE(reading.frames==1); CHECK(reading.text.find(utc)!=std::string::npos);
    }
}
TEST_CASE("BPSK31 decodes a shaped, offset carrier at an unknown symbol phase", "[psk31]") {
    constexpr int rate=12000;
    NativeChannel rx(RxKind::Psk31);
    // Independent wire codewords for the ASCII text 'CQ de SDRX'.
    std::string bits(28,'0');
    bits+="1010110100111011101001001011010011001001101111001011010100101011110010111010100";
    bits+=std::string(5,'0');
    std::vector<cf32> samples(147); double previous=1,phase=.8;
    for (char b:bits) {
        double next=b=='0' ? -previous : previous;
        for (int i=0;i<384;++i) {
            phase+=kTwoPi*2.7/rate;
            double envelope=previous+(next-previous)*(.5-.5*std::cos(kPi*i/384.));
            samples.push_back(float(.45*envelope)*std::polar(1.f,float(phase)));
        }
        previous=next;
    }
    for(size_t i=0;i<samples.size();i+=191) rx.feed(std::span(samples).subspan(i,std::min<size_t>(191,samples.size()-i)),rate,1000000,200);
    INFO(rx.reading().text); CHECK(rx.reading().text.find("CQ de SDRX")!=std::string::npos);
}
TEST_CASE("ILS reports signed modulation difference; fax recovers the grey ramp", "[narrowband]") {
    constexpr double rate=24000;
    NativeChannel ils(RxKind::Ils),fax(RxKind::Wefax);
    std::vector<cf32> am(rate),fm(rate);
    double phase=0;
    for (int i=0;i<int(rate);++i) {
        am[i]=float(.3*(1+.20*std::sin(kTwoPi*i*90/rate)+.13*std::cos(kTwoPi*i*150/rate)));
        phase+=kTwoPi*(-400+800*std::fmod(i/rate*2.,1.))/rate;
        fm[i]=std::polar(.5f,float(phase));
    }
    ils.feed(am,rate,1e6,8000); fax.feed(fm,rate,1e6,2200);
    CHECK(ils.reading().text.find("+0.070")!=std::string::npos);
    int rows,width; auto pixels=fax.image(rows,&width);
    REQUIRE(width==1810); REQUIRE(rows>=1);
    CHECK(pixels[width/4]==Catch::Approx(64).margin(1)); CHECK(pixels[width*3/4]==Catch::Approx(191).margin(1));
}

TEST_CASE("ACARS demodulates an independent four-channel AM capture", "[acars]") {
    const char* path=std::getenv("SDRX_ACARS_CAPTURE");
    if (!path) FIXTURE_MISSING("Set SDRX_ACARS_CAPTURE to the four-channel test.wav from acarsdec");
    QFile f(QString::fromLocal8Bit(path)); REQUIRE(f.open(QIODevice::ReadOnly));
    const auto data=f.readAll(); auto pos=data.indexOf("data",36); REQUIRE(pos>=36);
    std::string text;
    for (int lane=0;lane<4;++lane) {
        NativeChannel rx(RxKind::Acars);
        std::vector<cf32> iq;
        for (qsizetype i=pos+8+lane*2;i+1<data.size();i+=8) {
            short amplitude=qFromLittleEndian<qint16>(data.constData()+i);
            iq.emplace_back(.6f + amplitude/65536.f, 0);
        }
        for (size_t i=0;i<iq.size();i+=817) rx.feed(std::span(iq).subspan(i,std::min<size_t>(817,iq.size()-i)),12500,1e6,12500);
        text+=rx.reading().text;
    }
    INFO(text); CHECK(text.find(".F-GTAE · H1")!=std::string::npos); CHECK(text.find(".LN-DYY · Q0")!=std::string::npos);
}


TEST_CASE("FLEX and POCSAG deliver messages from discriminator recordings on separate VFOs", "[pager]") {
    const char* folder=std::getenv("SDRX_PAGER_FIXTURES");
    if (!folder) FIXTURE_MISSING("Set SDRX_PAGER_FIXTURES to the directory of gen-ng discriminator fixtures");
    for (auto [kind,name,text] : {std::tuple{RxKind::Pocsag,"poc.raw","SDRX PAGE"}, {RxKind::Flex,"flex.raw","FLEX BENCH"}}) {
        CAPTURE(name);
        REQUIRE(rxAvailable(kind));
        QFile samples(QString::fromLocal8Bit(folder)+"/"+name); REQUIRE(samples.open(QIODevice::ReadOnly));
        NativeChannel rx(kind); double phase=.4;
        while (!samples.atEnd()) {
            const auto raw=samples.read(2048);
            std::vector<cf32> iq;
            for (qsizetype i=0;i+1<raw.size();i+=2) {
                auto v=qFromLittleEndian<qint16>(raw.constData()+i);
                phase=std::remainder(phase+kTwoPi*4500*v/(32767.*22050),kTwoPi);
                iq.push_back(std::polar(.7f,float(phase)));
            }
            rx.feed(iq,22050,1e6,16000);
        }
        std::vector<cf32> tail(2048,cf32{.7,0});
        for (int i=0;i<90 && rx.reading().text.find(text)==std::string::npos;++i) {
            rx.feed(tail,22050,1e6,16000);
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
        INFO(rx.reading().status); INFO(rx.reading().text);
        CHECK(rx.reading().text.find(text)!=std::string::npos);
    }
}

TEST_CASE("NAVTEX preserves CCIR-476 shift and repairs a damaged direct copy", "[navtex]") {
    // MSB-first radio order here. Four-of-seven words carry ZCZC AA01 and TEST.
    const std::vector<int> text{99,92,99,92,29,113,113,54,90,58,45,27,23,53,105,23,27,77,77,77,77};
    for (bool inverted:{false,true}) {
        NativeChannel rx(RxKind::Navtex);
        std::vector<int> words;
        for (int i=0;i<8;++i) {words.push_back(51);words.push_back(120);}
        for (size_t i=0;i<text.size()+2;++i) {
            words.push_back(i<text.size() ? (i==12 ? text[i]^1 : text[i]) : 120);
            words.push_back(i>=2 ? text[i-2] : 120);
        }
        std::vector<cf32> iq; double phase=0;
        for (auto c:words) for (int b=6;b>=0;--b) {
            const bool high=((c>>b)&1)!=inverted;
            for (int i=0;i<120;++i) {phase+=kTwoPi*(high ? 85. : -85.)/12000.;iq.push_back(std::polar(.5f,float(phase)));}
        }
        for (size_t i=0;i<iq.size();i+=361) rx.feed(std::span(iq).subspan(i,std::min<size_t>(361,iq.size()-i)),12000,518000,650);
        INFO(rx.reading().text);
        CHECK(rx.reading().text=="ZCZC AA01\nTEST\nNNNN");
    }
}

TEST_CASE("HFDL delivers the captured 600 bit/s aircraft packet through the live Windows transport", "[hfdl]") {
    const char* path=std::getenv("SDRX_HFDL_CAPTURE");
    if (!path) FIXTURE_MISSING("Set SDRX_HFDL_CAPTURE to the 12 kSa/s CF32 recording centered at 13351 kHz");
    REQUIRE(rxAvailable(RxKind::Hfdl));
    NativeChannel rx(RxKind::Hfdl);
    std::vector<cf32> silence(12000);
    rx.feed(silence,12000,13351000,5500);
    QFile file(QString::fromLocal8Bit(path)); REQUIRE(file.open(QIODevice::ReadOnly));
    std::array<cf32,901> block{};
    for(qint64 n;(n=file.read(reinterpret_cast<char*>(block.data()),std::size(block)*sizeof(cf32)))>0;)
        rx.feed(std::span(block).first(n/sizeof(cf32)),12000,13351000,5500);
    for(int i=0;i<100 && !rx.reading().frames;++i) {
        rx.feed(silence,12000,13351000,5500);std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    INFO(rx.reading().status); INFO(rx.reading().text);
    REQUIRE(rx.reading().frames>0);CHECK(rx.reading().text.find("CES202")!=std::string::npos);
}

namespace {
void checkCalibrationTone(const std::vector<float>& heard) {
    double tonePower = 0, totalPower = 0;
    constexpr int window = 960;
    for (size_t i = 0; i + window <= heard.size(); i += window) {
        std::complex<double> tone{};
        for (int j = 0; j < window; ++j) {
            const double sample = heard[i+j];
            tone += sample * std::polar(1., kTwoPi * 1031 * j / 48000);
            totalPower += sample * sample;
        }
        tonePower += 2 * std::norm(tone) / window;
    }
    REQUIRE(totalPower > 10);
    CHECK(tonePower > .60 * totalPower);
}
}

TEST_CASE("NXDN48 and NXDN96 recover the 1031 Hz calibration audio on their VFO", "[nxdnvoice]") {
    if (!StreamDecoder::available(StreamMode::Nxdn48)) BUNDLED_MISSING("Install the optional DSD-FME receiver");
    QFile fixture(QStringLiteral(SDRX_TEST_DATA_DIR "/nxdn-cal-1031.bin"));
    REQUIRE(fixture.open(QIODevice::ReadOnly));
    const auto frames = fixture.readAll();
    REQUIRE(frames.size() == 4 * 48);
    QByteArray burst(140, char(0x5f));
    burst += QByteArray::fromHex("5775fd");
    burst += frames.repeated(14);
    for (const auto kind : {RxKind::Nxdn48, RxKind::Nxdn96}) {
        CAPTURE(kind == RxKind::Nxdn48);
        const bool narrow = kind == RxKind::Nxdn48;
        const int samplesPerSymbol = narrow ? 10 : 5;
        const int stepHz = narrow ? 350 : 700;
        constexpr int rate = 24000;
        NativeChannel receiver(kind);
        std::vector<cf32> iq;
        std::vector<float> stereo(960), heard;
        auto deliver = [&] {
            receiver.feed(iq, rate, 1e6, narrow ? 6250 : 12500);
            REQUIRE(receiver.renderSpeech(stereo));
            for (size_t j = 0; j < stereo.size(); j += 2) heard.push_back(stereo[j]);
            iq.clear();
        };
        double phase = 0;
        constexpr int levels[] = {1, 3, -1, -3};
        for (auto octet : burst) {
            for (int bit = 6; bit >= 0; bit -= 2) {
                const auto level = levels[(static_cast<unsigned char>(octet) >> bit) & 3];
                for (int n = 0; n < samplesPerSymbol; ++n) {
                    phase = std::remainder(phase + kTwoPi * stepHz * level / rate, kTwoPi);
                    iq.push_back(std::polar(.7f, float(phase)));
                    if (iq.size() == 240) deliver();
                }
            }
        }
        for (int i = 0; i < 350; ++i) {
            iq.assign(240, cf32(.7f, 0)); deliver();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        INFO(receiver.reading().status);
        checkCalibrationTone(heard);
    }
}

TEST_CASE("P25 Phase 1 recovers the OP25 clear 1011 Hz IMBE test tone through live discriminator input", "[p25voice]") {
    if (!rxAvailable(RxKind::P25p1)) BUNDLED_MISSING("Install the P25 voice backend");
    QFile file(QStringLiteral(SDRX_TEST_DATA_DIR "/p25-phase1-tone.bin")); REQUIRE(file.open(QIODevice::ReadOnly));
    const auto packed=file.readAll();
    NativeChannel rx(RxKind::P25p1);
    std::vector<float> stereo(960), heard;
    std::vector<cf32> rf; rf.reserve(480);
    auto deliver=[&]{
        rx.feed(rf,48000,1e6,12500); rx.renderSpeech(stereo);
        for(size_t i=0;i<stereo.size();i+=2) heard.push_back(stereo[i]);
        rf.clear();
    };
    double phase=0;
    for (int repeat=0;repeat<2;++repeat) for (auto octet:packed) for(int bit=6;bit>=0;bit-=2) {
        const int deviation[]={600,1800,-600,-1800};
        const int hz=deviation[(static_cast<unsigned char>(octet)>>bit)&3];
        for(int j=0;j<10;++j) {phase=std::remainder(phase+kTwoPi*hz/48000,kTwoPi);rf.push_back(std::polar(.6f,float(phase)));}
        if (rf.size()==480) deliver();
    }
    for(int i=0;i<320;++i) {rf.assign(480,cf32(.6f,0));deliver(); std::this_thread::sleep_for(std::chrono::milliseconds(2));}
    INFO(rx.reading().status); INFO(rx.reading().text);
    CHECK(rx.reading().text.find("LDU1")!=std::string::npos);
    double center=0,side=0,energy=0;
    for(size_t pos=0;pos+960<heard.size();pos+=960){
        std::complex<double> tone{},off{};
        for(int i=0;i<960;++i){const double sample=heard[pos+i];tone+=sample*std::polar(1.,kTwoPi*1011*i/48000);off+=sample*std::polar(1.,kTwoPi*1600*i/48000);energy+=sample*sample;}
        center+=std::norm(tone);side+=std::norm(off);
    }
    CHECK(energy>1);CHECK(center>8*side);
}

TEST_CASE("P25 Phase 2 recovers a clear 1031 Hz slot from independent complex baseband", "[p25voice][p25p2]") {
    if (!rxAvailable(RxKind::P25p2)) BUNDLED_MISSING("Install the P25 voice backend");
    QFile fixture(QStringLiteral(SDRX_TEST_DATA_DIR "/p25-phase2-1031.ci8"));
    REQUIRE(fixture.open(QIODevice::ReadOnly));
    const auto data = fixture.readAll();
    REQUIRE(data.size() == 415120);
    NativeChannel receiver(RxKind::P25p2, 0, 0, false, {}, {}, "BEE003A5293");
    std::vector<cf32> iq(480);
    std::vector<float> heard, stereo(960);
    bool sawSystem = false;
    auto deliver = [&](std::span<const cf32> block) {
        receiver.feed(block, 48000, 1e6, 12500);
        REQUIRE(receiver.renderSpeech(stereo));
        for (size_t i = 0; i < stereo.size(); i += 2) heard.push_back(stereo[i]);
        if (!sawSystem) sawSystem = receiver.reading().text.find("SYS: 3A5") != std::string::npos;
    };
    const auto* bytes = reinterpret_cast<const qint8*>(data.constData());
    for (qsizetype offset = 0; offset < data.size(); ) {
        const size_t count = std::min(iq.size(), size_t(data.size() - offset)/2);
        for (size_t n = 0; n < count; ++n) iq[n] = cf32(bytes[offset+2*n], bytes[offset+2*n+1]) / 128.f;
        offset += 2*count;
        deliver(std::span(iq).first(count));
    }
    std::fill(iq.begin(), iq.end(), cf32(.7f, 0));
    for (int i = 0; i < 350; ++i) {
        deliver(iq);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    INFO(receiver.reading().status);
    CHECK(sawSystem);
    checkCalibrationTone(heard);
}

TEST_CASE("DroneID burst meter distinguishes paired pilots in independent aircraft recordings from noise", "[droneburst]") {
    const char* directory=std::getenv("SDRX_DRONE_BURSTS");
    if (!directory) FIXTURE_MISSING("Set SDRX_DRONE_BURSTS to the two 50 MSa/s CF32 captures from the DroneSecurity sample set");
    struct Fixture { const char* name; double offset; unsigned minimum; };
    for(const auto& f : {Fixture{"mavic_air_2",-12470000,2},Fixture{"mini2_sm",9610000,4}}) {
        CAPTURE(f.name);
        QFile file(QString::fromLocal8Bit(directory)+"/"+f.name); REQUIRE(file.open(QIODevice::ReadOnly));
        std::array<cf32,3821> buf; double phase=0;
        NativeChannel rx(RxKind::DroneBurst);
        for(qint64 n;(n=file.read(reinterpret_cast<char*>(buf.data()),sizeof(buf)))>0;) {
            auto chunk=std::span(buf).first(n/sizeof(cf32));
            for(auto& sample:chunk){sample*=std::polar(1.f,float(phase));phase=std::remainder(phase-kTwoPi*f.offset/50e6,kTwoPi);}
            rx.feed(chunk,50e6,1e6,9600000);
        }
        const auto info=rx.reading(); INFO(info.status); INFO(info.text);
        CHECK(info.frames>=1);
        if (f.minimum==2) {
            REQUIRE(info.targets.size()==1); CHECK(info.targets[0].station.starts_with("UAV-"));
            CHECK(std::abs(*info.targets[0].latitude)>1); CHECK(info.targets[0].trail.size()>0);
        } else CHECK(info.targets.empty());
    }
    DroneBurstMeter meter(15360000);
    std::uint32_t seed=123;std::array<cf32,1831> noise;
    auto random=[&] {seed=1664525*seed+1013904223;return float(double(seed)/2147483648.-1.);};
    unsigned matches=0;
    for(int block=0;block<90;++block) {for(auto& s:noise)s={random(),random()};matches+=meter.feed(noise);}
    CHECK(matches==0);
}

TEST_CASE("VDL Mode 2 delivers both AVLC frames from the upstream 1.05 MSa/s recording", "[vdl2]") {
    const char* path=std::getenv("SDRX_VDL2_CAPTURE");
    if (!path) FIXTURE_MISSING("Set SDRX_VDL2_CAPTURE to dumpvdl2 test/vdl2_model_16b_1050kHz.wav");
    REQUIRE(rxAvailable(RxKind::Vdl2));
    QFile file(QString::fromLocal8Bit(path)); REQUIRE(file.open(QIODevice::ReadOnly));
    const QByteArray riff=file.readAll(); const auto start=riff.indexOf("data",36)+8;
    REQUIRE(start>=44);
    NativeChannel rx(RxKind::Vdl2);
    constexpr int rate=1050000;
    std::vector<cf32> block(2100);
    auto feed=[&] {rx.feed(block,rate,136975000,24000);};
    for (qsizetype offset=start;offset+4<=riff.size();) {
        const auto n=std::min<qsizetype>(block.size(),(riff.size()-offset)/4);
        for (qsizetype i=0;i<n;++i,offset+=4) {
            const auto* at=riff.constData()+offset;
            block[i]={qFromLittleEndian<qint16>(at)/32768.f,qFromLittleEndian<qint16>(at+2)/32768.f};
        }
        rx.feed(std::span(block).first(n),rate,136975000,24000);
    }
    std::fill(block.begin(),block.end(),cf32{});
    for (int i=0;i<500 && rx.reading().frames<2;++i) {
        feed(); if(i%4==0) std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    const auto reading=rx.reading(); INFO(reading.status); INFO(reading.text);
    CHECK(reading.frames==2); CHECK(reading.text.find("A23721")!=std::string::npos);
}

TEST_CASE("Angel61 receives WB tier 3 cells from the reference encoder", "[angel61][interop]") {
    if (!AngelVoice::available()) BUNDLED_MISSING("Opus voice runtime");
    QFile f(QStringLiteral(SDRX_TEST_DATA_DIR "/angel61-wb-cells.bin")); REQUIRE(f.open(QIODevice::ReadOnly));
    const QByteArray cells=f.readAll(); REQUIRE(cells.size()==3072);
    const float levels[]={-3/std::sqrt(10.f),-1/std::sqrt(2.f),-1/std::sqrt(10.f),1/std::sqrt(10.f),1/std::sqrt(2.f),3/std::sqrt(10.f)};
    // Unit impulses at 48 kSa/s exercise SDRX's receive filter and the entire decoder.
    std::vector<cf32> samples(13+5*cells.size()+160);
    for(qsizetype i=0;i<cells.size();++i) {
        const unsigned cell=static_cast<unsigned char>(cells[i]); REQUIRE(cell<36);
        samples[13+5*i]=cf32(levels[cell/6],levels[cell%6]);
    }
    AngelVoice rx(false,48000);std::vector<float> audio;
    REQUIRE(rx.receive(samples,audio)==4); REQUIRE(audio.size()==4*3840);
    std::complex<double> expected{},off{};
    for(size_t i=1000;i<audio.size();++i) {
        expected+=double(audio[i])*std::polar(1.,kTwoPi*770*i/48000);
        off+=double(audio[i])*std::polar(1.,kTwoPi*1200*i/48000);
    }
    CHECK(std::norm(expected)>100*std::norm(off));
}

TEST_CASE("Angel61 WB receives the Opus tone after a frame cut and carrier offset", "[angel61]") {
    if (!AngelVoice::available()) BUNDLED_MISSING("Opus voice runtime");
    TxChannel channel;channel.mode=TxMode::Angel61;channel.tone=770;
    TxMixer tx(std::span(&channel,1),96000);
    NativeChannel rx(RxKind::Angel61);
    std::vector<cf32> iq(941);std::vector<float> audio(940);std::vector<float> heard;
    double phase=.7;
    for(int n=0;n<360;++n) {
        tx.read(iq);
        for(auto& z:iq){z*=std::polar(.6f,float(phase));phase=std::remainder(phase+kTwoPi*32/96000,kTwoPi);}
        if(n<4)continue;
        rx.feed(iq,96000,1e6,13000);
        rx.renderSpeech(audio);
        for(size_t i=0;i<audio.size();i+=2)heard.push_back(audio[i]);
    }
    INFO(rx.reading().status); REQUIRE(rx.reading().frames>=30);
    std::complex<double> tone{},off{};double power=0;
    // Count spectral energy within short windows so audio-queue gaps do not change the reference phase.
    double expected=0,adjacent=0;
    for(size_t begin=0;begin+960<heard.size();begin+=960) {
        tone=off={};
        for(int j=0;j<960;++j) {double a=heard[begin+j];power+=a*a;tone+=a*std::polar(1.,kTwoPi*770*j/48000);off+=a*std::polar(1.,kTwoPi*1270*j/48000);}
        expected+=std::norm(tone);adjacent+=std::norm(off);
    }
    CHECK(power>1);CHECK(expected>20*adjacent);
}
