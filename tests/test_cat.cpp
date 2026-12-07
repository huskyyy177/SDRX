#include "app/CatProtocol.h"
#include <catch2/catch_test_macros.hpp>
#include <array>

using namespace sdrx;

TEST_CASE("CAT frames commands and keeps the two receive VFOs independent", "[cat]") {
    CatProtocol protocol;
    std::array<qint64, 2> vfos{100000000, 100025000};
    char mode = '4';
    int selected = 0;
    const CatReceiver receiver{
        [&](int vfo) { return vfos.at(vfo); },
        [&](int vfo, qint64 hz) { vfos.at(vfo) = hz; return true; },
        [&] { return mode; },
        [&](char code) { if (code != '2') return false; mode = code; return true; },
        [&] { return selected; },
        [&](int index) { selected = index; return true; }
    };
    REQUIRE(protocol.receive("FA001000", receiver).isEmpty());
    REQUIRE(protocol.receive("01000;FA;FB;ID;AI;CB;TB;", receiver)
        == "FA00100001000;FB00100025000;ID019;AI0;CB0;TB0;");
    REQUIRE(protocol.receive("\r\nFR1;MD2;MD;FR;IF;", receiver)
        == "MD2;FR1;IF00100025000     000000000002100000 ;");
    REQUIRE(protocol.receive("FB0010004x000;TX;FA00000000000;MD7;", receiver) == "?;?;?;?;");
    REQUIRE(protocol.receive(QByteArray(128, 'x') + ";FA;", receiver) == "?;FA00100001000;");
    REQUIRE(vfos[1] == 100025000);
}
