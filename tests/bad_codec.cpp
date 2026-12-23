// Synthetic ABI and return-value faults. This DLL never enters the runtime package.
#include <cstring>
#define EXPORT extern "C" __declspec(dllexport)
EXPORT unsigned sdrx_codec_abi() {
#ifdef WRONG_ABI
    return 91;
#else
    return 1;
#endif
}
EXPORT void* sdrx_voice_open(int mode) {
    static int modes[]{0,1,2};
    return mode>=0 && mode<=2 ? &modes[mode] : nullptr;
}
EXPORT void sdrx_voice_close(void*) {}
EXPORT int sdrx_voice_decode(void* state,const short*,int,short*,int capacity,char* status,int n) {
    // An unterminated label must not read into the rest of the stack.
    std::memset(status,'X',n);
    switch (*static_cast<const int*>(state)) {
        case 0:return -1;
        case 1:return capacity+1;
        default:return 0;
    }
}
