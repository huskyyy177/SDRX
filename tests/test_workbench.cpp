#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "core/SampleSource.h"
#include "radio/NativeChannel.h"
#include "radio/Transmit.h"
#include "radio/PaddleKeyer.h"
#include "radio/PacketTrial.h"
#include "dsp/DspUtil.h"
#include "dsp/Fir.h"
#include "radio/Navigation.h"
#include "radio/RemoteFrames.h"
#include <QByteArray>
#include <QTemporaryDir>

using namespace sdrx;
using namespace sdrx::radio;
namespace {
Bytes hex(const char* input) { auto b=QByteArray::fromHex(input); return {b.begin(),b.end()}; }
std::vector<cf32> rfFrame(const Bytes& f) {
    std::vector<cf32> samples(16); for (int i : {0,2,7,9}) samples[i]=1;
    for (auto b:f) for (int i=7;i>=0;--i) { bool one=(b>>i)&1; samples.emplace_back(one?1.f:0.f,0.f); samples.emplace_back(one?0.f:1.f,0.f); }
    samples.resize(samples.size()+21); return samples;
}
}
TEST_CASE("Native RTTY reads the checked-in recording across uneven block boundaries", "[workbench]") {
    auto path=std::filesystem::path(SDRX_DEMO_WAV).parent_path()/"rtty_sdrx.sdriq";
    RawIqSettings settings; std::string error; REQUIRE(readSdrIqHeader(path,settings,error));
    RawIqSource source(path,settings,false,false); NativeChannel receiver(RxKind::Rtty);
    std::array<cf32,793> block;
    for (;;) { auto n=source.read(block.data(),block.size()); REQUIRE(n>=0); if (!n) break; receiver.feed(std::span(block).first(n),48000,100e6,1200); }
    CHECK(receiver.reading().text=="SDRX TEST ");
}
TEST_CASE("AX25 audio RF round trip checks stuffing, addresses and APRS position", "[workbench]") {
    TxChannel c; c.mode=TxMode::Packet; c.source="N0CALL-7"; c.text="!4903.50N/07201.75W-Test";
    TxMixer tx(std::span(&c,1),48000); NativeChannel rx(RxKind::Packet);
    std::array<cf32,443> samples;
    for (int i=0;i<190;++i) { tx.read(samples); rx.feed(samples,48000,145e6,12500); }
    auto r=rx.reading(); REQUIRE(r.frames>=1); CHECK(r.text.find("N0CALL-7>APRS:")!=r.text.npos); REQUIRE(r.targets.size()==1);
    CHECK(*r.targets[0].latitude==Catch::Approx(49.058333)); CHECK(*r.targets[0].longitude==Catch::Approx(-72.0291667));
}
TEST_CASE("ADS-B pulses produce validated aircraft coordinates from an even/odd pair", "[workbench]") {
    AircraftReceiver rx; std::vector<Message> found;
    for (auto text : {"8D40621D58C386435CC412692AD6","8D40621D58C382D690C8AC2863A7","8D4840D6202CC371C32CE0576098","8D4840D6202CC371C32CE0576099"}) {
        auto s=rfFrame(hex(text));
        for (std::size_t pos=0;pos<s.size();pos+=23) rx.feed(std::span(s).subspan(pos,std::min<std::size_t>(23,s.size()-pos)),2e6,[&](auto m){ found.push_back(m); });
    }
    REQUIRE(found.size()==3); REQUIRE(found[1].latitude); CHECK(*found[1].latitude==Catch::Approx(52.25720)); CHECK(*found[1].longitude==Catch::Approx(3.91937).margin(1e-5));
    CHECK(found[1].text.find("38000 ft")!=std::string::npos); CHECK(found[2].text.find("KLM1023")!=std::string::npos);
}
TEST_CASE("SDRIQ output preserves two independent modulated carriers", "[workbench]") {
    QTemporaryDir temp; OutputSpec output; output.rate=48000; output.seconds=4; output.file=temp.filePath("mixed.sdriq").toStdWString();
    TxChannel a,b; a.mode=b.mode=TxMode::Rtty; a.text="TEST 73"; b.text="VFO B"; b.offset=8000;
    std::array channels{a,b}; std::atomic<bool> cancel{false}; transmit(channels,output,cancel);
    RawIqSettings settings; std::string error; REQUIRE(readSdrIqHeader(output.file,settings,error)); CHECK(settings.format=="ci24_in32_le");
    CHECK(std::filesystem::file_size(output.file)==32+4*48000*8);
    RawIqSource source(output.file,settings,false,false); std::vector<cf32> iq(777),filtered;
    FskReceiver rxA(FskMode::Rtty,48000),rxB(FskMode::Rtty,48000);
    Nco shift(48000,8000); std::string msgA,msgB;
    auto taps=designLowpass(301,600./48000); ComplexDecimator fa(taps,1),fb(taps,1);
    while(auto n=source.read(iq.data(),iq.size())) {REQUIRE(n>0); fa.process(iq.data(),n,filtered); rxA.feed(filtered,[&](auto m){msgA+=m.text;}); shift.mixInPlace(iq.data(),n); fb.process(iq.data(),n,filtered); rxB.feed(filtered,[&](auto m){msgB+=m.text;}); }
    CHECK(msgA.find("TEST 73")!=std::string::npos); CHECK(msgB.find("VFO B")!=std::string::npos);
}
TEST_CASE("APT swath follows the TLE nadir at two lines per second and scans across the orbit", "[aptmap]") {
    const QString tle="1 00005U 58002B   00179.78495062  .00000023  00000-0  28098-4 0  4753\n2 00005  34.2682 348.7242 1859667 331.7664  19.3264 10.82419157413667";
    const auto utc=QDateTime::fromString("2000-06-27T18:50:19Z",Qt::ISODate);
    const auto swath=aptSwath(tle,utc,128);
    REQUIRE(swath.points.size()==swath.rows*swath.columns);
    for (int row : {0,swath.rows-1}) {
        const auto at=utc.addMSecs(row ? 63750 : -250);
        const auto sub=satellitePosition(tle,0,0,100e6,at,false);
        const auto center=swath.points[row*swath.columns + swath.columns/2];
        CHECK(std::abs(center.y()-sub.value("lat").toDouble())<.002);
        CHECK(std::abs(std::remainder(center.x()-sub.value("lon").toDouble(),360.))<.002);
        const auto first=swath.points[row*swath.columns], last=swath.points[(row+1)*swath.columns-1];
        // At the ascending node of this prograde orbit, spacecraft right lies south of the track.
        CHECK(first.y()<center.y()-1); CHECK(last.y()>center.y()+1);
    }
    CHECK_THROWS(aptSwath(tle,utc,1)); CHECK_THROWS(aptSwath("",utc,128));
}
TEST_CASE("TLE prediction rejects corrupt input and returns a continuous forecast at its epoch", "[workbench]") {
    auto utc=QDateTime::fromString("2000-06-27T18:50:19Z",Qt::ISODate);
    QString tle="1 00005U 58002B   00179.78495062  .00000023  00000-0  28098-4 0  4753\n2 00005  34.2682 348.7242 1859667 331.7664  19.3264 10.82419157413667";
    auto r=satellitePosition(tle,30,115,145e6,utc,true); INFO(r.value("error").toString().toStdString()); REQUIRE(!r.contains("error")); CHECK(r.value("track").toList().size()==91); CHECK(r.contains("aos")); CHECK(std::abs(r.value("doppler").toDouble())<6000);
    const auto orbit=r.value("track").toList();
    CHECK(orbit.first().toMap().value("altKm").toDouble()==Catch::Approx(r.value("alt").toDouble()).margin(.001));
    const auto arc=r.value("passPath").toList(); REQUIRE(arc.size()>2);
    const auto peak=r.value("peak").toMap(); REQUIRE(peak.contains("time"));
    qint64 lastTime=0;
    for (const auto& sample : arc) {
        const auto point=sample.toMap(); CHECK(point.value("el").toDouble()>=0);
        CHECK(point.value("el").toDouble()<=peak.value("el").toDouble());
        CHECK(point.value("time").toLongLong()>lastTime); lastTime=point.value("time").toLongLong();
    }
    tle.back()='9'; CHECK(satellitePosition(tle,30,115,145e6,utc,true).contains("error"));
}
TEST_CASE("FreeDV modem synchronizes and renders decoded voice on the native audio bus", "[workbench]") {
    if (!FreeDv::available()) SKIP("Codec2 was not deployed in this build");
    for (auto mode : {TxMode::Dv1600, TxMode::Dv700}) {
        TxChannel c; c.mode=mode; c.tone=600;
        TxMixer mixer(std::span(&c,1),48000);
        NativeChannel rx(mode==TxMode::Dv1600 ? RxKind::Dv1600 : RxKind::Dv700);
        std::vector<cf32> iq(1001); std::vector<float> audio(iq.size()*2); double energy=0;
        for(int i=0;i<315;++i) {mixer.read(iq); rx.feed(iq,48000,100e6,6500); REQUIRE(rx.renderSpeech(audio)); for(auto v:audio)energy+=v*v;}
        CHECK(rx.reading().frames>0); CHECK(energy>1);
    }
}
TEST_CASE("Remote I/Q restores missing metadata and nonconsecutive data shards, including wraparound", "[workbench]") {
    std::vector<cf32> iq(remoteFrameSamples);
    for (unsigned i=0;i<iq.size();++i) iq[i]=std::polar(.67f,float(i*.057));
    RemoteDecoder d; int received=0;
    for (auto n : {65535,0}) {
        auto packets=encodeRemote(iq,std::uint16_t(n),240000,100e6,4);
        std::reverse(packets.begin(),packets.end());
        for(auto& packet:packets) {
            if(packet[2]==0 || packet[2]==13 || packet[2]==64 || packet[2]==127) continue;
            d.push(packet,[&](auto result,double rate,double center){++received;REQUIRE(result.size()==iq.size());CHECK(rate==240000);CHECK(center==100e6); double maxError=0;for(std::size_t i=0;i<result.size();++i)maxError=std::max(maxError,double(std::abs(result[i]-iq[i])));CHECK(maxError<.00003);});
        }
    }
    CHECK(received==2); CHECK(d.repaired==8); CHECK(d.lost==0);
}
TEST_CASE("M17 native 4FSK recovers the link and Codec2 speech from its RF output", "[workbench]") {
    if (!M17Modem::available()) SKIP("M17 not deployed");
    TxChannel c; c.mode=TxMode::M17; c.source="N0CALL"; c.destination="ALL"; TxMixer tx(std::span(&c,1),48000);
    NativeChannel rx(RxKind::M17);std::array<cf32,1027> iq;std::vector<float> audio(iq.size()*2);double energy=0;
    for(int b=0;b<130;++b){tx.read(iq);rx.feed(iq,48000,100e6,12500);rx.renderSpeech(audio);for(auto v:audio)energy+=v*v;}
    INFO(rx.reading().status);CHECK(rx.reading().status.find("N0CALL")!=std::string::npos);CHECK(rx.reading().frames>20);CHECK(energy>1);
}
TEST_CASE("DSD modes dispatch actual speech from independent discriminator captures", "[workbench][capture]") {
    const char* path=std::getenv("SDRX_DSD_FIXTURES"); if(!path || !DigitalVoice::available()) SKIP("Optional DSDcc reference captures");
    for(auto [name,kind]:{std::pair{"dmr_it_8.dis",RxKind::Dmr},{"dstar_f1zil_1.dis",RxKind::DStar},{"dpmr.dis",RxKind::Dpmr},{"ysf_f5zoo.dis",RxKind::Ysf}}){
        std::ifstream f(std::filesystem::path(path)/name,std::ios::binary); REQUIRE(f.good());NativeChannel rx(kind);
        std::array<short,913> pcm;std::vector<cf32> iq(913);std::vector<float> audio(1826);double phase=0,energy=0;
        while(f.read(reinterpret_cast<char*>(pcm.data()),sizeof(pcm))){for(unsigned i=0;i<pcm.size();++i){phase+=pcm[i]*(kTwoPi*2400/48000/10000);iq[i]=std::polar(1.f,float(phase));}rx.feed(iq,48000,100e6,12500);rx.renderSpeech(audio);for(auto v:audio)energy+=v*v;}
        INFO(name);INFO(rx.reading().status);CHECK(rx.reading().frames>0);CHECK(energy>1);
    }
}

TEST_CASE("AX.25 PER measures decoded sequence numbers after channel noise", "[workbench][per]") {
    std::atomic<bool> cancel{false};
    auto good = measurePacketErrors(6, 32, 1234, cancel);
    CHECK(good.sent == 6); CHECK(good.received == 6);
    auto noisy = measurePacketErrors(6, -20, 1234, cancel);
    CHECK(noisy.sent == 6); CHECK(noisy.received == 0);
    cancel = true;
    CHECK(measurePacketErrors(6, 32, 1234, cancel).sent == 0);
}

TEST_CASE("RS41 stream yields only CRC-valid GNSS fixes across callback boundaries", "[workbench][map]") {
    std::ifstream input(std::filesystem::path(SDRX_TEST_DATA_DIR)/"rs41-position.hex");
    const std::string encoded((std::istreambuf_iterator<char>(input)),{});
    auto frame=hex(encoded.c_str()); REQUIRE(frame.size()==320);
    double sign=1;
    SECTION("nominal discriminator polarity") {}
    SECTION("inverted discriminator polarity") { sign=-1; }
    bool corrupt=false;
    SECTION("bad GPS3 CRC") { frame[0x118]^=1; corrupt=true; }
    NativeChannel channel(RxKind::Rs41); double phase=0;
    std::vector<cf32> samples(113,cf32(1,0));
    for (int repeat=0;repeat<2;++repeat) for (auto v:frame) for (unsigned b=0;b<8;++b) {
        const double hz=(v & (1<<b) ? 2400.:-2400.)*sign;
        for (int n=0;n<10;++n) {phase+=kTwoPi*hz/48000; samples.push_back(std::polar(1.f,float(phase)));}
    }
    for (size_t i=0;i<samples.size();i+=383) channel.feed(std::span(samples).subspan(i,std::min<size_t>(383,samples.size()-i)),48000,400e6,14000);
    auto reading=channel.reading();
    if (corrupt) { CHECK(reading.targets.empty()); return; }
    REQUIRE(reading.targets.size()==1); auto& t=reading.targets.front();
    CHECK(t.station=="TEST0041"); CHECK(t.text.find("1000 m")!=std::string::npos);
    CHECK(*t.latitude==Catch::Approx(0).margin(.001)); CHECK(*t.longitude==Catch::Approx(90)); CHECK(t.trail.size()==1);
    channel.discontinuity(); CHECK(channel.reading().targets.empty());
}
TEST_CASE("VOR extracts signed AM/FM phase and maps the true outbound radial at the beacon", "[workbench][map]") {
    double magnetic=75.;
    SECTION("east quadrant") {}
    SECTION("west quadrant") { magnetic=296.; }
    NativeChannel rx(RxKind::Vor,45.45,170,false,{},VorSite{"TEST",34.5,-113.5,-5.});
    constexpr double fs=48000;
    std::array<cf32,277> samples;
    for (int block=0;block<380;++block) {
        for (size_t i=0;i<samples.size();++i) {
            const double t=(block*samples.size()+i)/fs, arg=kTwoPi*30*t;
            const double am=1+.3*std::cos(arg-magnetic*kPi/180)+.3*std::cos(kTwoPi*9960*t+16*std::sin(arg));
            samples[i]=cf32(float(am*.5),0);
        }
        rx.feed(samples,fs,100e6,28000);
    }
    auto r=rx.reading(); REQUIRE(r.targets.size()==1); auto& t=r.targets.front();
    REQUIRE(t.radial); CHECK(*t.radial==Catch::Approx(magnetic-5).margin(2)); CHECK(*t.latitude==34.5); CHECK(*t.longitude==-113.5);
}

TEST_CASE("LoRa SF7 chirps and explicit-header payload match independent PHY vectors", "[workbench][lora]") {
    const Bytes expected={29,49,97,1,29,17,61,101,16,22,57,91,127,73,93,111,105,97};
    const Bytes data={'S','D','R','X'}; REQUIRE(chirpSymbols(data)==expected);
    std::vector<cf32> samples(137); constexpr double rate=250000;
    SECTION("independently generated RF burst with timing and carrier offsets") {
        std::ifstream file(std::filesystem::path(SDRX_TEST_DATA_DIR)/"lora-sf7-250k.ci8",std::ios::binary); REQUIRE(file.good());
        std::int8_t b[2]; while(file.read(reinterpret_cast<char*>(b),2)) samples.push_back(cf32(float(b[0])/85,float(b[1])/85)*std::polar(1.f,float(kTwoPi*1300*samples.size()/rate)));
    }
    SECTION("native continuously clocked TX channel") {
        TxChannel c; c.mode=TxMode::Lora;c.text="SDRX";TxMixer tx(std::span(&c,1),int(rate));
        std::array<cf32,401> chunk;for(int i=0;i<70;++i){tx.read(chunk);samples.insert(samples.end(),chunk.begin(),chunk.end());}
    }
    samples.resize(samples.size()+400);
    NativeChannel channel(RxKind::Lora); for(size_t i=0;i<samples.size();i+=641)channel.feed(std::span(samples).subspan(i,std::min<size_t>(641,samples.size()-i)),rate,100e6,145000);
    REQUIRE(channel.reading().text.find("4 B · SDRX")!=std::string::npos);
}

TEST_CASE("AIS application burst round trips HDLC stuffing, binary identifiers and GMSK at noninteger samples per bit", "[workbench][ais]") {
    TxChannel c; c.mode=TxMode::Ais; c.source="123456789"; c.dac=1;c.function=17;c.text="FE FF 53";
    TxMixer tx(std::span(&c,1),50000); NativeChannel rx(RxKind::Ais);
    std::array<cf32,173> samples; for(int i=0;i<30;++i){tx.read(samples);rx.feed(samples,50000,100e6,24000);}
    CHECK(rx.reading().frames==1);CHECK(rx.reading().text=="AIS 8 · MMSI 123456789 · DAC 1 / FI 17 · FEFF53");
    CHECK(std::all_of(samples.begin(),samples.end(),[](auto s){return std::norm(s)==0;}));
    c.source="";CHECK_THROWS(TxMixer(std::span(&c,1),50000));
}

TEST_CASE("FT8 decodes an upstream reference recording from channel IQ across arbitrary blocks", "[workbench][ft8]") {
    TxChannel audio;
    audio.mode=TxMode::Dsb;
    audio.input=std::filesystem::path(SDRX_TEST_DATA_DIR)/"ft8-110145.wav";
    TxMixer source(std::span(&audio,1),48000);
    NativeChannel rx(RxKind::Ft8);
    std::array<cf32,1193> iq;
    for (int n=0;n<16*48000;n+=int(iq.size())) {
        source.read(iq);
        rx.feed(iq,48000,7.1e6,6200);
    }
    for (int k=0;k<300 && rx.reading().text.find("GJ0KYZ RK9AX MO05")==std::string::npos;++k) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        rx.feed(std::span(iq).first(1),48000,7.1e6,6200);
    }
    const auto text=rx.reading().text;
    INFO(text);
    CHECK(text.find("GJ0KYZ RK9AX MO05")!=text.npos);
}

TEST_CASE("DAB decoder relinquishes an empty stream on stop and retune", "[workbench][dab]") {
    if (!BroadcastReceiver::available(Broadcast::Dab)) SKIP("Optional DAB runtime");
    NativeChannel rx(RxKind::Dab);
    std::array<cf32,101> iq{};
    auto start=std::chrono::steady_clock::now();
    for (int k=0;k<5;++k) {
        rx.feed(iq,k%2?2400000:2048000,222e6,1580000);
        std::vector<float> pcm(100,1.f);
        REQUIRE(rx.renderSpeech(pcm));
        CHECK(std::all_of(pcm.begin(),pcm.end(),[](float v){return v==0.f;}));
        rx.discontinuity();
    }
    CHECK(std::chrono::steady_clock::now()-start < std::chrono::seconds(2));
}

TEST_CASE("Analog television recovers a luminance image after an arbitrary field cut", "[workbench][atv]") {
    for (const bool pal:{true,false}) {
        TelevisionFormat format{pal};
        TxChannel channel;
        channel.mode=pal?TxMode::Atv625:TxMode::Atv525;
        channel.picture.resize(format.width*format.height());
        for (int y=0;y<format.height();++y) for (int x=0;x<format.width;++x)
            channel.picture[y*format.width+x]=std::uint8_t((x<160 ? 40:200)+(y<80 ? 16:0));
        TxMixer tx(std::span(&channel,1),2400000);
        NativeChannel rx(pal?RxKind::Atv625:RxKind::Atv525);
        std::array<cf32,1583> chunk;
        for (int k=0;k<120;++k) {
            tx.read(chunk);
            for (auto& z:chunk) z*=cf32(0.4f,0.2f);
            if(k>4) rx.feed(chunk,2400000,100e6,1500000);
        }
        REQUIRE(rx.reading().frames>0);
        int rows,width;
        const auto image=rx.image(rows,&width);
        REQUIRE(rows==format.height()); REQUIRE(width==320);
        for (const int y:{32,190}) for (const int x:{60,240})
            CHECK(std::abs(image[y*width+x]-channel.picture[y*width+x])<=4);
    }
}

TEST_CASE("DRM30 HE-AAC VFO decodes its transmitted service, text and audio across the resamplers", "[workbench][drm]") {
    if (!DrmWriter::available() || !BroadcastReceiver::available(Broadcast::Drm)) SKIP("Optional DRM runtime");
    TxChannel channel; channel.mode=TxMode::Drm; channel.text="SDRX RADIO"; channel.tone=700;
    TxMixer tx(std::span(&channel,1),96000);
    NativeChannel receiver(RxKind::Drm,45.45,170,false,{}, {},"SDRX");
    std::array<cf32,4096> iq;
    std::vector<float> audio(4096);
    double energy=0;
    for (int count=0;count<96000*16;count+=int(iq.size())) {
        tx.read(iq); receiver.feed(iq,96000,7.1e6,22000); receiver.renderSpeech(audio);
        for (auto v:audio) energy+=v*v;
    }
    const auto reading=receiver.reading();
    INFO(reading.status);
    CHECK(reading.status.find("SDRX RADIO")!=std::string::npos);
    CHECK(reading.frames>=48000);
    CHECK(energy>1.);
}

TEST_CASE("Satellite television retains 188-byte MPEG packets through the native VFO and TX mixer", "[workbench][dvbs]") {
    bool s2=false;
    SECTION("DVB-S") {}
    SECTION("DVB-S2") {s2=true;}
    if (!DvbTransport::available(true,s2) || !DvbTransport::available(false,s2)) SKIP("Optional DVB-S helpers");
    QTemporaryDir dir; REQUIRE(dir.isValid());
    const auto base=std::filesystem::path(dir.path().toStdWString());
    const auto input=base/"source.ts", output=base/"recovered.ts";
    std::array<std::uint8_t,188> packet;
    {std::ofstream file(input,std::ios::binary);
     for (unsigned k=0;k<256;++k) {
        packet[0]=0x47; packet[1]=0x01; packet[2]=0x00; packet[3]=0x10|(k&15);
        for(int j=4;j<188;++j) packet[j]=std::uint8_t((j*j+7*k)^j);
        file.write(reinterpret_cast<const char*>(packet.data()),188);
     }}
    TxChannel channel;channel.mode=s2 ? TxMode::DvbS2 : TxMode::DvbS;channel.symbolRate=125000;channel.input=input;
    TxMixer tx(std::span(&channel,1),250000);
    std::array<cf32,4096> iq;
    {
        NativeChannel rx(s2 ? RxKind::DvbS2 : RxKind::DvbS,45.45,170,false,output,{},"",125000);
        for (int k=0;k<400;++k) {
            tx.read(iq);rx.feed(iq,250000,100e6,175000);
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
            if (rx.reading().frames>100) break;
        }
        for(int k=0;k<150 && rx.reading().frames<=100;++k){
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
            tx.read(iq);rx.feed(iq,250000,100e6,175000);
        }
        INFO(rx.reading().status);
        REQUIRE(rx.reading().frames>100);
    }
    std::ifstream saved(output,std::ios::binary);
    int checked=0;
    while(saved.read(reinterpret_cast<char*>(packet.data()),188)) {
        const unsigned k=(183u*(unsigned(packet[4]^4)-16))&255; // inverse of 7 modulo 256
        bool intact=packet[0]==0x47 && packet[1]==1 && packet[2]==0 && packet[3]==(0x10|(k&15));
        for(int j=4;j<188 && intact;++j) intact=packet[j]==std::uint8_t((j*j+7*k)^j);
        if(intact) ++checked;
    }
    CHECK(checked>80);
}

TEST_CASE("Terrestrial TV recovers the original transport packets from the TX mixer", "[workbench][dvbt]") {
    if (!terrestrialAvailable()) SKIP("Optional terrestrial modem");
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto root = std::filesystem::path(dir.path().toStdWString());
    const auto input = root / "station.ts";
    std::array<std::array<uint8_t,188>,256> reference{};
    {
        std::ofstream stream(input, std::ios::binary);
        for (size_t n=0; n<reference.size(); ++n) {
            auto& p=reference[n];
            p[0]=0x47; p[1]=1; p[2]=0x23; p[3]=0x10|(n&15); p[4]=uint8_t(n);
            for (size_t j=5; j<p.size(); ++j) p[j]=uint8_t(j*n+(j>>2));
            stream.write(reinterpret_cast<const char*>(p.data()), p.size());
        }
    }
    bool t2=false;
    SECTION("DVB-T 7 MHz") {}
    SECTION("DVB-T2 1.712 MHz") { t2=true; }
    const int khz=t2 ? 1712 : 7000;
    const int rate=t2 ? 2400000 : 8000000;
    const auto output=root/"received.ts";
    {
        TxChannel ch; ch.input=input; ch.mode=t2 ? TxMode::DvbT2 : TxMode::DvbT; ch.tvWidthKhz=khz;
        TxMixer mixer(std::span(&ch,1),rate);
        NativeChannel rx(t2 ? RxKind::DvbT2 : RxKind::DvbT,45.45,170,false,output,{},"",250000,khz);
        std::array<cf32,8191> samples;
        for (size_t n=0; n<size_t(rate)*4 && rx.reading().frames<512; n+=samples.size()) {
            mixer.read(samples); rx.feed(samples,rate,100e6,1000.*khz);
        }
        REQUIRE(rx.reading().frames>=512);
    }
    std::ifstream stream(output,std::ios::binary);
    std::array<uint8_t,188> packet;
    size_t read=0; uint8_t seq=0;
    while (stream.read(reinterpret_cast<char*>(packet.data()),packet.size())) {
        REQUIRE(packet==reference[packet[4]]);
        if (read++) REQUIRE(packet[4]==seq);
        seq=uint8_t(packet[4]+1);
    }
    CHECK(read>=512);
}

TEST_CASE("Mode I ETI mixer sends a titled and audible programme to an independent DAB receiver", "[workbench][eti]") {
    if (!etiAvailable() || !BroadcastReceiver::available(Broadcast::Dab)) SKIP("Optional DAB modems");
    TxChannel ch;
    ch.mode=TxMode::DabEnsemble;
    ch.input=std::filesystem::path(SDRX_TEST_DATA_DIR).parent_path().parent_path()/"demo"/"dab_sdrx.eti";
    TxMixer mixer(std::span(&ch,1),2048000);
    BroadcastReceiver rx(Broadcast::Dab,2048000,"SDRX Tone");
    std::string status;
    std::array<cf32,16384> iq;
    std::vector<float> pcm(2048);
    double energy=0, toneI=0, toneQ=0;
    size_t heard=0;
    for (int block=0; block<1750 && heard<16384; ++block) {
        mixer.read(iq); rx.feed(iq,status);
        if (rx.audioFrames()>heard) {
            const auto count=std::min<size_t>(1024,rx.audioFrames()-heard);
            pcm.resize(count*2);rx.render(pcm);
            for (size_t i=0;i<count;++i) {
                const double phase=kTwoPi*1000*(heard+i)/48000.;
                toneI+=pcm[i*2]*std::cos(phase); toneQ+=pcm[i*2]*std::sin(phase); energy+=pcm[i*2]*pcm[i*2];
            }
            heard+=count;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    INFO(status);
    REQUIRE(status.find("SDRX Ensemble")!=std::string::npos);
    REQUIRE(status.find("SDRX Tone")!=std::string::npos);
    REQUIRE(heard>=8192);
    CHECK(energy/heard>0.0001);
    CHECK((toneI*toneI+toneQ*toneQ)/(energy*heard)>0.2);
}

TEST_CASE("Hydrogen spectrum uses sample time and a signed topocentric velocity; continuum power stays in dBFS", "[workbench][astronomy]") {
    QTemporaryDir dir; REQUIRE(dir.isValid());
    const auto path=std::filesystem::path(dir.path().toStdWString())/"scan.csv";
    const double rest=1420405751.77;
    bool solar=false; SECTION("integrated hydrogen spectrum") {} SECTION("solar/SID radiometry") {solar=true;}
    Observatory obs(solar ? Observation::Solar : Observation::Hydrogen, 32768, rest, 24000,.125,path);
    std::vector<cf32> signal(4096);
    for (size_t i=0;i<signal.size();++i) signal[i]=std::polar(.25f,float(-kTwoPi*i*4096/32768.));
    REQUIRE_FALSE(obs.feed(std::span(signal).first(100)));
    auto m=obs.feed(std::span(signal).subspan(100)); REQUIRE(m.has_value());
    CHECK(std::abs(m->elapsed-.125)<1e-8); CHECK(std::abs(m->powerDb+12.0412)<.001);
    if (!solar) { CHECK(m->hasLine); CHECK(std::abs(m->peakHz-(rest-4096))<1); CHECK(m->velocity>0.86); }
    CHECK(std::filesystem::file_size(path)>100);
}

TEST_CASE("Two-contact paddle maintains dit, dah, spacing and squeeze memory", "[cw]") {
    PaddleKeyer key;
    std::string keyed;
    for (int i=0;i<28;++i) keyed+=key.sample(i<13 ? 3u : 0u,3) ? '1' : '0';
    REQUIRE(keyed=="1110001111111110001110000000");
}
