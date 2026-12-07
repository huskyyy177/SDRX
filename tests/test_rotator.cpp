#include "radio/Navigation.h"
#include "radio/AprsNetwork.h"
#include "radio/Rotator.h"
#include "radio/ShuttleDial.h"
#include <catch2/catch_test_macros.hpp>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTcpServer>
#include <QThread>

using namespace sdrx::radio;
namespace {
template<class F> bool waitFor(F predicate) {
    QElapsedTimer elapsed;
    elapsed.start();
    do {
        QCoreApplication::processEvents();
        if (predicate()) return true;
        QThread::msleep(2);
    } while (elapsed.elapsed() < 2500);
    return false;
}
}
TEST_CASE("Rotator wire commands agree with reported position before motion", "[workbench][rotator]") {
    int argc = 1;
    char name[] = "rotator";
    char* argv[] = {name, nullptr};
    QCoreApplication app(argc, argv);
    const struct Exchange { QString protocol; QByteArray query, position, point, stop; } cases[] = {
        {"rotctld", "p\n", "123.40\n22.50\n", "P 135.00 24.00\n", "S\n"},
        {"gs232", "C2\r", "AZ=123  EL=022\r\n", "W135 024\r", "S\r"},
        {"gs232", "C2\r", "+0123+0022\r", "W135 024\r", "S\r"},
        {"spid", QByteArray::fromHex("57000000000000000000001f20"), QByteArray::fromHex("570408030402030802050a20"),
                 QByteArray::fromHex("573039393002333834300a2f20"), QByteArray::fromHex("57000000000000000000000f20")}
    };
    for (const auto& row : cases) {
        CAPTURE(row.protocol.toStdString());
        QTcpServer server;
        REQUIRE(server.listen(QHostAddress::LocalHost));
        Rotator rotor;
        REQUIRE(rotor.connectDevice(row.protocol, QString("tcp://127.0.0.1:%1").arg(server.serverPort()), 9600));
        REQUIRE_FALSE(rotor.point(135,24));
        REQUIRE(waitFor([&]{ return server.hasPendingConnections(); }));
        auto peer = server.nextPendingConnection();
        REQUIRE(waitFor([&]{ return peer->bytesAvailable() >= row.query.size(); }));
        REQUIRE(peer->readAll() == row.query);
        peer->write(row.position.first(3)); peer->flush();
        QCoreApplication::processEvents();
        REQUIRE_FALSE(rotor.ready());
        peer->write(row.position.mid(3)); peer->flush();
        REQUIRE(waitFor([&]{ return rotor.ready(); }));
        CHECK(std::abs(rotor.azimuth()-123.4) < .5);
        CHECK(std::abs(rotor.elevation()-22.5) <= .5);
        CHECK_FALSE(rotor.point(135,-1));
        REQUIRE(rotor.point(135,24));
        REQUIRE(waitFor([&]{ return peer->bytesAvailable() >= row.point.size(); }));
        CHECK(peer->readAll() == row.point);
        rotor.stopMotion();
        REQUIRE(waitFor([&]{ return peer->bytesAvailable() >= row.stop.size(); }));
        CHECK(peer->readAll() == row.stop);
        rotor.disconnectDevice();
        CHECK_FALSE(rotor.ready());
    }
}
TEST_CASE("Pass capture applies one preset per acquisition and fixes Doppler to the published downlink", "[workbench][satellite]") {
    PassTuning pass;
    constexpr double downlink = 145e6;
    REQUIRE_FALSE(pass.update(downlink,-1,3450));
    auto first = pass.update(downlink,.3,3200.8);
    REQUIRE(first);
    CHECK(first->acquire);
    CHECK(first->frequency == downlink+3201);
    CHECK_FALSE(pass.update(downlink,.4,3200.9));
    auto next = pass.update(downlink,30,-100);
    REQUIRE(next);
    CHECK_FALSE(next->acquire);
    CHECK(next->frequency == downlink-100);
    REQUIRE_FALSE(pass.update(downlink,-3,-3000));
    auto later = pass.update(downlink,1,-100);
    REQUIRE(later);
    CHECK(later->acquire);
}

TEST_CASE("Contour reports preserve jog direction through wraparound and debounce the mute button", "[shuttle]") {
    sdrx::ShuttleReports shuttle(true);
    std::array<std::uint8_t,5> wire{0,255,0,0,0};
    REQUIRE(shuttle.decode(wire)->steps==0);
    wire={7,1,0,16,0};
    const auto forward=shuttle.decode(wire);
    REQUIRE(forward); CHECK(forward->steps==2); CHECK(forward->ring==7); CHECK(forward->mute);
    wire[0]=249;wire[1]=254;
    const auto reverse=shuttle.decode(wire);
    REQUIRE(reverse); CHECK(reverse->steps==-3); CHECK(reverse->ring==-7); CHECK_FALSE(reverse->mute);
    wire[0]=8; CHECK_FALSE(shuttle.decode(wire));
    CHECK_FALSE(shuttle.decode(std::span(wire).first(4)));
}

TEST_CASE("APRS-IS signs in for receive only and merges timestamped station fixes", "[aprsis]") {
    int argc=1;char name[]="aprs-is-test";char* argv[]={name,nullptr};QCoreApplication app(argc,argv);
    QTcpServer server;REQUIRE(server.listen(QHostAddress::LocalHost));
    AprsNetwork client;client.open(QString("127.0.0.1:%1").arg(server.serverPort()),"MAP-1",40.,-70.,50);
    REQUIRE(waitFor([&]{return server.hasPendingConnections();}));auto* peer=server.nextPendingConnection();
    REQUIRE(waitFor([&]{return peer->canReadLine();}));CHECK(peer->readLine().startsWith("user MAP-1 pass -1 vers SDRX"));
    peer->write("# logresp MAP-1 unverified\r\nMAP-1>APRS,qAR,GATE:@201010z4903.50N/07201.75W-Test\r\nMAP-1>APRS,qAR,GATE:!4904.50N/07201.75W-Moved\r\n");
    peer->flush(); REQUIRE(waitFor([&]{return client.messages().size()==2;})); REQUIRE(client.targets().size()==1);
    const auto fix=client.targets().front().toMap();CHECK(fix.value("source").toString()=="IGate GATE");CHECK(fix.value("trail").toList().size()==2);
    CHECK(std::abs(fix.value("lat").toDouble()-49.075)<.00001);client.close();CHECK(client.targets().empty());
}
TEST_CASE("Aircraft pointing uses the observer horizon and height", "[rotator]") {
    const auto east=terrestrialLook(0,0,0,.5,10000), overhead=terrestrialLook(45,15,45,15,3000);
    CHECK(std::abs(east.value("az").toDouble()-90)<.1);CHECK(east.value("el").toDouble()>8);
    CHECK(std::abs(overhead.value("el").toDouble()-90)<.05);CHECK(terrestrialLook(100,0,0,0,100).empty());
}
