#pragma once
#include "core/Types.h"
#include <memory>

namespace sdrx {
// One reusable device buffer and plan, owned by the spectrum worker thread.
class GpuFft {
public:
    static std::unique_ptr<GpuFft> create(std::size_t size);
    ~GpuFft();
    bool forward(const cf32* input, cf32* output);
private:
    struct State;
    explicit GpuFft(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};
}
