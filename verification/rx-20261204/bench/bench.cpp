#include "dsp/StreamKernels.h"
#include "dsp/Fft.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <vector>
using namespace sdrx;
using clock_type=std::chrono::steady_clock;
int main(int argc,char** argv) {
    if(argc!=2 || !detail::cpuHasAvx2()) return 2;
    std::ifstream file(argv[1],std::ios::binary);
    constexpr size_t length=1<<18, block=8192, bins=257;
    std::vector<unsigned char> bytes(length*2);
    if(!file.read(reinterpret_cast<char*>(bytes.data()),bytes.size()))return 3;
    std::vector<cf32> iq(length), mixed(length);
    for(size_t i=0;i<length;++i) iq[i]={(bytes[2*i]-127.5f)/128,(bytes[2*i+1]-127.5f)/128};
    std::vector<float> audio(length), power(length);
    for(size_t i=0;i<length;++i) power[i]=std::norm(iq[i]);
    auto run=[&](const detail::StreamKernels& k,int work){
        detail::Oscillator phase{1,0},step=std::polar(1.0,-0.7056);
        detail::AudioState state{}; cf32 last{};
        if(work==2) audio=power;
        auto start=clock_type::now();
        for(int repeat=0;repeat<12; ++repeat) {
            if(work==3) {
                for(size_t i=0;i+bins<=length;i+=bins) k.estimateNoise(power.data()+i,audio.data()+i,bins,1.442695f);
            } else for(size_t i=0;i<length;i+=block) {
                if(work==0) k.mix(iq.data()+i,mixed.data()+i,block,phase,step);
                if(work==1) k.fm(iq.data()+i,audio.data()+i,block,last,1.2f);
                if(work==2) k.filter(audio.data()+i,block,state,.33,true,true,.998);
            }
        }
        return std::chrono::duration<double>(clock_type::now()-start).count();
    };
    const char* names[]={"NCO mix","FM discriminator","de-emphasis + DC","noise median 257 bins"};
    std::puts("kernel,scalar_ns_per_item,avx2_ns_per_item,speedup");
    for(int w=0;w<4;++w){
        const auto& scalar=detail::scalarStreams();const auto& avx=detail::avx2Streams();
        run(scalar,w);run(avx,w);
        std::array<double,9>a,b;
        for(unsigned j=0;j<a.size();++j){if(j%2){b[j]=run(avx,w);a[j]=run(scalar,w);}else{a[j]=run(scalar,w);b[j]=run(avx,w);}}
        std::sort(a.begin(),a.end());std::sort(b.begin(),b.end());
        const double count=12.0*(w==3?length/bins*bins:length);
        std::printf("%s,%.3f,%.3f,%.2f\n",names[w],a[4]*1e9/count,b[4]*1e9/count,a[4]/b[4]);
    }
}
