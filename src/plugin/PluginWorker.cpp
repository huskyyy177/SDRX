#include "plugin/PluginWorker.h"
#include "plugin/PluginManager.h"
#include "audio/VstEffect.h"
#include <QCoreApplication>
#include <QFileInfo>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <thread>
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
enum Op : unsigned { Hello, Audio, Channel, ResetAll, ResetAudio, ResetChannel, Quit, Dsp, VstHello, VstAudio, VstReset };
constexpr unsigned capacity = 8192;
bool finiteSamples(std::span<const float> output) {
    return std::all_of(output.begin(),output.end(),[](float value){return std::isfinite(value);});
}
struct Packet {
    uint32_t op, frames, channel, caps, count;
    int32_t result;
    double rate, hz, width;
    char mode[16], text[4096];
    unsigned modeCount, wantMono;
    struct {char id[16]; double bandwidth;} modes[32];
    float samples[capacity * 2],mono[capacity];
    unsigned paramCount;
    struct { double value; wchar_t label[128]; } params[256];
};
struct Handles {
    HANDLE memory = nullptr, request = nullptr, reply = nullptr, process = nullptr;
    Packet* packet = nullptr;
    HANDLE timer=nullptr;
    ~Handles() {
        if (packet) UnmapViewOfFile(packet);
        for (auto h : {memory, request, reply, process,timer}) if (h) CloseHandle(h);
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
using Clock=std::chrono::steady_clock;
struct PluginWorker::State : Handles {
    std::atomic<bool> failed{false};
    std::atomic<std::uint64_t> calls{0},timeouts{0},bypassed{0},dropped{0},faults{0};
    std::atomic<double> lastMs{0},peakMs{0};
    bool outstanding=false,vst=false,resetNeeded=false;
    Clock::time_point sent{},resume{};
    unsigned fade=0;
    std::vector<float> scratch;
    // A downstream processor can see only a complete, finite reply.
    bool validate(std::span<const float> output) {
        if (finiteSamples(output)) return true;
        ++faults;++bypassed;failed=true;TerminateProcess(process,2);return false;
    }
    void mix(float* dst,const float* src,std::size_t frames,unsigned channels,bool silence=false) {
        for (std::size_t i=0;i<frames;++i) {
            const auto weight=1.f-float(fade)/240.f;
            for (unsigned c=0;c<channels;++c) {
                auto& out=dst[i*channels+c];
                out=std::lerp(silence ? 0.f : out,src[i*channels+c],weight);
            }
            if (fade) --fade;
        }
    }
};

struct PluginWorker::Observer {
    struct Block {
        unsigned id=0,frames=0;
        std::uint64_t epoch=0;
        double rate=0,hz=0,width=0;
        char mode[16]{};
        std::array<float,capacity*2> data;
    };
    PluginWorker& host;
    std::mutex mutex;
    std::condition_variable changed;
    std::array<std::uint64_t,kMaxVfos> epoch{},applied{};
    std::array<std::string,kMaxVfos> text;
    static constexpr std::size_t size=32;
    std::unique_ptr<Block[]> ring=std::make_unique<Block[]>(size);
    std::size_t head=0,used=0;
    std::jthread worker;
    explicit Observer(PluginWorker& owner):host(owner),worker([this](std::stop_token stop){run(stop);}) {}
    ~Observer() {worker.request_stop();changed.notify_one();worker.join();}
    void invalidate(int channel) {
        std::lock_guard lock(mutex);
        if (channel==-2) {
            used=0;
            for (int i=0;i<kMaxVfos;++i) {++epoch[i];text[i].clear();}
        } else if (validVfo(channel)) {
            ++epoch[channel];text[channel].clear();
        }
    }
    void enqueue(const sdrx_channel_block& input) {
        if (!host.alive()) {++host.s_->bypassed;return;}
        const auto id=input.channel_id;
        std::lock_guard lock(mutex);
        // Never wait for IPC or process an observation across a dropped block.
        for (unsigned off=0;off<input.frame_count;) {
            if (used==size) {
                auto lost=ring[head].id;head=(head+1)%size;--used;
                ++epoch[lost];text[lost].clear();++host.s_->dropped;
            }
            auto& b=ring[(head+used++)%size];
            b.id=id;b.frames=std::min(capacity,input.frame_count-off);
            b.epoch=epoch[id];b.hz=input.tuned_hz;b.width=input.bandwidth_hz;b.rate=input.sample_rate;
            strncpy_s(b.mode,input.mode?input.mode:"",_TRUNCATE);
            std::memcpy(b.data.data(),input.interleaved_iq+2*off,b.frames*2*sizeof(float));
            off+=b.frames;
        }
        changed.notify_one();
    }
    void run(std::stop_token stop) {
        Block b;
        while (!stop.stop_requested()) {
            {
                std::unique_lock lock(mutex);
                changed.wait(lock,[&]{return used || stop.stop_requested();});
                if (stop.stop_requested()) break;
                const auto& next=ring[head];head=(head+1)%size;--used;
                if (next.epoch!=epoch[next.id]) {++host.s_->dropped;continue;}
                b=next;
            }
            if (applied[b.id]!=b.epoch) {
                host.s_->packet->channel=b.id;
                if (!host.exchange(ResetChannel,100)) break;
                applied[b.id]=b.epoch;
            }
            auto received=host.channel({sizeof(sdrx_channel_block),b.id,b.mode,b.rate,b.hz,b.width,b.data.data(),b.frames});
            if (!host.alive()) break;
            std::lock_guard lock(mutex);
            if (epoch[b.id]==b.epoch) text[b.id]=std::move(received);
        }
    }
};
PluginWorker::PluginWorker() : s_(std::make_unique<State>()) {}
PluginWorker::~PluginWorker() {
    observer_.reset();
    if (!s_->process) return;
    if (alive() && !s_->outstanding) exchange(Quit,100);
    if (WaitForSingleObject(s_->process,100)==WAIT_TIMEOUT) TerminateProcess(s_->process,2);
}
bool PluginWorker::start(const QString& path,bool vst) {
    const auto id=QStringLiteral("Local\\SDRX-plugin-")+QUuid::createUuid().toString(QUuid::Id128);
    if (!s_->open(id.toStdWString(),true)) return false;
    wchar_t host[32768]{};
    DWORD length=GetModuleFileNameW(nullptr,host,32768);
    if (!length || length>=32768) return false;
    QFileInfo current(QString::fromWCharArray(host,int(length)));
    const auto exe=QDir::toNativeSeparators(current.baseName()=="sdrx_tests" ?
        current.dir().filePath("sdrx.exe") : current.absoluteFilePath()).toStdWString();
    auto command=L"\""+exe+L"\" --plugin-worker \""+QDir::toNativeSeparators(path).toStdWString()
        +L"\" \""+id.toStdWString()+L"\" "+std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW startup{};startup.cb=sizeof(startup);PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&process)) return false;
    CloseHandle(process.hThread);s_->process=process.hProcess;
    s_->vst=vst;
    s_->timer=CreateWaitableTimerExW(nullptr,nullptr,0x2 /* HIGH_RESOLUTION */,TIMER_ALL_ACCESS);
    if (!exchange(vst ? VstHello : Hello,4000)) return false;
    auto& p=*s_->packet;
    p.text[sizeof(p.text)-1]=0;summary=p.text;
    if (vst) {
        if (!p.result || p.paramCount>256) return false;
        for (unsigned i=0;i<p.paramCount;++i) {
            p.params[i].label[127]=0;
            const double value=p.params[i].value;
            if (!(value>=0 && value<=1)) return false;
            parameters.append(QVariantMap{{"label",QString::fromWCharArray(p.params[i].label)},{"value",value}});
        }
        return true;
    }
    for (unsigned i=0;i<std::min(p.modeCount,32u);++i) {
        auto& m=p.modes[i];m.id[15]=0;
        if (m.bandwidth>=100 && m.bandwidth<=1e7) modes.emplace_back(m.id,m.bandwidth);
    }
    capabilities=p.caps;pluginCount=p.count;
    return true;
}
bool PluginWorker::alive() const {return s_->process && !s_->failed && WaitForSingleObject(s_->process,0)==WAIT_TIMEOUT;}
PluginHealth PluginWorker::health() const {
    return {summary,s_->calls,s_->timeouts,s_->bypassed,s_->dropped,s_->faults,s_->lastMs,s_->peakMs,alive()};
}
bool PluginWorker::prepare() {
    if (!alive()) {++s_->bypassed;return false;}
    if (s_->outstanding) {
        if (WaitForSingleObject(s_->reply,0)!=WAIT_OBJECT_0) {
            if (Clock::now()-s_->sent>std::chrono::milliseconds(250)) {
                ++s_->faults;s_->failed=true;TerminateProcess(s_->process,2);
            }
            ++s_->bypassed;return false;
        }
        // The old reply belongs to an obsolete chunk. Never play it later.
        s_->outstanding=false;
        if (s_->packet->result<0) {++s_->faults;++s_->bypassed;s_->failed=true;return false;}
    }
    if (Clock::now()<s_->resume) {++s_->bypassed;return false;}
    if (s_->resetNeeded) {
        if (!exchange(s_->vst?VstReset:ResetAll,1)) return false;
        s_->fade=240;s_->resetNeeded=false;
    }
    return true;
}
bool PluginWorker::exchange(unsigned op,unsigned timeoutMs) {
    if (!alive() || s_->outstanding) {++s_->bypassed;return false;}
    auto& packet=*s_->packet;
    packet.op=op;packet.result=0;
    const bool realtime=timeoutMs<=2;
    const bool tracking=op==Audio || op==Dsp || op==Channel || op==VstAudio;
    s_->sent=Clock::now();
    HANDLE wait[]={s_->reply,s_->process,s_->timer};
    DWORD count=2;
    if (realtime && s_->timer) {
        LARGE_INTEGER due{};due.QuadPart=-10000LL*timeoutMs;
        if (SetWaitableTimer(s_->timer,&due,0,nullptr,nullptr,FALSE)) count=3;
    }
    const auto result=SetEvent(s_->request) ? WaitForMultipleObjects(count,wait,FALSE,timeoutMs+(count==3?2:0)) : WAIT_FAILED;
    const auto now=Clock::now();
    const auto elapsed=std::chrono::duration<double,std::milli>(now-s_->sent).count();
    if (tracking) {++s_->calls;s_->lastMs=elapsed;s_->peakMs=std::max(s_->peakMs.load(),elapsed);}
    if (result==WAIT_OBJECT_0 && packet.result>=0 && (!realtime || elapsed<timeoutMs+.75)) return true;
    ++s_->bypassed;
    if (result==WAIT_TIMEOUT || result==WAIT_OBJECT_0+2 || (result==WAIT_OBJECT_0 && packet.result>=0)) {
        ++s_->timeouts;
        if (realtime) {
            s_->outstanding=result!=WAIT_OBJECT_0;
            s_->resetNeeded=true;
            s_->resume=now+std::chrono::milliseconds(50);
            return false;
        }
    }
    ++s_->faults;s_->failed=true;
    if (WaitForSingleObject(s_->process,0)==WAIT_TIMEOUT) TerminateProcess(s_->process,2);
    return false;
}
bool PluginWorker::dsp(const sdrx_channel_block& src,float* iq,float* mono) {
    if (!prepare()) return false;
    auto& b=*s_->packet;b.rate=src.sample_rate;b.hz=src.tuned_hz;b.width=src.bandwidth_hz;b.channel=src.channel_id;
    b.wantMono=mono!=nullptr;strncpy_s(b.mode,src.mode ? src.mode : "",_TRUNCATE);
    const auto channels=mono ? 1u : 2u;
    s_->scratch.resize(std::size_t(src.frame_count)*channels);
    for (unsigned off=0;off<src.frame_count;) {
        const auto n=std::min(src.frame_count-off,capacity);b.frames=n;
        std::memcpy(b.samples,iq+off*2,n*2*sizeof(float));
        if (!exchange(Dsp,1) || (mono && !b.result)) return false;
        std::memcpy(s_->scratch.data()+off*channels,mono?b.mono:b.samples,n*channels*sizeof(float));
        off+=n;
    }
    if (!s_->validate(s_->scratch)) return false;
    s_->mix(mono?mono:iq,s_->scratch.data(),src.frame_count,channels,mono!=nullptr);
    return mono!=nullptr;
}
bool PluginWorker::audio(float* data,std::size_t count,bool skipDemo) {
    if (!(capabilities & SDRX_CAP_AUDIO_PROCESSOR) || !data || !prepare()) return false;
    s_->scratch.resize(count);
    for (std::size_t off=0;off<count;) {
        auto n=std::min<std::size_t>(count-off,capacity);auto& b=*s_->packet;
        b.frames=static_cast<unsigned>(n);b.channel=skipDemo;
        std::memcpy(b.samples,data+off,n*sizeof(float));
        if (!exchange(Audio,1) || !b.result) return false;
        std::memcpy(s_->scratch.data()+off,b.samples,n*sizeof(float));off+=n;
    }
    if (!s_->validate(s_->scratch)) return false;
    s_->mix(data,s_->scratch.data(),count,1);return true;
}
bool PluginWorker::vstAudio(std::span<float> stereo,std::span<const double> updates) {
    if (stereo.size()%2 || updates.size()>256 || !prepare()) return false;
    auto& b=*s_->packet;
    s_->scratch.resize(stereo.size());
    for (std::size_t off=0;off<stereo.size();) {
        const auto frames=std::min<std::size_t>((stereo.size()-off)/2,capacity);
        b.frames=unsigned(frames);
        b.paramCount=off ? 0 : unsigned(updates.size());
        for (unsigned i=0;i<b.paramCount;++i) b.params[i].value=updates[i];
        std::memcpy(b.samples,stereo.data()+off,2*frames*sizeof(float));
        if (!exchange(VstAudio,1) || !b.result) return false;
        std::memcpy(s_->scratch.data()+off,b.samples,2*frames*sizeof(float));off+=2*frames;
    }
    if (!s_->validate(s_->scratch)) return false;
    s_->mix(stereo.data(),s_->scratch.data(),stereo.size()/2,2);return true;
}
void PluginWorker::startObserver() {observer_=std::make_unique<Observer>(*this);}
void PluginWorker::observe(const sdrx_channel_block& input) {
    if (observer_ && input.channel_id<kMaxVfos && input.interleaved_iq) observer_->enqueue(input);
}
std::string PluginWorker::decoderText(int id) const {
    if (!observer_ || !validVfo(id) || !alive()) return {};
    std::lock_guard lock(observer_->mutex);
    return observer_->text[id];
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
    if (observer_) {observer_->invalidate(channel);return;}
    if (!prepare()) return;
    s_->packet->channel = channel;
    exchange(s_->vst ? VstReset : channel==-2 ? ResetAll : channel==-1 ? ResetAudio : ResetChannel,1);
}
int PluginWorker::serve(const QString& directory, const QString& mapping, const QString& parent) {
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
    Handles ipc;
    ipc.process = OpenProcess(SYNCHRONIZE,FALSE,parent.toULong());
    if (!ipc.process || !ipc.open(mapping.toStdWString(),false)) return 2;
    PluginManager plugins;
    std::shared_ptr<VstEffect> effect;
    auto& b=*ipc.packet; HANDLE wait[]={ipc.request,ipc.process};
    while (WaitForMultipleObjects(2,wait,FALSE,INFINITE)==WAIT_OBJECT_0) {
        try {
        switch (b.op) {
        case VstHello: {
            QString error;
            effect=VstEffect::loadLocal(directory.toStdWString(),error);
            b.result=effect!=nullptr;
            strncpy_s(b.text,(effect ? effect->name() : error).toUtf8().constData(),_TRUNCATE);
            if (effect) {
                const auto params=effect->parameters();
                b.paramCount=unsigned(std::min<qsizetype>(256,params.size()));
                for (unsigned i=0;i<b.paramCount;++i) {
                    auto row=params[i].toMap();
                    wcsncpy_s(b.params[i].label,row["label"].toString().toStdWString().c_str(),_TRUNCATE);
                    b.params[i].value=row["value"].toDouble();
                }
            }
            break;
        }
        case VstAudio:
            if (!effect || b.frames>capacity || b.paramCount>256) return 2;
            for (unsigned i=0;i<b.paramCount;++i) if (b.params[i].value!=-1. && !effect->setParameter(int(i),b.params[i].value)) return 3;
            b.result=effect->process({b.samples,2*b.frames}) ? 1 : -1;
            break;
        case VstReset:
            if (!effect) return 2;
            effect->discontinuity();b.result=effect->bypassed() ? -1 : 1;break;
        case Hello:
            b.count=static_cast<unsigned>(plugins.scan(directory.toStdWString())); b.caps=0;
            for (const auto& info:plugins.plugins()) b.caps|=info.capabilities;
            b.modeCount=0;
            for (const auto& m:plugins.modes()) { if (b.modeCount>=32) break; auto& row=b.modes[b.modeCount++]; strncpy_s(row.id,m.id.c_str(),_TRUNCATE); row.bandwidth=m.bandwidth; }
            strncpy_s(b.text,b.count ? plugins.summary().c_str() : plugins.scanError().c_str(),_TRUNCATE); break;
        case Audio: if (b.frames>capacity) return 2; b.result=plugins.processAudio(b.samples,b.frames,b.channel!=0); break;
        case Dsp:
            if (b.frames>capacity || b.channel>=kMaxVfos) return 2;
            b.mode[15]=0;
            b.result=plugins.processDsp({sizeof(sdrx_channel_block),b.channel,b.mode,b.rate,b.hz,b.width,b.samples,b.frames},b.samples,b.wantMono ? b.mono : nullptr,!b.wantMono);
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
        // A late reply is deliberately discarded by the host. Detect bad
        // samples here as well, so a timeout cannot revive a faulty worker.
        if (plugins.faulted()) b.result=-1;
        if (b.result>=0) {
            std::span<const float> output;
            if (b.op==Audio) output={b.samples,b.frames};
            else if (b.op==VstAudio || (b.op==Dsp && !b.wantMono)) output={b.samples,2*b.frames};
            else if (b.op==Dsp && b.result) output={b.mono,b.frames};
            if (!finiteSamples(output)) b.result=-1;
        }
        } catch (...) {b.result=-1;}
        const bool failed=b.result<0;
        if (!SetEvent(ipc.reply) || failed) return 2;
    }
    return 0;
}
#else
struct PluginWorker::State {};
struct PluginWorker::Observer {};
PluginWorker::PluginWorker() = default;
PluginWorker::~PluginWorker() = default;
bool PluginWorker::start(const QString&,bool) {return false;}
PluginHealth PluginWorker::health() const {return {};}
bool PluginWorker::alive() const {return false;}
bool PluginWorker::dsp(const sdrx_channel_block&,float*,float*) {return false;}
bool PluginWorker::audio(float*,std::size_t,bool) {return false;}
bool PluginWorker::vstAudio(std::span<float>,std::span<const double>) {return false;}
void PluginWorker::startObserver() {}
void PluginWorker::observe(const sdrx_channel_block&) {}
std::string PluginWorker::decoderText(int) const {return {};}
void PluginWorker::reset(int) {}
int PluginWorker::serve(const QString&,const QString&,const QString&) {return 2;}
#endif
}
