// This fixture is only loaded inside the test helper, never by the host.
#include "PluginApi.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <stdexcept>
#include <limits>

namespace {
int state=0;
void* create(const sdrx_host_api*,const char*) {return &state;}
void* decoder(const sdrx_host_api*) {return &state;}
void destroy(void*) {}
void process(void*,float* data,uint32_t count) {
    if (!count) return;
    const auto command=int(std::round(data[0]));
    if (command==-1) std::_Exit(42);
    if (command==-2) throw std::runtime_error("test exception");
    if (command==-3) {data[0]=std::numeric_limits<float>::infinity();return;}
    if (command==-4) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        data[count-1]=std::numeric_limits<float>::quiet_NaN();
        return;
    }
    if (command>1) std::this_thread::sleep_for(std::chrono::milliseconds(command));
    for (uint32_t i=0;i<count;++i) data[i]*=.25f;
}
int report(void*,const sdrx_channel_block* block,char* out,uint32_t bytes) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    std::snprintf(out,bytes,"VFO%u %.0f",block->channel_id,block->tuned_hz);
    return 1;
}
uint32_t count(){return 1;}
const sdrx_audio_processor_desc* audio(uint32_t i) {
    static const sdrx_audio_processor_desc spec{sizeof(spec),"test.delay","Latency fixture","1",0,create,destroy,nullptr,process};
    return i ? nullptr : &spec;
}
const sdrx_channel_decoder_desc* channel(){
    static const sdrx_channel_decoder_desc spec{sizeof(spec),"Slow observer",nullptr,decoder,destroy,report};
    return &spec;
}
}
extern "C" SDRX_PLUGIN_API const sdrx_plugin_desc* sdrx_plugin_entry(uint32_t abi,const sdrx_host_api*) {
    static const sdrx_plugin_vtable table{sizeof(table),count,audio,channel,nullptr};
    static const sdrx_plugin_desc plugin{sizeof(plugin),1,1,1,"test.delay","Latency fixture","1","",
        SDRX_CAP_AUDIO_PROCESSOR|SDRX_CAP_CHANNEL_DECODER,&table};
    return abi==SDRX_PLUGIN_ABI_VERSION ? &plugin : nullptr;
}
