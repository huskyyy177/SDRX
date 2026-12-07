#include "PluginApi.h"
#include <cmath>
namespace {
void* create(const sdrx_host_api*) { return new float(0); }
void destroy(void* state) { delete static_cast<float*>(state); }
void demodulate(void* state,const sdrx_channel_block* block,float* mono) {
    float& mean=*static_cast<float*>(state);
    const float alpha=float(-std::expm1(-40./block->sample_rate));
    for (uint32_t i=0;i<block->frame_count;++i) {
        const float value=std::hypot(block->interleaved_iq[2*i],block->interleaved_iq[2*i+1]);
        mean+=alpha*(value-mean); mono[i]=value-mean;
    }
}
const sdrx_channel_dsp_desc* stage() {
    static const sdrx_channel_dsp_desc dsp{sizeof(dsp),"X-ENVELOPE",10000,create,destroy,nullptr,demodulate}; return &dsp;
}
}
extern "C" SDRX_PLUGIN_API const sdrx_plugin_desc* sdrx_plugin_entry(uint32_t abi,const sdrx_host_api*) {
    static const sdrx_plugin_vtable table{sizeof(table),nullptr,nullptr,nullptr,stage};
    static const sdrx_plugin_desc plugin{sizeof(plugin),1,1,1,"sdrx.envelope","Envelope demodulator","1","SDRX",SDRX_CAP_DEMODULATOR,&table};
    return abi==1 ? &plugin : nullptr;
}
