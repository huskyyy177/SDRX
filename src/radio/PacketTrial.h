#pragma once
#include <atomic>
#include <cstdint>

namespace sdrx::radio {
struct PacketTrialResult { int sent = 0, received = 0; };
PacketTrialResult measurePacketErrors(int packets, double snrDb, std::uint32_t seed, const std::atomic<bool>& cancel);
}
