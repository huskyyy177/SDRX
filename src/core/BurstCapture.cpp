#include "core/BurstCapture.h"
#include "core/IqHistory.h"
#include "core/SpscRingBuffer.h"
#include "core/WavRecorder.h"
#include "dsp/BurstDetector.h"
#include <QDateTime>
#include <QUuid>
#include <algorithm>
#include <bit>
#include <condition_variable>
#include <list>
#include <mutex>
#include <thread>
#include <utility>

namespace sdrx {
namespace {
SpectrumConfig detectorConfig(double rate) {
    SpectrumConfig c;
    c.fftSize=std::bit_floor(std::clamp<std::size_t>(std::size_t(rate*.006),256,32768));
    if (rate/c.fftSize>1200.) c.fftSize=std::bit_ceil(std::size_t(rate/1000.));
    c.smoothing=c.decay=0; c.maxFrameRate=100; c.gpuFft=false;
    return c;
}
}
struct BurstCapture::Impl {
    struct Tag { RfBlockState rf; double rate; std::size_t size; };
    struct Sink {
        Sink(double rate,const DemodParams& p,Clock::time_point t,double observed)
            :hz(p.tunedHz),deadline(t+std::chrono::seconds(60)),lastSeen(observed),demod(rate,p) {}
        const double hz;
        const Clock::time_point deadline;
        double lastSeen;
        Demodulator demod;
        WavRecorder file;
        std::vector<float> audio;
        std::uint64_t frames=0;
        void feed(std::span<const cf32> iq) {
            for (std::size_t pos=0;pos<iq.size() && frames<60*48000;) {
                const auto n=std::min<std::size_t>(4096,iq.size()-pos);
                demod.processStereo(iq.data()+pos,n,audio);
                const auto count=std::min<std::size_t>(audio.size()/2,60*48000-frames);
                if (count && !file.pushStereo(audio.data(),count*2)) throw std::runtime_error(file.lastError());
                frames+=count;
                pos+=n;
            }
        }
    };
    const std::filesystem::path directory;
    DemodParams params;
    const double rate,center;
    const int margin,limit;
    Now now;
    SpectrumEngine detectorFft;
    BurstDetector detector;
    IqHistory history;
    SpscRingBuffer<cf32> samples{1u<<20};
    SpscRingBuffer<Tag> blocks{2048};
    std::atomic<std::uint64_t> dropped{0};
    std::uint64_t pendingLoss=0,previousRevision=0,base=0;
    std::list<Sink> sinks;
    Status current;
    mutable std::mutex statusMutex;
    Status published;
    std::mutex waitMutex;
    std::condition_variable_any ready;
    std::jthread worker;

    Impl(std::filesystem::path dir,const DemodParams& p,double sampleRate,double hz,int db,int max,Now clock)
        :directory(std::move(dir)),params(p),rate(sampleRate),center(hz),margin(db),limit(max),
         now(std::move(clock)),detectorFft(rate,detectorConfig(rate)),history(.125) {
        history.enable(true);
        worker=std::jthread([this](std::stop_token stop){ run(stop); });
    }
    void publish() {
        current.active.clear();
        for (auto& s:sinks) current.active.push_back(s.hz);
        std::lock_guard lock(statusMutex); published=current;
    }
    void expire(std::optional<double> observed={}) {
        const auto stamp=now();
        for (auto it=sinks.begin();it!=sinks.end();) {
            if (stamp>=it->deadline || it->frames>=60*48000 || (observed && *observed-it->lastSeen>=1.3)) {
                it->file.stop();
                if (!it->file.lastError().empty()) throw std::runtime_error(it->file.lastError());
                it=sinks.erase(it);
            } else ++it;
        }
    }
    void observe(SpectrumFrame& frame,std::uint64_t historyEnd) {
        frame.centerFrequency=center;
        const double observed=frame.sampleEnd/rate;
        const double width=params.bandwidthHz;
        detector.observe(frame,width,float(margin),observed);
        for (auto& s:sinks) for (auto peak:detector.present)
            if (std::abs(peak.hz-s.hz)<width*.7) {s.lastSeen=observed;break;}
        expire(observed);
        for (const auto peak:detector.rising) {
            if (int(sinks.size())>=limit || current.count>=1000) break;
            if (std::any_of(sinks.begin(),sinks.end(),[&](auto& s){return std::abs(peak.hz-s.hz)<width*.7;})) continue;
            params.tunedHz=std::round(peak.hz); params.offsetHz=params.tunedHz-center;
            auto& s=sinks.emplace_back(rate,params,now(),observed);
            const auto name=QString("burst_%1_%2Hz_%3.wav")
                .arg(QDateTime::currentDateTimeUtc().toString("yyyyMMdd_HHmmss_zzz"))
                .arg(qRound64(s.hz)).arg(QUuid::createUuid().toString(QUuid::Id128).left(8));
            current.file=directory/name.toStdString();
            RecordingOptions opt; opt.sourceName="Burst"; opt.encoding=WavEncoding::Pcm16;
            opt.audioRoute="burst"; opt.tunedFrequencyHz=s.hz; opt.demodulation=demodModeName(params.mode);
            if (!s.file.start(current.file,kAudioSampleRate,1,NAN,opt)) throw std::runtime_error(s.file.lastError());
            auto prefix=history.snapshot();
            current.lastTrigger=base+frame.sampleStart;
            current.lastFirst=historyEnd-prefix.iq.size();
            s.file.annotate("burst.first_source_sample",std::to_string(current.lastFirst));
            s.file.annotate("burst.trigger_window_start",std::to_string(current.lastTrigger));
            s.file.annotate("burst.source_rate",std::to_string(rate));
            s.feed(prefix.iq); // Includes the current block exactly once.
            ++current.count;
        }
    }
    void run(std::stop_token stop) {
        try {
            std::vector<cf32> block;
            while (!stop.stop_requested()) {
                const auto active=sinks.size();
                expire(); // Also runs when the radio or the display FFT is stalled.
                if (sinks.size()!=active) publish();
                Tag tag{};
                if (!blocks.read(&tag,1)) {
                    std::unique_lock lock(waitMutex);
                    ready.wait_for(lock,stop,std::chrono::milliseconds(20),[&]{return blocks.readAvailable()!=0;});
                    continue;
                }
                if (tag.rate!=rate || tag.rf.centerHz!=center) throw std::runtime_error("输入频率或速率改变，已取消自动捕获");
                block.resize(tag.size);
                if (samples.read(block.data(),tag.size)!=tag.size) throw std::logic_error("自动捕获缓冲区长度不一致");
                const auto first=tag.rf.sourceIndex.value_or(current.input);
                if (tag.rf.gap || previousRevision!=tag.rf.revision || !current.input) {
                    detectorFft.restart(); detector.reset(); history.reset(); base=first;
                    previousRevision=tag.rf.revision;
                    for (auto& s:sinks) {
                        s.demod.reset(); s.lastSeen=0;
                        s.file.annotate("burst.input_boundary",tag.rf.gap.names());
                    }
                }
                // Observations advance only with valid samples. A gap never
                // contributes to the 1.3 s absence interval.
                // Bound history look-ahead even for very large source reads.
                const auto step=std::max<std::size_t>(1,std::size_t(rate*.005));
                for (std::size_t offset=0;offset<block.size();offset+=step) {
                    const auto part=std::span(block).subspan(offset,std::min(step,block.size()-offset));
                    for (auto& s:sinks) s.feed(part);
                    history.push(part,rate,center);
                    detectorFft.processOwned(part.data(),part.size(),[&](SpectrumFrameLease frame){
                        observe(*frame,first+offset+part.size());
                    });
                }
                current.input+=tag.size;
                publish();
            }
        } catch (const std::exception& e) { current.error=e.what(); }
        catch (...) {current.error="自动捕获工作线程异常";}
        sinks.clear(); publish();
    }
};

BurstCapture::BurstCapture(const std::filesystem::path& directory,const DemodParams& params,double rate,double center,
                           int margin,int limit,Now now)
    :impl_(std::make_unique<Impl>(directory,params,rate,center,margin,limit,std::move(now))) {}
BurstCapture::~BurstCapture()=default;
void BurstCapture::push(std::span<const cf32> block,double rate,const RfBlockState& rf) {
    if (block.empty()) return;
    auto& impl=*impl_;
    if (impl.samples.writeAvailable()<block.size() || !impl.blocks.writeAvailable()) {
        impl.pendingLoss+=block.size();
        impl.dropped.fetch_add(block.size(),std::memory_order_relaxed);
        return;
    }
    Impl::Tag tag{rf,rate,block.size()};
    if (impl.pendingLoss) tag.rf.gap.add(Gap::DspQueue,std::exchange(impl.pendingLoss,0));
    impl.samples.write(block.data(),block.size());
    impl.blocks.write(&tag,1);
    impl.ready.notify_one();
}
BurstCapture::Status BurstCapture::status() const {
    std::lock_guard lock(impl_->statusMutex);
    auto status=impl_->published;
    status.dropped=impl_->dropped.load(std::memory_order_relaxed);
    return status;
}
} // namespace sdrx
