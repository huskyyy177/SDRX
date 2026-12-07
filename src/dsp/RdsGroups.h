#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <optional>
#include <map>
#include <vector>

namespace sdrx {

struct RdsNetwork {
    bool tp = false;
    std::optional<bool> ta;
    std::string ps;
    std::vector<unsigned> afKhz;
    std::array<std::uint8_t,8> name{};
    unsigned segments = 0;
};
struct RdsStatus {
    double tunedHz = 0; // RF identity assigned by the demodulator alongside the decoded group.
    std::optional<bool> ta;
    std::vector<unsigned> afKhz;
    std::optional<std::int64_t> clockUtc;
    int localOffsetMinutes = 0;
    std::map<std::uint16_t,RdsNetwork> networks;
    bool synced = false;
    std::uint16_t pi = 0;
    std::uint8_t pty = 0;
    bool tp = false;
    std::string programService;
    std::string radioText;
    std::uint64_t goodGroups = 0;
    std::uint64_t badBlocks = 0;
};

// The input consists of differentially decoded RDS bits, most significant bit
// first. Only complete A/B/C(or C')/D groups with valid checkwords are accepted.
// This object is confined to the DSP thread; RdsDecoder publishes snapshots.
class RdsGroupDecoder {
public:
    void reset();
    void pushBit(bool bit);
    RdsStatus status() const { return status_; }
    std::uint64_t goodGroups() const { return status_.goodGroups; }
    bool synced() const { return status_.synced; }

private:
    static std::uint16_t syndrome(std::uint32_t word);
    void acceptGroup();
    void clearIdentity();
    void acceptProgramService();
    void acceptRadioText();
    void acceptClock();
    void acceptNetwork();
    bool skipAmAf_ = false;
    void restartSearch();

    RdsStatus status_;
    std::uint32_t shift_ = 0;
    unsigned validBits_ = 0;
    unsigned nextBlock_ = 0;
    unsigned bitsToBoundary_ = 0;
    bool aligned_ = false;
    unsigned bitsSinceGroup_ = 0;
    std::array<std::uint16_t, 4> group_{};
    std::array<std::uint8_t, 8> ps_{};
    std::array<unsigned, 4> psRepeats_{};
    std::array<std::uint8_t, 64> rt_{};
    std::uint16_t rtSegments_ = 0;
    int rtFlag_ = -1;
    bool rtVersionB_ = false;
};

} // namespace sdrx
