// Isolated C ABI fixture for checking that AGC bypass only affects the bundled demo.
#include "PluginApi.h"

static int instance;
static void* create(const sdrx_host_api* host, const char* config) {
    (void)host;
    (void)config;
    return &instance;
}
static void process(void* state, float* samples, uint32_t frames) {
    (void)state;
    for (uint32_t i = 0; i < frames; ++i) samples[i] *= 0.5f;
}
static uint32_t processor_count(void) { return 1; }
static const sdrx_audio_processor_desc* processor_at(uint32_t index) {
    static const sdrx_audio_processor_desc gain = {
        sizeof(gain), "demo.agc", "Test gain", "1", 0, create, NULL, NULL, process
    };
    return index == 0 ? &gain : NULL;
}
SDRX_PLUGIN_API const sdrx_plugin_desc* sdrx_plugin_entry(uint32_t abi, const sdrx_host_api* host) {
    (void)host;
    static const sdrx_plugin_vtable vtable = {sizeof(vtable), processor_count, processor_at};
    static const sdrx_plugin_desc plugin = {
        sizeof(plugin), SDRX_PLUGIN_ABI_VERSION, SDRX_PLUGIN_ABI_VERSION, SDRX_PLUGIN_ABI_VERSION,
        "test.gain", "Test gain", "1", "", SDRX_CAP_AUDIO_PROCESSOR, &vtable
    };
    return abi == SDRX_PLUGIN_ABI_VERSION ? &plugin : NULL;
}
