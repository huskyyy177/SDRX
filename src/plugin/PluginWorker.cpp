#include "plugin/PluginWorker.h"
#include "plugin/PluginManager.h"
#include <QCoreApplication>
#include <QDir>
#include <QUuid>
#include <algorithm>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#endif
namespace sdrx {
#ifdef _WIN32
namespace {
enum Op : unsigned { Hello, Audio, Channel, ResetAll, ResetAudio, ResetChannel, Quit, Dsp };
constexpr unsigned capacity = 8192;
struct Packet {
    uint32_t op, frames, channel, caps, count;
    int32_t result;
    double rate, hz, width;
    char mode[16], text[4096];
    unsigned modeCount, wantMono;
    struct {char id[16]; double bandwidth;} modes[32];
    float samples[capacity * 2],mono[capacity];
};
struct Handles {
    HANDLE memory = nullptr, request = nullptr, reply = nullptr, process = nullptr;
    Packet* packet = nullptr;
    ~Handles() {
        if (packet) UnmapViewOfFile(packet);
        for (auto h : {memory, request, reply, process}) if (h) CloseHandle(h);
    }
    bool open(const std::wstring& name, bool creator) {
        memory = creator ? CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Packet),name.c_str()) :
                           OpenFileMappingW(FILE_MAP_WRITE,FALSE,name.c_str());
        if (!memory || (creator && GetLastError()==ERROR_ALREADY_EXISTS)) return false;
        packet = static_cast<Packet*>(MapViewOfFile(memory,FILE_MAP_WRITE,0,0,sizeof(Packet)));
        auto event = [&](const wchar_t* suffix) {
            auto key = name + suffix;
            return creator ? CreateEventW(nullptr,FALSE,FALSE,key.c_str()) : OpenEventW(EVENT_MODIFY_STATE|SYNCHRONIZE,FALSE,key.c_str());
        };
        request = event(L"-request"); reply = event(L"-reply");
        return packet && request && reply;
    }
};
}
struct PluginWorker::State : Handles { bool failed = false; };
PluginWorker::PluginWorker() : s_(std::make_unique<State>()) {}
PluginWorker::~PluginWorker() {
    if (!s_->process) return;
    if (alive()) exchange(Quit, 200);
    if (WaitForSingleObject(s_->process,200)==WAIT_TIMEOUT) TerminateProcess(s_->process,2);
}
bool PluginWorker::start(const QString& directory) {
    const auto id = QStringLiteral("Local\\SDRX-plugin-") + QUuid::createUuid().toString(QUuid::Id128);
    if (!s_->open(id.toStdWString(),true)) return false;
    const auto exe = QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString();
    auto command = L"\"" + exe + L"\" --plugin-worker \"" + QDir::toNativeSeparators(directory).toStdWString()
        + L"\" \"" + id.toStdWString() + L"\" " + std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW startup{}; startup.cb = sizeof(startup); PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&process)) return false;
    CloseHandle(process.hThread); s_->process = process.hProcess;
    if (!exchange(Hello,4000)) return false;
    s_->packet->text[sizeof(s_->packet->text)-1]=0;
    for (unsigned i=0;i<std::min(s_->packet->modeCount,32u);++i) {
        auto& m=s_->packet->modes[i]; m.id[15]=0; modes.emplace_back(m.id,m.bandwidth);
    }
    summary = s_->packet->text; capabilities = s_->packet->caps; pluginCount = s_->packet->count;
    return true;
}
bool PluginWorker::alive() const { return s_->process && !s_->failed && WaitForSingleObject(s_->process,0)==WAIT_TIMEOUT; }
bool PluginWorker::exchange(unsigned op, unsigned timeoutMs) {
    if (!alive()) return false;
    s_->packet->op = op;
    HANDLE wait[] = {s_->reply,s_->process};
    if (SetEvent(s_->request) && WaitForMultipleObjects(2,wait,FALSE,timeoutMs)==WAIT_OBJECT_0) return true;
    s_->failed = true;
    if (WaitForSingleObject(s_->process,0)==WAIT_TIMEOUT) TerminateProcess(s_->process,2);
    return false;
}
bool PluginWorker::dsp(const sdrx_channel_block& src,float* iq,float* mono) {
    if (!alive()) return false;
    auto& b=*s_->packet; b.rate=src.sample_rate; b.hz=src.tuned_hz; b.width=src.bandwidth_hz; b.channel=src.channel_id;
    b.wantMono=mono!=nullptr; strncpy_s(b.mode,src.mode ? src.mode : "",_TRUNCATE);
    bool ok=true;
    for (unsigned off=0;off<src.frame_count;) {
        const auto n=std::min(src.frame_count-off,capacity); b.frames=n;
        std::memcpy(b.samples,iq+off*2,n*2*sizeof(float));
        if (!exchange(Dsp,100)) return false;
        std::memcpy(iq+off*2,b.samples,n*2*sizeof(float));
        if (mono && b.result) std::memcpy(mono+off,b.mono,n*sizeof(float)); else ok=false;
        off+=n;
    }
    return ok;
}
bool PluginWorker::audio(float* data, std::size_t count, bool skipDemo) {
    if (!(capabilities & SDRX_CAP_AUDIO_PROCESSOR) || !alive() || !data) return false;
    bool processed = false;
    while (count) {
        auto n = std::min<std::size_t>(count,capacity); auto& b = *s_->packet;
        b.frames = static_cast<unsigned>(n); b.channel = skipDemo; std::memcpy(b.samples,data,n*sizeof(float));
        if (!exchange(Audio,100)) break;
        if (b.result) { std::memcpy(data,b.samples,n*sizeof(float)); processed = true; }
        data += n; count -= n;
    }
    return processed;
}
std::string PluginWorker::channel(const sdrx_channel_block& src) {
    if (!(capabilities & SDRX_CAP_CHANNEL_DECODER) || !alive()) return {};
    auto& b = *s_->packet;
    b.rate=src.sample_rate; b.hz=src.tuned_hz; b.width=src.bandwidth_hz; b.channel=src.channel_id;
    strncpy_s(b.mode,src.mode ? src.mode : "",_TRUNCATE);
    for (unsigned off=0; off<src.frame_count;) {
        const auto n=std::min(src.frame_count-off,capacity); b.frames=n;
        std::memcpy(b.samples,src.interleaved_iq+2*off,n*2*sizeof(float));
        if (!exchange(Channel,100)) return {};
        off += n;
    }
    b.text[sizeof(b.text)-1]=0; return b.text;
}
void PluginWorker::reset(int channel) {
    if (!alive()) return;
    s_->packet->channel = channel;
    exchange(channel==-2 ? ResetAll : channel==-1 ? ResetAudio : ResetChannel,100);
}
int PluginWorker::serve(const QString& directory, const QString& mapping, const QString& parent) {
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
    Handles ipc;
    ipc.process = OpenProcess(SYNCHRONIZE,FALSE,parent.toULong());
    if (!ipc.process || !ipc.open(mapping.toStdWString(),false)) return 2;
    PluginManager plugins;
    auto& b=*ipc.packet; HANDLE wait[]={ipc.request,ipc.process};
    while (WaitForMultipleObjects(2,wait,FALSE,INFINITE)==WAIT_OBJECT_0) {
        switch (b.op) {
        case Hello:
            b.count=static_cast<unsigned>(plugins.scan(directory.toStdWString())); b.caps=0;
            for (const auto& info:plugins.plugins()) b.caps|=info.capabilities;
            b.modeCount=0;
            for (const auto& m:plugins.modes()) { if (b.modeCount>=32) break; auto& row=b.modes[b.modeCount++]; strncpy_s(row.id,m.id.c_str(),_TRUNCATE); row.bandwidth=m.bandwidth; }
            strncpy_s(b.text,plugins.summary().c_str(),_TRUNCATE); break;
        case Audio: if (b.frames>capacity) return 2; b.result=plugins.processAudio(b.samples,b.frames,b.channel!=0); break;
        case Dsp:
            if (b.frames>capacity || b.channel>=kMaxVfos) return 2;
            b.mode[15]=0;
            b.result=plugins.processDsp({sizeof(sdrx_channel_block),b.channel,b.mode,b.rate,b.hz,b.width,b.samples,b.frames},b.samples,b.wantMono ? b.mono : nullptr);
            break;
        case Channel:
            if (b.frames>capacity || b.channel>=kMaxVfos) return 2;
            b.mode[sizeof(b.mode)-1]=0;
            plugins.processChannel({sizeof(sdrx_channel_block),b.channel,b.mode,b.rate,b.hz,b.width,b.samples,b.frames});
            strncpy_s(b.text,plugins.decoderText(b.channel).c_str(),_TRUNCATE); break;
        case ResetAll: plugins.reset(); break;
        case ResetAudio: plugins.resetAudio(); break;
        case ResetChannel: plugins.resetChannel(static_cast<int>(b.channel)); break;
        case Quit: SetEvent(ipc.reply); return 0;
        default: return 2;
        }
        if (!SetEvent(ipc.reply)) return 2;
    }
    return 0;
}
#else
struct PluginWorker::State {};
PluginWorker::PluginWorker() = default;
PluginWorker::~PluginWorker() = default;
bool PluginWorker::start(const QString&) { return false; }
bool PluginWorker::alive() const { return false; }
bool PluginWorker::dsp(const sdrx_channel_block&,float*,float*) { return false; }
bool PluginWorker::audio(float*,std::size_t,bool) { return false; }
std::string PluginWorker::channel(const sdrx_channel_block&) { return {}; }
void PluginWorker::reset(int) {}
int PluginWorker::serve(const QString&,const QString&,const QString&) { return 2; }
#endif
}
