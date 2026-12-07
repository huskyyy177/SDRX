#include "PluginApi.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace {

struct AgcState {
    const sdrx_host_api* host = nullptr;
    float envelope = 0.0f;
    float gain = 1.0f;
    float attack = 0.0f;
    float release = 0.0f;
    float targetLevel = 0.125f; // about -18 dBFS
    float maxGain = 5.0f;
};

void* createProcessor(const sdrx_host_api* host, const char* config) {
    (void)config;
    auto* state = new AgcState();
    state->host = host;
    const float sampleRate = 48000.0f;
    state->attack = 1.0f - std::exp(-1.0f / (sampleRate * 0.008f));
    state->release = 1.0f - std::exp(-1.0f / (sampleRate * 0.250f));
    if (host != nullptr && host->log != nullptr) {
        host->log(2, "demo-agc", "created");
    }
    return state;
}

void destroyProcessor(void* instance) {
    delete static_cast<AgcState*>(instance);
}

void resetProcessor(void* instance) {
    auto* state = static_cast<AgcState*>(instance);
    state->envelope = 0.0f;
    state->gain = 1.0f;
}

void processAudio(void* instance, float* samples, std::uint32_t frameCount) {
    auto* state = static_cast<AgcState*>(instance);
    if (state == nullptr || samples == nullptr || frameCount == 0) {
        return;
    }

    for (std::uint32_t i = 0; i < frameCount; ++i) {
        const float magnitude = std::abs(samples[i]);
        const float coefficient = magnitude > state->envelope ? state->attack : state->release;
        state->envelope += coefficient * (magnitude - state->envelope);

        float desired = state->targetLevel / std::max(state->envelope, 1.0e-5f);
        desired = std::clamp(desired, 0.1f, state->maxGain);
        const float smoothing = desired > state->gain ? 0.0025f : 0.0006f;
        state->gain += smoothing * (desired - state->gain);
        samples[i] = std::clamp(samples[i] * state->gain, -1.0f, 1.0f);
    }
}

const sdrx_audio_processor_desc kProcessor = {
    static_cast<std::uint32_t>(sizeof(sdrx_audio_processor_desc)),
    "demo.agc",
    "Demo AGC",
    "1.0.0",
    0,
    &createProcessor,
    &destroyProcessor,
    &resetProcessor,
    &processAudio,
};

std::uint32_t processorCount() {
    return 1;
}

const sdrx_audio_processor_desc* processorAt(std::uint32_t index) {
    return index == 0 ? &kProcessor : nullptr;
}

const sdrx_plugin_vtable kVtable = {
    static_cast<std::uint32_t>(sizeof(sdrx_plugin_vtable)),
    &processorCount,
    &processorAt,
};

const sdrx_plugin_desc kPlugin = {
    static_cast<std::uint32_t>(sizeof(sdrx_plugin_desc)),
    SDRX_PLUGIN_ABI_VERSION,
    1,
    1,
    "demo.core",
    "Demo Plugin",
    "1.0.0",
    "SDRX",
    SDRX_CAP_AUDIO_PROCESSOR,
    &kVtable,
};

} // namespace

extern "C" SDRX_PLUGIN_API const sdrx_plugin_desc* sdrx_plugin_entry(std::uint32_t hostAbi,
                                                                     const sdrx_host_api* host) {
    if (hostAbi < 1 || host == nullptr || host->abi_version < 1
        || host->size < static_cast<std::uint32_t>(sizeof(sdrx_host_api))) {
        return nullptr;
    }
    return &kPlugin;
}
