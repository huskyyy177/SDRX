#include "core/SharedIq.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#endif
namespace sdrx {
#ifdef _WIN32
namespace {
constexpr unsigned slots = 32, capacity = 4096;
struct alignas(64) Header {
    char magic[8]; std::uint32_t version, slotCount, slotSize, frameCapacity;
    LONG64 latest;
};
struct alignas(64) Slot {
    LONG64 guard;
    std::uint64_t session;
    double rate, center;
    std::uint32_t frames;
    char reserved[28];
    float iq[2 * capacity];
};
struct Ring { Header header; Slot blocks[slots]; };
static_assert(sizeof(Header) == 64 && offsetof(Slot, iq) == 64 && offsetof(Header, latest) == 24);
}
#endif
struct SharedIq::State {
#ifdef _WIN32
    HANDLE handle = nullptr;
    Ring* ring = nullptr;
    std::uint64_t session = 0, sequence = 0;
    ~State() { if (ring) UnmapViewOfFile(ring); if (handle) CloseHandle(handle); }
#endif
};
SharedIq::SharedIq(std::unique_ptr<State> state) : state_(std::move(state)) {}
SharedIq::~SharedIq() = default;
std::shared_ptr<SharedIq> SharedIq::create(const std::string& key, std::string& error) {
#ifdef _WIN32
    if (key.empty() || key.size() > 64 || key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string::npos) {
        error = "--iq-shm requires 1-64 letters, digits, underscores or hyphens"; return {};
    }
    const std::wstring name = L"Local\\SDRX-IQ-" + std::wstring(key.begin(), key.end());
    auto state = std::make_unique<State>();
    state->handle = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Ring), name.c_str());
    if (!state->handle || GetLastError() == ERROR_ALREADY_EXISTS) { error = "IQ mapping unavailable or already in use"; return {}; }
    state->ring = static_cast<Ring*>(MapViewOfFile(state->handle, FILE_MAP_WRITE, 0, 0, sizeof(Ring)));
    if (!state->ring) { error = "Cannot map shared IQ ring"; return {}; }
    auto& h = state->ring->header;
    std::memcpy(h.magic, "SDRXIQ1", 8); h.version = 1; h.slotCount = slots;
    h.slotSize = sizeof(Slot); h.frameCapacity = capacity;
    return std::shared_ptr<SharedIq>(new SharedIq(std::move(state)));
#else
    (void)key; error = "Shared IQ requires Windows"; return {};
#endif
}
void SharedIq::restart() {
#ifdef _WIN32
    ++state_->session;
#endif
}
void SharedIq::publish(const void* data, std::size_t frames, double rate, double center) {
#ifdef _WIN32
    auto* src = static_cast<const char*>(data);
    while (frames) {
        const auto count = std::min<std::size_t>(frames, capacity);
        const auto seq = ++state_->sequence;
        auto& slot = state_->ring->blocks[(seq - 1) % slots];
        InterlockedExchange64(&slot.guard, 2 * seq - 1);
        slot.session = state_->session; slot.rate = rate; slot.center = center;
        slot.frames = static_cast<std::uint32_t>(count);
        std::memcpy(slot.iq, src, count * 8);
        InterlockedExchange64(&slot.guard, 2 * seq);
        InterlockedExchange64(&state_->ring->header.latest, seq);
        frames -= count; src += count * 8;
    }
#else
    (void)data; (void)frames; (void)rate; (void)center;
#endif
}
}
