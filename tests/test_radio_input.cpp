#include "core/ReceiverEngine.h"
#include "radio/RadioInput.h"
#include "radio/Transmit.h"
#include <bit>
#include "radio/RemoteFrames.h"
#include <catch2/catch_test_macros.hpp>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QUdpSocket>
#include <QtEndian>

using namespace sdrx;
using namespace sdrx::radio;
namespace {
template<class F> bool until(F predicate) {
    QElapsedTimer deadline;
    deadline.start();
    do {
        if (predicate()) return true;
        QThread::msleep(2);
    } while (deadline.elapsed() < 3000);
    return false;
}

// The fixture is a local peer with explicit control over tune acknowledgments.
struct KiwiPeer {
    QTcpServer server;
    QTcpSocket* peer = nullptr;
    QByteArray incoming;
    void accept() {
        REQUIRE(server.waitForNewConnection(3000));
        peer = server.nextPendingConnection();
        REQUIRE(until([&]{ peer->waitForReadyRead(5); incoming += peer->readAll(); return incoming.contains("\r\n\r\n"); }));
        REQUIRE(incoming.startsWith("GET /"));
        REQUIRE(incoming.contains("/SND HTTP/1.1\r\n"));
        QByteArray key;
        for (const auto& line : incoming.split('\n'))
            if (line.startsWith("Sec-WebSocket-Key:")) key = line.mid(18).trimmed();
        REQUIRE(key.size() == 24);
        incoming.clear();
        auto hash = QCryptographicHash::hash(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", QCryptographicHash::Sha1).toBase64();
        peer->write("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + hash + "\r\n\r\n");
        peer->flush();
    }
    bool command(const QByteArray& expected) {
        return until([&]{
            peer->waitForReadyRead(5);
            incoming += peer->readAll();
            while (incoming.size() >= 6) {
                auto length = quint8(incoming[1]) & 127;
                if (incoming.size() < 6+length) break;
                QByteArray payload = incoming.mid(6,length);
                for (int i=0; i<length; ++i) payload[i] ^= incoming[2+i%4];
                incoming.remove(0,6+length);
                if (payload == expected) return true;
            }
            return false;
        });
    }
    void send(const QByteArray& payload) {
        REQUIRE(payload.size() <= 125);
        QByteArray frame = QByteArray::fromHex("82");
        frame += char(payload.size());
        peer->write(frame + payload);
        peer->flush();
    }
    void sound(quint8 flags, quint32 sequence, qint16 level) {
        QByteArray data(20 + 4*8, 0);
        data.replace(0,3,"SND");
        data[3] = char(flags);
        qToLittleEndian(sequence, data.data()+4);
        for (int i=20; i<data.size(); i+=4) {
            if (flags & 0x80) qToLittleEndian(level, data.data()+i);
            else qToBigEndian(level, data.data()+i);
        }
        send(data);
    }
};
}

TEST_CASE("Queued losses belong only to the next accepted IQ and never split a good run early","[network][gaps]") {
    IqQueue q(8);
    std::array<cf32,16> a{},b{},out{};
    a.fill({1,0}); b.fill({-1,0});
    REQUIRE(q.write(a.data(),11)==8);
    REQUIRE(q.read(out.data(),3)==3); REQUIRE_FALSE(q.lastGap());
    REQUIRE(q.write(b.data(),6)==3);
    REQUIRE(q.read(out.data(),9)==5); CHECK_FALSE(q.lastGap());
    CHECK(out[4].real()==1);
    REQUIRE(q.read(out.data(),8)==3);
    CHECK(q.lastGap().has(Gap::LocalQueue)); CHECK(q.lastGap().samples==3); CHECK(out[0].real()==-1);
    SampleGap restart; restart.add(Gap::SenderRestart); q.mark(restart);
    REQUIRE(q.write(a.data(),4)==4); REQUIRE(q.read(out.data(),2)==2);
    CHECK(q.lastGap().unknown); CHECK(q.lastGap().samples==3); CHECK(q.lastGap().has(Gap::SenderRestart));
    REQUIRE(q.read(out.data(),3)==2); CHECK_FALSE(q.lastGap());
}
TEST_CASE("FEC reordering, delayed frames, missing frames and sender epochs are distinct","[network][gaps]") {
    std::vector<cf32> iq(remoteFrameSamples,{.25f,0});
    RemoteDecoder d;
    std::vector<SampleGap> gaps;
    auto accept=[&](auto,double,double){gaps.push_back(d.lastGap());};
    auto feed=[&](int seq,int drop=0,double hz=100e6) {
        auto packets=encodeRemote(iq,quint16(seq),240000,hz,2);
        for (const auto& p:packets) if (p[2]==0 || p[2]>drop) d.push(p,accept);
    };
    feed(65534); feed(0); feed(65535,2); feed(65535);
    REQUIRE(gaps.size()==3); CHECK(d.repaired==2); CHECK(d.lost==0);
    feed(1,3); feed(2); feed(3); feed(4); feed(1);
    REQUIRE(gaps.size()==6); CHECK(d.lost==1); CHECK(d.lostSamples==remoteFrameSamples);
    CHECK(gaps[3].has(Gap::RemoteFrame)); CHECK(gaps[3].samples==remoteFrameSamples); CHECK_FALSE(gaps[4]);
    feed(6,0,101e6); feed(7,0,101e6); feed(8,0,101e6);
    REQUIRE(gaps.size()==9); CHECK(gaps[6].has(Gap::Retune)); CHECK(gaps[6].unknown);
    CHECK(d.unknownFrames==1); CHECK(d.lost==2);
    feed(0,0,101e6);
    REQUIRE(gaps.size()==10); CHECK(gaps.back().has(Gap::SenderRestart)); CHECK(d.restarts==1);
    feed(1,0,101e6); CHECK_FALSE(gaps.back());
}
TEST_CASE("Loss across a remote sequence wrap does not restart the sender","[network][gaps]") {
    RemoteDecoder decoder;
    const std::vector<cf32> iq(remoteFrameSamples,{.125f,.25f});
    std::vector<SampleGap> gaps;
    const auto send=[&](quint16 seq) {
        const auto packets=encodeRemote(iq,seq,240000,100e6,0);
        for (const auto& packet:packets)
            decoder.push(packet,[&](auto,double,double){gaps.push_back(decoder.lastGap());});
    };
    // Three missing frames span the reorder window. Frame zero is a normal
    // rollover, even though its timestamp is newer and its sequence is low.
    send(65532); send(0); send(1); send(2);
    REQUIRE(gaps.size()==4);
    CHECK(decoder.restarts==0);
    CHECK(decoder.lost==3);
    CHECK(decoder.lostSamples==3*remoteFrameSamples);
    CHECK(gaps[1].has(Gap::RemoteFrame));
    CHECK(gaps[1].frames==3);
    CHECK_FALSE(gaps[1].unknown);
    CHECK_FALSE(gaps[2]);
    CHECK_FALSE(gaps[3]);
}
TEST_CASE("Network I/Q keeps negotiated frequency with the samples across a retune", "[workbench][network]") {
    int argc = 1;
    char name[] = "radio-input";
    char* argv[] = {name, nullptr};
    QCoreApplication app(argc, argv);
    SECTION("Kiwi discards queued and in-flight audio until the new IQ tune arrives") {
        KiwiPeer kiwi;
        REQUIRE(kiwi.server.listen(QHostAddress::LocalHost));
        RadioInput rx(Input::Kiwi, {"127.0.0.1", kiwi.server.serverPort()}, 7200000);
        REQUIRE(rx.start(nullptr));
        kiwi.accept();
        REQUIRE(kiwi.command("SET auth t=kiwi p="));
        kiwi.send("MSG down=0 sample_rate=16000");
        REQUIRE(kiwi.command("SET mod=iq low_cut=-5000 high_cut=5000 freq=7200.000"));
        kiwi.sound(0x0c, 1, 8192);
        REQUIRE(until([&]{ return rx.ready(); }));
        std::array<cf32,16> block{};
        REQUIRE(rx.read(block.data(), 3) == 3);
        CHECK(block[0] == cf32(.25f, 0));
        CHECK(rx.lastReadCenterFrequency() == 7200000);
        CHECK(rx.streamSampleRate() == 16000);
        REQUIRE(rx.setCenterFrequency(7300000));
        REQUIRE(kiwi.command("SET mod=iq low_cut=-5000 high_cut=5000 freq=7300.000"));
        CHECK(rx.lastReadCenterFrequency() == 7200000);
        CHECK(rx.read(block.data(), block.size()) == 0);
        kiwi.sound(0x08, 2, 8192); // stale IQ
        kiwi.sound(0x04, 3, 8192); // real-audio header cannot acknowledge IQ
        kiwi.sound(0x8c, 4, -16384);
        REQUIRE(until([&]{ return rx.ready(); }));
        REQUIRE(rx.read(block.data(), block.size()) == 8);
        CHECK(block[0] == cf32(-.5f, 0));
        CHECK(rx.lastReadCenterFrequency() == 7300000);
        rx.stop();
    }
    SECTION("Remote interpolation stops before missing IQ, then resumes on an exact mark") {
        QUdpSocket sender,reserve;
        REQUIRE(reserve.bind(QHostAddress::LocalHost,0));
        const auto port=reserve.localPort(); reserve.close();
        RadioInput rx(Input::Remote,InputSettings{"127.0.0.1",port,48000},100e6,false);
        REQUIRE(rx.start(nullptr)); QThread::msleep(40);
        for (int seq:{0,1,3,4,5,6}) {
            std::vector<cf32> iq(remoteFrameSamples,cf32(seq<2 ? .5f : -.5f,0));
            for (const auto& p:encodeRemote(iq,seq,48000,100e6,4)) {
                if (seq==1 && p[2]==12) continue;
                REQUIRE(sender.writeDatagram(reinterpret_cast<const char*>(p.data()),512,QHostAddress::LocalHost,port)==512);
                if ((p[2]&15)==15) QThread::msleep(1);
            }
        }
        REQUIRE(until([&]{return rx.inputLoss().lostFrames>=1;}));
        std::array<cf32,777> out{};
        bool changed=false;
        for (int reads=0;reads<100 && !changed;++reads) {
            auto n=rx.read(out.data(),out.size()); REQUIRE(n>0);
            const auto gap=rx.lastReadGap().value();
            if (gap) {
                CHECK(gap.has(Gap::RemoteFrame)); CHECK(gap.samples==remoteFrameSamples); changed=true;
            }
            REQUIRE(std::all_of(out.begin(),out.begin()+n,[&](cf32 v){return v.real()==(changed ? -.5f : .5f);}));
        }
        CHECK(changed); CHECK(rx.droppedSamples()==remoteFrameSamples);
        CHECK(rx.inputLoss().repairedShards==1); CHECK(rx.inputLoss().queueDropped==0);
        rx.stop();
    }
    SECTION("Remote metadata labels the FFT and ends a recording when its sender retunes") {
        QUdpSocket sender, reserve;
        REQUIRE(reserve.bind(QHostAddress::LocalHost, 0));
        const auto port = reserve.localPort();
        reserve.close();
        SpectrumConfig spectrum;
        spectrum.fftSize = 256;
        std::atomic<double> fftCenter{0}, fftRate{0};
        ReceiverEngine engine(std::make_unique<RadioInput>(Input::Remote, InputSettings{"127.0.0.1", port, 240000}, 100e6), spectrum, {}, nullptr);
        engine.setFrameCallback([&](auto frame){ fftRate = frame->sampleRate; fftCenter = frame->centerFrequency; });
        REQUIRE(engine.start(false));
        std::vector<cf32> iq(remoteFrameSamples, cf32(.25f, -.125f));
        quint16 sequence = 0;
        auto sendFrame = [&](double hz) {
            for (const auto& packet : encodeRemote(iq, sequence++, 48000, hz, 0)) {
                REQUIRE(sender.writeDatagram(reinterpret_cast<const char*>(packet.data()), packet.size(), QHostAddress::LocalHost, port) == qint64(packet.size()));
                if ((packet[2] & 15) == 15) QThread::msleep(1);
            }
        };
        REQUIRE(until([&]{ sendFrame(91e6); return fftCenter == 91e6; }));
        CHECK(fftRate == 48000);
        CHECK(engine.sourceInfo().centerFrequency == 91e6);
        CHECK_FALSE(engine.setCenterFrequency(92e6));
        QTemporaryDir dir;
        auto path = std::filesystem::path(dir.filePath("confirmed-lo.wav").toStdWString());
        REQUIRE(engine.startIqRecording(path));
        REQUIRE(until([&]{ sendFrame(91e6); return engine.stats().iqRecordingBytes > 0; }));
        REQUIRE(until([&]{ sendFrame(92e6); return fftCenter == 92e6; }));
        CHECK(engine.stats().iqRecording);
        engine.stop();
        WavIqSource wav(path, false, false);
        REQUIRE(wav.isOpen());
        CHECK(wav.info().centerFrequency == 91e6);
        CHECK(wav.info().sampleRate == 48000);
        WavIqSource retuned(path.parent_path() / "confirmed-lo.part002.wav", false, false);
        REQUIRE(retuned.isOpen());
        CHECK(retuned.info().centerFrequency == 92e6);
    }
}

TEST_CASE("Raw and remote network sources feed the transmit mixer on loopback", "[netmix]") {
    int argc=1;char name[]="tx-input";char* argv[]={name,nullptr};QCoreApplication app(argc,argv);
    for(auto mode : {TxMode::UdpInput,TxMode::RemoteInput}) {
        CAPTURE(int(mode));QUdpSocket peer,port;REQUIRE(port.bind(QHostAddress::LocalHost,0));
        TxChannel channel;channel.mode=mode;channel.listenPort=port.localPort();port.close();
        std::atomic<bool> cancel=false;TxMixer tx(std::span(&channel,1),48000,&cancel);
        std::vector<cf32> iq(remoteFrameSamples,cf32(.25f,-.375f));
        const auto send=[&](const char* data,int n){REQUIRE(peer.writeDatagram(data,n,QHostAddress::LocalHost,channel.listenPort)==n);};
        QThread::msleep(45);
        if(mode==TxMode::RemoteInput) {
            for(int seq=0;seq<4;++seq) for(const auto& packet:encodeRemote(iq,seq,48000,1e6,3)) {
                send(reinterpret_cast<const char*>(packet.data()),int(packet.size())); if((packet[2]&15)==15) QThread::msleep(1);
            }
        } else {
            QByteArray raw(1024,0);for(int i=0;i<1024;i+=8) {
                qToLittleEndian(std::bit_cast<quint32>(.25f),raw.data()+i);qToLittleEndian(std::bit_cast<quint32>(-.375f),raw.data()+i+4);
            }
            for(int i=0;i<12;++i)send(raw.constData(),int(raw.size()));
        }
        std::array<cf32,257> output; REQUIRE_NOTHROW(tx.read(output));
        CHECK(std::abs(output[160]-cf32(.25f,-.375f)*.85f)<.0001f);
        cancel=true;CHECK_THROWS(tx.read(output));
    }
}
