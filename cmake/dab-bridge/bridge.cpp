// SDRX adapter to the dab-cmdline library. No C++ objects cross the compiler boundary.
#include "dab-api.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

namespace {
std::mutex lifecycle; // FFTW plan creation/destruction must be serialized.
struct Input final : deviceHandler {
    std::vector<std::complex<float>> ring = std::vector<std::complex<float>>(1u<<20);
    std::atomic<size_t> written{},read{};
    int32_t Samples() override { return int32_t(written.load()-read.load()); }
    int32_t getSamples(std::complex<float>* output,int32_t want) override {
        const auto at=read.load(std::memory_order_relaxed);
        const auto count=std::min<size_t>(want,written.load(std::memory_order_acquire)-at);
        const auto index=at%ring.size(), first=std::min(count,ring.size()-index);
        std::copy_n(ring.data()+index,first,output);std::copy_n(ring.data(),count-first,output+first);
        read.store(at+count,std::memory_order_release);return int32_t(count);
    }
    bool push(const float* iq,size_t count) {
        const auto at=written.load(std::memory_order_relaxed);
        if (count>ring.size()-(at-read.load(std::memory_order_acquire))) return false;
        const auto index=at%ring.size(), first=std::min(count,ring.size()-index);
        std::memcpy(ring.data()+index,iq,first*2*sizeof(float));std::memcpy(ring.data(),iq+first*2,(count-first)*2*sizeof(float));
        written.store(at+count,std::memory_order_release);return true;
    }
};
struct Radio {
    Input input;
    API_struct callbacks{};
    void* handle{};
    std::mutex mutex;
    std::vector<std::string> names;
    std::string ensemble, requested, selected;
    std::deque<int16_t> audio;
    int audioRate=48000;
    bool synced=false;
    unsigned int untilSelection=0;
    explicit Radio(const char* program) : requested(program) {
        // The receiver invokes programdata even when the client needs no metadata.
        callbacks.programdata_Handler=[](audiodata*,void*){};
        callbacks.program_quality_Handler=[](int16_t,int16_t,int16_t,void*){};
        callbacks.fib_quality_Handler=[](int16_t,void*){};
        callbacks.dataOut_Handler=[](const char*,void*){};
        callbacks.bytesOut_Handler=[](uint8_t*,int16_t,uint8_t,void*){};
        callbacks.motdata_Handler=[](uint8_t*,int,const char*,int,void*){};
        callbacks.timeHandler=[](int,int,void*){};
        callbacks.dabMode=1; callbacks.thresholdValue=3;
        callbacks.syncsignal_Handler=[](bool yes,void* v){auto& r=*static_cast<Radio*>(v);std::lock_guard lock(r.mutex);r.synced=yes;};
        callbacks.systemdata_Handler=[](bool yes,int16_t,int32_t,void* v){auto& r=*static_cast<Radio*>(v);std::lock_guard lock(r.mutex);r.synced=yes;};
        callbacks.name_of_ensemble=[](const std::string& name,int32_t,void* v){auto& r=*static_cast<Radio*>(v);std::lock_guard lock(r.mutex);r.ensemble=name;};
        callbacks.serviceName=[](const std::string& name,int32_t,uint16_t,void* v){auto& r=*static_cast<Radio*>(v); std::lock_guard lock(r.mutex); if(r.names.size()<128 && std::find(r.names.begin(),r.names.end(),name)==r.names.end()) r.names.push_back(name);};
        callbacks.audioOut_Handler=[](int16_t* pcm,int length,int rate,bool,void* v){
            if (length<=0 || length>16384 || (rate!=16000 && rate!=24000 && rate!=32000 && rate!=48000)) return;
            auto& r=*static_cast<Radio*>(v); std::lock_guard lock(r.mutex);
            if (r.audioRate!=rate || r.audio.size()+length>192000) r.audio.clear();
            r.audioRate=rate;r.audio.insert(r.audio.end(),pcm,pcm+(length&~1));
        };
        handle=dabInit(&input,&callbacks,nullptr,nullptr,this);
        if (!handle) throw std::runtime_error("DAB initialization failed");
        dabStartProcessing(handle);
    }
    ~Radio(){ if(handle) {dabStop(handle);dabExit(handle);} }
    void select(size_t count) {
        if (!selected.empty()) return;
        untilSelection+=unsigned(count);
        if (untilSelection<512000) return;
        untilSelection=0; std::vector<std::string> copy;
        {std::lock_guard lock(mutex); copy=names;}
        for(auto& name:copy){
            auto last=name.find_last_not_of(' ');const std::string trimmed=name.substr(0,last==name.npos?0:last+1);
            if (!requested.empty() && requested!=trimmed) continue;
            audiodata service{}; dataforAudioService(handle,name,service,0);
            if (!service.defined) continue;
            set_audioChannel(handle,service); selected=name;break;
        }
    }
};
}
#define API extern "C" __declspec(dllexport)
API unsigned sdrx_codec_abi() { return 1; }
API void* sdrx_dab_open(const char* program){try {std::lock_guard lock(lifecycle);return new Radio(program?program:"");}catch(...){return nullptr;}}
API void sdrx_dab_close(void* ptr){std::lock_guard lock(lifecycle);delete static_cast<Radio*>(ptr);}
API int sdrx_dab_push(void* ptr,const float* iq,int count){auto& r=*static_cast<Radio*>(ptr); if(count<1 || !r.input.push(iq,count)) return 0;r.select(count);return count;}
API int sdrx_dab_read(void* ptr,int16_t* out,int size,int* rate,char* status,int capacity){
    auto& r=*static_cast<Radio*>(ptr); std::lock_guard lock(r.mutex); *rate=r.audioRate;
    std::string label=r.synced?"DAB · SYNC":"DAB · SEARCH";
    if(!r.ensemble.empty())label+=" · "+r.ensemble;
    for(auto& name:r.names) {if(label.size()>350)break;label+=(name==r.selected?"  ▶ ":"  / ")+name;}
    if(capacity>0) {const auto n=std::min<size_t>(capacity-1,label.size());std::memcpy(status,label.data(),n);status[n]=0;}
    const int count=std::min(size,int(r.audio.size()))&~1;
    for (int i=0;i<count;++i) {out[i]=r.audio.front();r.audio.pop_front();}return count;
}
