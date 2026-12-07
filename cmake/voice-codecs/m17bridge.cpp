// SPDX-License-Identifier: GPL-3.0-or-later
#include <m17.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#ifdef _WIN32
#define EXPORT extern "C" __declspec(dllexport)
#else
#define EXPORT extern "C" __attribute__((visibility("default")))
#endif
struct Link { lsf_t setup{}; viterbi_ctx_t decoder{}; std::array<uint8_t,30> late{}; unsigned parts=0; bool voice=false; };
EXPORT void* sdrx_m17_open(const char* source,const char* destination) {
    auto* link=new Link;
    if(set_LSF(&link->setup,source,destination,M17_TYPE_STREAM|M17_TYPE_VOICE,nullptr)){delete link;return nullptr;}
    return link;
}
EXPORT void sdrx_m17_close(void* link){delete static_cast<Link*>(link);}
EXPORT void sdrx_m17_symbols(void* obj,const uint8_t* bytes,int index,float* symbols){
    auto& link=*static_cast<Link*>(obj);
    if(index==-2){uint32_t n=0;gen_preamble(symbols,&n,PREAM_LSF);}
    else gen_frame(symbols,bytes,index<0?FRAME_LSF:FRAME_STR,&link.setup,index<0?0:index%6,uint16_t(index)&0x7fff);
}
static bool accept(Link& link,const lsf_t& setup,char* label){
    auto crc=LSF_CRC(&setup);if((setup.crc[0]<<8|setup.crc[1])!=crc)return false;
    unsigned type=setup.type[0]<<8|setup.type[1];link.voice=(type&31)==(M17_TYPE_STREAM|M17_TYPE_VOICE);
    char from[16]{},to[16]{};decode_callsign_bytes(from,setup.src);decode_callsign_bytes(to,setup.dst);std::snprintf(label,64,"M17 %s > %s",from,to);
    return true;
}
EXPORT int sdrx_m17_frame(void* obj,int setupFrame,const float* symbols,uint8_t* bytes,char* label){
    auto& link=*static_cast<Link*>(obj);
    if(setupFrame){lsf_t setup{};decode_LSF_ctx(&link.decoder,&setup,symbols);link.voice=false;link.parts=0;return accept(link,setup,label)?1:0;}
    uint16_t number=0;uint8_t part=0xff,lich[5]{};
    decode_str_frame_ctx(&link.decoder,bytes,lich,&number,&part,symbols);
    if(part<6){std::copy_n(lich,5,link.late.begin()+part*5);link.parts|=1u<<part;if(link.parts==63){lsf_t setup{};static_assert(sizeof(setup)==30);std::memcpy(&setup,link.late.data(),30);accept(link,setup,label);link.parts=0;}}
    const bool audio=link.voice;if(number&0x8000)link.voice=false;return audio?2:0;
}
