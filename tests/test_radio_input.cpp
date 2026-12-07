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
