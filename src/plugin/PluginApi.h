#pragma once

#include <stddef.h>
#include <stdint.h>

// Versioned C ABI between SDRX and loadable plugins.
// Every struct starts with a size field so new fields can be appended in a
// future ABI revision without breaking existing binaries.

#define SDRX_PLUGIN_ABI_VERSION 1u

#define SDRX_CAP_AUDIO_PROCESSOR (1u << 0)
#define SDRX_CAP_CHANNEL_DECODER (1u << 1)
#define SDRX_CAP_DEMODULATOR (1u << 2)
#define SDRX_CAP_IF_PROCESSOR (1u << 3)

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sdrx_host_api sdrx_host_api;
typedef struct sdrx_audio_processor_desc sdrx_audio_processor_desc;
typedef struct sdrx_plugin_vtable sdrx_plugin_vtable;
typedef struct sdrx_plugin_desc sdrx_plugin_desc;

struct sdrx_host_api {
    uint32_t size;
    uint32_t abi_version;
    void (*log)(int level, const char* tag, const char* message);
    void (*metric_set)(const char* name, double value);
    void (*metric_add)(const char* name, double value);
    double (*metric_get)(const char* name);
};

struct sdrx_audio_processor_desc {
    uint32_t size;
    const char* id;
    const char* display_name;
    const char* version;
    uint32_t flags;
    void* (*create)(const sdrx_host_api* host, const char* config);
    void (*destroy)(void* instance);
    void (*reset)(void* instance);
    void (*process)(void* instance, float* samples, uint32_t frame_count);
};

// Read-only complex IF after filtering and IF processing, before audio BFO.
// tuned_hz is the dial frequency. IF center is tuned_hz + bandwidth_hz/2
// for USB, tuned_hz - bandwidth_hz/2 for LSB, and tuned_hz otherwise.
// The pointer is valid during the call. Each VFO has a separate decoder instance.
typedef struct sdrx_channel_block {
    uint32_t size;
    uint32_t channel_id;
    const char* mode;
    double sample_rate, tuned_hz, bandwidth_hz;
    const float* interleaved_iq;
    uint32_t frame_count;
} sdrx_channel_block;

typedef struct sdrx_channel_decoder_desc {
    uint32_t size;
    const char* name;
    const char* mode; // NULL accepts every mode.
    void* (*create)(const sdrx_host_api* host);
    void (*destroy)(void* instance);
    // Return nonzero when replacing the UTF-8 display text. No disk or UI calls on the DSP worker.
    int (*process)(void* instance, const sdrx_channel_block* block, char* text, uint32_t text_size);
} sdrx_channel_decoder_desc;

// Optional ABI 1 extension. Both callbacks operate at channel sample rate.
// IF stages are called in filename order. Each demodulator writes one real
// audio sample per complex input frame. SDRX performs gating and resampling.
typedef struct sdrx_channel_dsp_desc {
    uint32_t size;
    const char* mode_id; // Demodulators: X- followed by 1-13 uppercase ASCII letters/digits.
    double bandwidth_hz;
    void* (*create)(const sdrx_host_api* host);
    void (*destroy)(void* instance);
    void (*process_if)(void* instance, const sdrx_channel_block* format, float* writable_iq);
    void (*demodulate)(void* instance, const sdrx_channel_block* block, float* mono);
} sdrx_channel_dsp_desc;

struct sdrx_plugin_vtable {
    uint32_t size;
    uint32_t (*audio_processor_count)(void);
    const sdrx_audio_processor_desc* (*audio_processor_at)(uint32_t index);
    // Optional tail, guarded by vtable size and SDRX_CAP_CHANNEL_DECODER.
    const sdrx_channel_decoder_desc* (*channel_decoder)(void);
    const sdrx_channel_dsp_desc* (*channel_dsp)(void);
};

struct sdrx_plugin_desc {
    uint32_t size;
    uint32_t abi_version;
    uint32_t min_host_abi;
    uint32_t max_host_abi;
    const char* id;
    const char* name;
    const char* version;
    const char* author;
    uint32_t capabilities;
    const sdrx_plugin_vtable* vtable;
};

typedef const sdrx_plugin_desc* (*sdrx_plugin_entry_fn)(uint32_t host_abi, const sdrx_host_api* host);

#if defined(_WIN32)
#if defined(SDRX_PLUGIN_BUILD)
#define SDRX_PLUGIN_API __declspec(dllexport)
#else
#define SDRX_PLUGIN_API
#endif
#else
#define SDRX_PLUGIN_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
}
#endif
