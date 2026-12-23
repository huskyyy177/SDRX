// SPDX-License-Identifier: GPL-3.0-or-later
#include "dsd_decoder.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#ifdef _WIN32
#define VOICE_EXPORT extern "C" __declspec(dllexport)
#else
#define VOICE_EXPORT extern "C" __attribute__((visibility("default")))
#endif
VOICE_EXPORT unsigned sdrx_codec_abi() { return 1; }
using Decoder = DSDcc::DSDDecoder;
VOICE_EXPORT void* sdrx_voice_open(int mode) {
    constexpr Decoder::DSDDecodeMode modes[]{Decoder::DSDDecodeDMR,Decoder::DSDDecodeDStar,Decoder::DSDDecodeDPMR,Decoder::DSDDecodeYSF,Decoder::DSDDecodeNXDN48,Decoder::DSDDecodeNXDN96};
    if(mode<0 || mode>5)return nullptr;
    try {auto* d=new Decoder;d->setQuiet();d->setLogVerbosity(0);d->setDecodeMode(Decoder::DSDDecodeNone,true);d->setDecodeMode(modes[mode],true);d->enableMbelib(true);d->enableAudioOut(true);d->setStereo(false);d->setUpsampling(1);d->setAudioGain(0);return d;}catch(...){return nullptr;}
}
VOICE_EXPORT void sdrx_voice_close(void* obj){delete static_cast<Decoder*>(obj);}
VOICE_EXPORT int sdrx_voice_decode(void* obj,const short* in,int count,short* slots,int capacity,char* status,int length) {
    auto& d=*static_cast<Decoder*>(obj);
    for(int i=0;i<count;++i)d.run(in[i]);
    int a=0,b=0;auto* left=d.getAudio1(a);auto* right=d.getAudio2(b);
    int n=std::min(capacity,std::max(a,b));
    for(int i=0;i<n;++i){slots[2*i]=i<a?left[i]:0;slots[2*i+1]=i<b?right[i]:0;}
    if(a)d.resetAudio1();if(b)d.resetAudio2();
    if(length>0)std::snprintf(status,length,"%s",d.getFrameTypeText());
    return n;
}
