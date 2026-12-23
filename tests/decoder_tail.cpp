// Emits output only after the producer closes stdin. No radio access.
#include <cstdio>
#include <cstring>
#include <array>
#include <chrono>
#include <thread>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
int main(int argc,char** argv) {
#ifdef _WIN32
    _setmode(_fileno(stdin),_O_BINARY);
    _setmode(_fileno(stdout),_O_BINARY);
#endif
    const bool ts=argc>1 && !std::strcmp(argv[1],"--f32");
    const bool stuck=argc>1 && !std::strcmp(argv[1],"-f1");
    if (stuck) {std::this_thread::sleep_for(std::chrono::seconds(8));return 0;}
    std::array<unsigned char,4096> input{};
    unsigned long long count=0;
    while (auto got=std::fread(input.data(),1,input.size(),stdin)) count+=got;
    if (!ts) std::printf("POCSAG EOF %llu",count);
    else {
        std::array<unsigned char,188> out{};
        out[0]=0x47;out[1]=static_cast<unsigned char>(count/sizeof(float)/2);
        for (int i=0;i<3;++i) {
            out[2]=static_cast<unsigned char>(i);
            std::fwrite(out.data(),1,187,stdout);std::fflush(stdout);
            std::fputc(0,stdout);
        }
        if (count==8) std::fputc(0x47,stdout);
    }
    return 0;
}
