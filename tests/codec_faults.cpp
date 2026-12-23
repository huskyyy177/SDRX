#include "core/ReceiverEngine.h"
#include "radio/CodecLibrary.h"
#include "radio/NativeChannel.h"
#include <QCoreApplication>
#include <chrono>
#include <cstdio>
#include <thread>

using namespace sdrx;
using namespace sdrx::radio;
using namespace std::chrono_literals;

int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    CodecLibrary wrong("sdrx_wrong_abi");
    void* (*create)(int)=nullptr;
    if (wrong.symbol(create,"sdrx_voice_open") || create || !DigitalVoice::available()) return 1;
    std::array<cf32,480> iq{};
    std::string status;
    std::vector<float> pcm;
    for (int mode:{0,1,2}) {
        DigitalVoice decoder(mode,48000.);
        try {
            decoder.feed(iq,pcm,status);
            if (mode!=2 || !pcm.empty() || status.size()!=79) return 2;
        } catch (const std::runtime_error&) {
            if (mode==2) return 3;
        }
    }
    ReceiverEngine rx(std::make_unique<DemoSource>(),{},{},nullptr);
    auto broken=std::make_shared<NativeChannel>(RxKind::Dmr);
    auto live=std::make_shared<NativeChannel>(RxKind::Afc);
    if (!rx.setSecondaryDemodParams({})) return 4;
    rx.setSecondaryEnabled(true);
    if (!rx.setNativeChannel(0,broken) || !rx.setNativeChannel(1,live) || !rx.start(false)) return 5;
    const auto until=std::chrono::steady_clock::now()+2s;
    while (std::chrono::steady_clock::now()<until && live->reading().samples<5000) std::this_thread::sleep_for(5ms);
    const auto a=broken->reading(),b=live->reading();
    const auto running=rx.running();
    rx.stop();
    if (!running || a.status.find("已停用")==std::string::npos || b.samples<5000 || !rx.lastError().empty()) {
        std::fprintf(stderr,"A %s, B %llu, engine %s\n",a.status.c_str(),static_cast<unsigned long long>(b.samples),rx.lastError().c_str());
        return 6;
    }
    return 0;
}
