#include "PluginApi.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
namespace {
struct Rx {std::complex<float> previous{}; std::array<double,8> a{},b{},coeff{}; double rate=0,energy=0;unsigned n=0;char last=0,stable=0;};
void* create(const sdrx_host_api*){return new Rx;}
void destroy(void* p){delete static_cast<Rx*>(p);}
int process(void* p,const sdrx_channel_block* block,char* text,uint32_t cap){
    static constexpr int freq[]{697,770,852,941,1209,1336,1477,1633};
    auto& r=*static_cast<Rx*>(p); if(r.rate!=block->sample_rate){r={};r.rate=block->sample_rate;for(int k=0;k<8;++k)r.coeff[k]=2*std::cos(6.283185307179586*freq[k]/r.rate);}
    bool changed=false; const auto window=unsigned(std::max(1.,r.rate*.04));
    for(unsigned n=0;n<block->frame_count;++n){
        std::complex<float> z{block->interleaved_iq[n*2],block->interleaved_iq[n*2+1]};auto x=std::arg(z*std::conj(r.previous));r.previous=z;
        r.energy+=x*x;for(int k=0;k<8;++k){auto v=x+r.coeff[k]*r.a[k]-r.b[k];r.b[k]=r.a[k];r.a[k]=v;}
        if(++r.n<window)continue;std::array<double,8> power{};
        for(int k=0;k<8;++k)power[k]=r.a[k]*r.a[k]+r.b[k]*r.b[k]-r.coeff[k]*r.a[k]*r.b[k];
        auto row=std::max_element(power.begin(),power.begin()+4)-power.begin(), col=std::max_element(power.begin()+4,power.end())-power.begin();
        char digit=0; if(std::min(power[row],power[col])>.09*r.energy*r.n && power[row]+power[col]>.35*r.energy*r.n) digit="123A456B789C*0#D"[row*4+col-4];
        if(digit==r.last && digit!=r.stable){r.stable=digit;if(digit && cap){std::snprintf(text,cap,"DTMF: %c",digit);changed=true;}}
        r.last=digit;r.n=0;r.energy=0;r.a={};r.b={};
    }return changed;
}
const sdrx_channel_decoder_desc dec{sizeof(dec),"DTMF monitor","NFM",create,destroy,process};
const sdrx_channel_decoder_desc* get(){return &dec;}
const sdrx_plugin_vtable api{sizeof(api),nullptr,nullptr,get};
const sdrx_plugin_desc plugin{sizeof(plugin),1,1,1,"sdrx.dtmf","DTMF monitor","1.0","SDRX",SDRX_CAP_CHANNEL_DECODER,&api};
}
extern "C" SDRX_PLUGIN_API const sdrx_plugin_desc* sdrx_plugin_entry(uint32_t abi,const sdrx_host_api*){return abi==1?&plugin:nullptr;}
