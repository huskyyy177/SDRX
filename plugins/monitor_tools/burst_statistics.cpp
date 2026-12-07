#include "PluginApi.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
namespace {
struct Stats {unsigned bins=0,count=0,on=0,hot=0;uint32_t frames=0;double e=0,floor=0,longest=0;};
void* create(const sdrx_host_api*){return new Stats;}
void destroy(void* p){delete static_cast<Stats*>(p);}
int process(void* p,const sdrx_channel_block* b,char* text,uint32_t cap){
    auto& s=*static_cast<Stats*>(p); bool report=false;
    const unsigned block=unsigned(std::max(1.,std::round(b->sample_rate*.01)));
    for(unsigned n=0;n<b->frame_count;++n) {
        const auto i=b->interleaved_iq[2*n],q=b->interleaved_iq[2*n+1];s.e+=i*i+q*q;
        if(++s.frames<block) continue;
        const double power=s.e/s.frames; s.e=0;s.frames=0;++s.bins;
        if(s.bins==1) s.floor=power;
        if(s.bins<=100 || power<10*std::max(1e-14,s.floor)) {
            s.floor+=(s.bins<=100?.08:.01)*(power-s.floor);
            if(s.on>=3){++s.count;s.longest=std::max(s.longest,s.on*block/b->sample_rate);} s.on=0;
        } else {++s.on;++s.hot;}
        report|=(s.bins%100)==0;
    }
    if(report && cap) std::snprintf(text,cap,"Bursts >=30 ms: %u | duty %.1f%% | longest %.2f s",s.count,100.*s.hot/s.bins,s.longest);
    return report;
}
const sdrx_channel_decoder_desc dec{sizeof(dec),"Burst statistics",nullptr,create,destroy,process};
const sdrx_channel_decoder_desc* get(){return &dec;}
const sdrx_plugin_vtable api{sizeof(api),nullptr,nullptr,get};
const sdrx_plugin_desc plugin{sizeof(plugin),1,1,1,"sdrx.burst-statistics","Burst statistics","1.0","SDRX",SDRX_CAP_CHANNEL_DECODER,&api};
}
extern "C" SDRX_PLUGIN_API const sdrx_plugin_desc* sdrx_plugin_entry(uint32_t abi,const sdrx_host_api*){return abi==1?&plugin:nullptr;}
