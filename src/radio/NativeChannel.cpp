#include "radio/NativeChannel.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>

namespace sdrx::radio {
namespace {
std::optional<StreamMode> streamMode(RxKind kind) {
    switch (kind) {
    case RxKind::Pocsag: return StreamMode::Pocsag;
    case RxKind::Flex: return StreamMode::Flex;
    case RxKind::P25p1: return StreamMode::P25p1;
    case RxKind::P25p2: return StreamMode::P25p2;
    case RxKind::Vdl2: return StreamMode::Vdl2;
    case RxKind::Hfdl: return StreamMode::Hfdl;
    case RxKind::Nxdn48: return StreamMode::Nxdn48;
    case RxKind::Nxdn96: return StreamMode::Nxdn96;
    default: return {};
    }
}
}
bool rxAvailable(RxKind kind) {
    if (auto mode=streamMode(kind)) {
        if (kind!=RxKind::Nxdn48 && kind!=RxKind::Nxdn96) return StreamDecoder::available(*mode);
        return StreamDecoder::available(*mode) || DigitalVoice::available();
    }
    if (kind==RxKind::DvbT || kind==RxKind::DvbT2) return terrestrialAvailable();
    if (kind==RxKind::Dab) return BroadcastReceiver::available(Broadcast::Dab);
    if (kind==RxKind::DvbS || kind==RxKind::DvbS2) return DvbTransport::available(false,kind==RxKind::DvbS2);
    if (kind==RxKind::Drm) return BroadcastReceiver::available(Broadcast::Drm);
    if(kind==RxKind::Angel61)return AngelVoice::available();
    if(kind==RxKind::M17)return M17Modem::available();
    if(kind==RxKind::Dv1600 || kind==RxKind::Dv700)return FreeDv::available();
    if(kind>=RxKind::Dmr && kind<=RxKind::Ysf)return DigitalVoice::available();
    return true;
}
NativeChannel::NativeChannel(RxKind mode, double baud, double shift, bool reverse, std::filesystem::path file, std::optional<VorSite> site, std::string service,int symbols,int tvWidthKhz,double integrateSeconds)
    : kind(mode), baud_(baud), shift_(shift), reverse_(reverse), path_(std::move(file)), site_(std::move(site)), service_(std::move(service)), symbols_(symbols), tvWidthKhz_(tvWidthKhz), integrateSeconds_(integrateSeconds) {
    reading_.status = "等待信道 I/Q";
}
void NativeChannel::resetFormat() {
    p25_.reset();
    angel_.reset(); m17_.reset(); digital_.reset(); dv_.reset(); speech_.clear(); speechQueue_.clear(); voiceReady_=false;
    fsk_.reset(); aircraft_.reset(); sonde_.reset(); vor_.reset(); lora_.reset(); atv_.reset();
    auto& cleanup=ReceiverCleanup::shared();
    cleanup.retire(ft8_);cleanup.retire(broadcast_);
    sampleCount_=expiredSpeechFrames_=0;firstClock_={};finished_=failed_=false;
    droneBurstCount_=0; droneBursts_.reset(); stream_.reset(); acars_.reset(); clock_.reset(); psk31_.reset(); ils_.reset(); weatherFax_.reset();
    previous_={}; carrier_={1,0}; envelope_={}; pixelPhase_=pixelEnergy_=0; pixelCount_=0;
    halfPixels_.clear(); aptLocked_=false;
    if (observatory_) { cleanup.retire(observatory_); fileClosed_=true; }
    if (video_ || terrestrial_) {video_.reset(); cleanup.retire(terrestrial_); fileClosed_=true;}
    if (recorder_) { cleanup.retire(recorder_); fileClosed_=true; }
    std::lock_guard lock(mutex_);
    vessels_.clear();
    grants_.clear();reading_={};reading_.grantSequence=grants_.sequence(); rows_.clear(); aptRowTimes_.clear(); tvPicture_.clear();
    reading_.status=fileClosed_ ? "录制已结束，文件已保存" : "等待信道 I/Q";
}
void NativeChannel::discontinuity() { resetFormat(); rate_=0; }
RxReading NativeChannel::reading() const { std::lock_guard lock(mutex_); return reading_; }
Bytes NativeChannel::image(int& rows, int* width, std::int64_t* firstLineMs) const {
    std::lock_guard lock(mutex_);
    if (firstLineMs) *firstLineMs=aptRowTimes_.empty() ? 0 : aptRowTimes_.front();
    if (kind==RxKind::Atv625 || kind==RxKind::Atv525) {
        if (width) *width=TelevisionFormat::width;
        rows=int(tvPicture_.size()/TelevisionFormat::width);
        return tvPicture_;
    }
    const int lineWidth=kind==RxKind::Wefax ? WeatherFax::width : 2080;
    if (width) *width=lineWidth;
    rows=int(rows_.size()); Bytes image;
    image.reserve(rows*lineWidth);
    for (auto& row : rows_) image.insert(image.end(),row.begin(),row.end());
    return image;
}
void NativeChannel::record(Message message) {
    std::lock_guard lock(mutex_);
    if (message.radial && site_) {
        message.station=site_->name; message.latitude=site_->lat; message.longitude=site_->lon;
        message.radial=std::fmod(*message.radial+site_->declination+360.,360.); // true azimuth for the map
    }
    if (kind==RxKind::Ft8 && message.audioOffsetHz) {
        using namespace std::chrono;
        if (reading_.heard.size()==32) reading_.heard.pop_front();
        auto offset=message.receptionMs.value_or(0);
        auto clock=advanceRf(firstClock_,offset,1000.);
        HeardFt8 event{message.text,frequency_+*message.audioOffsetHz,duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count()};
        if (clock.captureUtcNs) event.captureUtcMs=*clock.captureUtcNs/1000000;
        event.deviceTimeNs=clock.deviceTimeNs;event.relativeMs=offset;event.estimated=clock.estimatedUtc;
        reading_.heard.push_back(std::move(event));
    }
    if(kind==RxKind::Ais && !message.station.empty()) {
        if(vessels_.size()>=2048 && !vessels_.contains(message.station)) vessels_.erase(vessels_.begin());
        auto& facts=vessels_[message.station];
        if(!message.traffic.call.empty()) facts.call=message.traffic.call;
        if(message.traffic.shipType) facts.shipType=message.traffic.shipType;
        message.traffic.call=facts.call;
        message.traffic.shipType=facts.shipType;
        if(!message.latitude) for(auto& target:reading_.targets) if(target.station==message.station) {
            target.traffic.call=facts.call;
            target.traffic.shipType=facts.shipType;
            break;
        }
    }
    if (events_.size()>=4096) { events_.pop_front(); ++missed_; }
    const auto stamp=message.receptionMs ? advanceRf(firstClock_,*message.receptionMs,1000.) : eventClock_;
    const auto nowMs=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    events_.push_back({message,stamp.captureUtcNs ? *stamp.captureUtcNs/1000000 : nowMs,frequency_,eventPower_,!stamp.captureUtcNs || stamp.estimatedUtc,stamp.playbackNs});
    ++reading_.frames;
    if (kind != RxKind::Rtty && kind != RxKind::Psk31 && !reading_.text.empty()) reading_.text+='\n';
    reading_.text+=message.text;
    if (reading_.text.size()>2048) {
        auto first=reading_.text.size()-1536;
        while ((static_cast<unsigned char>(reading_.text[first])&0xc0)==0x80) ++first;
        reading_.text.erase(0,first);
    }
    if (message.latitude && message.longitude && std::abs(*message.latitude) <= 90 && std::abs(*message.longitude) <= 180) {
        auto& targets = reading_.targets;
        auto existing = std::find_if(targets.begin(), targets.end(), [&](const auto& t) { return t.station == message.station; });
        MapTarget target;
        if (existing != targets.end()) { target = std::move(*existing); targets.erase(existing); }
        else if (targets.size() == 128) targets.erase(targets.begin());
        using namespace std::chrono;
        const auto now = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
        if (now - target.receivedMs > 900000) target.trail.clear();
        target.receivedMs = now;
        target.dbfs=eventPower_;
        auto& trail = target.trail;
        if (trail.empty() || trail.back().latitude != *message.latitude || trail.back().longitude != *message.longitude
            || trail.back().altitudeFt != message.traffic.altitudeFt) {
            if (trail.size() == 48) trail.pop_front();
            trail.push_back({*message.latitude, *message.longitude, message.traffic.altitudeFt});
        }
        static_cast<Message&>(target) = std::move(message);
        targets.push_back(std::move(target));
    } else if (kind == RxKind::Aircraft) {
        // Velocity and identity arrive independently of CPR positions. Updating
        // their data must never extend the lifetime of the last geographic fix.
        for (auto& target : reading_.targets) {
            if (target.station == message.station) { target.traffic = std::move(message.traffic); break; }
        }
    }
}
bool NativeChannel::tracksStep(double before,double after,double bandwidth) const {
    return doppler_.load(std::memory_order_relaxed) && std::abs(after-before)<=.25*bandwidth;
}
void NativeChannel::feed(std::span<const cf32> iq, double rate, double frequency, double bandwidth,const RfBlockState& clock) {
    if (iq.empty() || fileClosed_ || finished_) return;
    // Keep the decoder's channel plan, slot and home frequency through its own rigctl retunes.
    if (frequency_!=frequency && rate==rate_ && width_==bandwidth &&
        ((kind==RxKind::Trunk && stream_) || tracksStep(frequency_,frequency,bandwidth))) {
        frequency_=frequency;
        std::lock_guard lock(mutex_);
        reading_.frequency=frequency;
    }
    if (rate!=rate_ || frequency!=frequency_ || width_!=bandwidth) {
        resetFormat(); if (fileClosed_) return;
        rate_=rate; frequency_=frequency; width_=bandwidth;firstClock_=clock;
        if(kind==RxKind::P25cc) p25_=std::make_unique<P25Control>(rate);
        if (kind==RxKind::Rtty || kind==RxKind::Packet || kind==RxKind::Ais)
            fsk_=std::make_unique<FskReceiver>(kind==RxKind::Packet ? FskMode::Packet : kind==RxKind::Ais ? FskMode::Ais : FskMode::Rtty, rate, baud_, shift_, reverse_);
        if (kind==RxKind::Navtex) fsk_=std::make_unique<FskReceiver>(FskMode::Navtex,rate);
        if (kind==RxKind::DscHf || kind==RxKind::DscVhf)
            fsk_ = std::make_unique<FskReceiver>(kind==RxKind::DscHf ? FskMode::DscHf : FskMode::DscVhf,rate);
        if (kind==RxKind::Angel61) angel_=std::make_unique<AngelVoice>(false,rate);
        if (kind==RxKind::M17) m17_=std::make_unique<M17Modem>(rate);
        if (kind==RxKind::Trunk) stream_=std::make_unique<StreamDecoder>(trunkMode_,rate,frequency,"",trunk_);
        else if (auto mode=streamMode(kind); mode && StreamDecoder::available(*mode))
            stream_=std::make_unique<StreamDecoder>(*mode,rate,frequency,service_);
        else if (kind>=RxKind::Dmr && kind<=RxKind::Nxdn96)
            digital_=std::make_unique<DigitalVoice>(int(kind)-int(RxKind::Dmr),rate);
        else if (mode)
            throw std::runtime_error("所选信道的解码器不可用");
        if (kind==RxKind::Dv1600 || kind==RxKind::Dv700) dv_=std::make_unique<FreeDv>(kind==RxKind::Dv1600?0:7,rate);
        if (kind==RxKind::DvbT || kind==RxKind::DvbT2)
            terrestrial_=std::make_unique<TerrestrialReceiver>(kind==RxKind::DvbT2, tvWidthKhz_, rate, path_);
        if (kind==RxKind::DvbS || kind==RxKind::DvbS2) video_=std::make_unique<DvbTransport>(rate,symbols_,path_, kind==RxKind::DvbS2);
        if (kind==RxKind::Hydrogen || kind==RxKind::Solar || kind==RxKind::Sid)
            observatory_=std::make_unique<Observatory>(kind==RxKind::Hydrogen ? Observation::Hydrogen : kind==RxKind::Solar ? Observation::Solar : Observation::Sid, rate,frequency,bandwidth,integrateSeconds_,path_);
        if (kind==RxKind::Atv625 || kind==RxKind::Atv525) atv_=std::make_unique<AtvReader>(kind==RxKind::Atv625,rate);
        if (kind>=RxKind::Dcf77 && kind<=RxKind::Msf) clock_=std::make_unique<RadioClock>(static_cast<ClockStation>(int(kind)-int(RxKind::Dcf77)),rate);
        if (kind==RxKind::Psk31) psk31_=std::make_unique<Psk31Receiver>(rate);
        if (kind==RxKind::Ils) ils_=std::make_unique<IlsReceiver>(rate);
        if (kind==RxKind::Wefax) weatherFax_=std::make_unique<WeatherFax>(rate);
        if (kind==RxKind::Ft8) ft8_=std::make_unique<Ft8Receiver>(rate);
        if (kind==RxKind::Dab || kind==RxKind::Drm)
            broadcast_=std::make_unique<BroadcastReceiver>(kind==RxKind::Dab?Broadcast::Dab:Broadcast::Drm,rate,service_);
        if (kind==RxKind::Lora) lora_=std::make_unique<ChirpReader>(rate,chirp_);
        if (kind==RxKind::Rs41) sonde_=std::make_unique<SondeReceiver>(rate);
        if (kind==RxKind::Vor) vor_=std::make_unique<VorReceiver>(rate);
        if (kind==RxKind::DroneBurst) droneBursts_=std::make_unique<DroneBurstMeter>(rate);
        if (kind==RxKind::Acars) acars_=std::make_unique<AcarsReceiver>(rate);
        if (kind==RxKind::Aircraft) aircraft_=std::make_unique<AircraftReceiver>(surfaceReference_);
        if (kind==RxKind::Apt) rotation_=std::polar(1.,-kTwoPi*2400/rate);
        if (kind==RxKind::File) {
            recorder_=std::make_unique<WavRecorder>();
            if (!recorder_->start(path_,rate,2,frequency)) {
                std::lock_guard lock(mutex_); reading_.status=recorder_->lastError(); fileClosed_=true; return;
            }
        }
        std::lock_guard lock(mutex_);
        reading_.status=kind==RxKind::File ? "正在写入信道 I/Q" : "接收中";
        reading_.frequency=frequency; reading_.rate=rate;
    }
    eventClock_=clock;
    // Bounded block RMS estimate, independent of the currently selected VFO.
    double energy=0;
    const auto stride=std::max<std::size_t>(1,iq.size()/256);
    for (std::size_t i=0;i<iq.size();i+=stride) energy+=std::norm(iq[i]);
    eventPower_=10*std::log10(std::max(1e-18,energy/((iq.size()+stride-1)/stride)));
    sampleCount_+=iq.size();
    if (angel_) {
        const auto count=angel_->receive(iq,speech_);
        if (count) {
            expiredSpeechFrames_+=appendSpeech(speechQueue_,speech_);
            std::lock_guard lock(mutex_);reading_.frames+=count;reading_.status="Angel61 WB · Opus 48 kHz";
        }
    }
    if (m17_) {
        std::string status; auto frames=m17_->receive(iq,speech_,status); expiredSpeechFrames_+=appendSpeech(speechQueue_,speech_);
        std::lock_guard lock(mutex_); if(!status.empty())reading_.status=status; reading_.frames+=frames;
    }
    if (digital_) {
        std::string status; digital_->feed(iq,speech_,status);
        expiredSpeechFrames_+=appendSpeech(speechQueue_,speech_);
        std::lock_guard lock(mutex_);
        if (!status.empty() && status.find_first_not_of(" ")!=status.npos) reading_.status=status;
        if (!speech_.empty()) ++reading_.frames;
    }
    if (dv_) {
        dv_->receive(iq,speech_); expiredSpeechFrames_+=appendSpeech(speechQueue_,speech_);
        std::lock_guard lock(mutex_); reading_.status=dv_->locked()?"FreeDV 已同步":"搜索 FreeDV 帧";
        if (!speech_.empty() && dv_->locked()) ++reading_.frames;
    }
    if (fsk_) fsk_->feed(iq,[&](Message m){record(std::move(m));});
    if (broadcast_) {
        std::string status; broadcast_->feed(iq,status);
        std::lock_guard lock(mutex_); reading_.status=std::move(status); reading_.frames=broadcast_->audioFrames();
    }
    if (observatory_) {
        if (const auto point=observatory_->feed(iq)) {
            std::lock_guard lock(mutex_); reading_.status=point->summary; reading_.power=point->powerDb; ++reading_.frames;
        }
    }
    if (terrestrial_) {
        terrestrial_->feed(iq);
        std::lock_guard lock(mutex_);
        reading_.frames=terrestrial_->packets();
        reading_.status=terrestrial_->status();
    }
    if (video_) {
        const auto state=video_->feed(iq);
        std::lock_guard lock(mutex_);
        reading_.frames=state.packets;
        reading_.status=state.status;
        if (state.dropped) reading_.status+=" · 丢弃 I/Q 样本 "+std::to_string(state.dropped);
    }
    if (atv_) atv_->feed(iq,[&](const Bytes& field) {
        std::lock_guard lock(mutex_); tvPicture_=field; ++reading_.frames;
    });
    const auto report=[this](Message m){ record(std::move(m)); };
    if(p25_) p25_->feed(iq,[this](VoiceGrant grant){
        std::lock_guard lock(mutex_); grants_.push(grant);reading_.grantSequence=grants_.sequence(); ++reading_.frames;
        reading_.text="TG "+std::to_string(grant.group)+" · "+std::to_string(std::llround(grant.hz))+" Hz";
    });
    if (stream_) {
        std::string status;
        stream_->feed(iq,report,speech_,status);
        if (!speech_.empty()) expiredSpeechFrames_+=appendSpeech(speechQueue_,speech_);
        std::lock_guard lock(mutex_); reading_.status=std::move(status);
        reading_.frequency=frequency_; // A trunk retune keeps the stream decoder alive.
    }
    if (droneBursts_) {
        if(const auto count=droneBursts_->feed(iq,report)) {
            droneBurstCount_+=count;
            std::lock_guard lock(mutex_);
            reading_.status="DroneID 突发 "+std::to_string(droneBurstCount_)+" · 导频相关度 "+std::to_string(std::lround(100*droneBursts_->confidence()))+"%";
        }
    }
    if (acars_) acars_->feed(iq,report);
    if (clock_) clock_->feed(iq,report);
    if (ils_) ils_->feed(iq,report);
    if (psk31_) psk31_->feed(iq,report);
    if (weatherFax_) weatherFax_->feed(iq,[this](Bytes row){
        std::lock_guard lock(mutex_);
        rows_.push_back(std::move(row));
        if (rows_.size()>2400) rows_.pop_front();
        ++reading_.frames;
    });
    if (ft8_) ft8_->feed(iq,[&](Message m){record(std::move(m));});
    if (lora_) lora_->feed(iq,[&](Message m){record(std::move(m));});
    if (sonde_) sonde_->feed(iq,[&](Message m){record(std::move(m));});
    if (vor_) vor_->feed(iq,[&](Message m){record(std::move(m));});
    if (aircraft_) aircraft_->feed(iq,rate,[&](Message m){record(std::move(m));});
    if (aircraft_ || lora_) {
        std::lock_guard lock(mutex_);
        reading_.rejected=aircraft_ ? aircraft_->rejected() : lora_->rejected();
        if (aircraft_) reading_.pulseTrains=aircraft_->pulseTrains();
    }
    if (kind==RxKind::Apt) apt(iq);
    if (recorder_ && !recorder_->push(iq.data(),iq.size())) {
        std::lock_guard lock(mutex_); reading_.status=recorder_->lastError(); fileClosed_=true; return;
    }
    double offset=0,power=0;
    if (kind==RxKind::Afc) {
        std::complex<double> sum{};
        for (auto s : iq) { sum+=std::complex<double>(s*std::conj(previous_)); power+=std::norm(s); previous_=s; }
        offset=std::arg(sum)*rate/kTwoPi; power=10*std::log10(std::max(1e-18,power/iq.size()));
    }
    std::lock_guard lock(mutex_); reading_.samples+=iq.size();
    reading_.deviceTimeNs=clock.deviceTimeNs;reading_.estimatedUtc=clock.estimatedUtc;
    if (clock.captureUtcNs) reading_.captureUtcMs=*clock.captureUtcNs/1000000;
    if (observatory_) if (auto e=observatory_->error(); !e.empty()) reading_.status="记录失败 · "+e;
    updateSpeechStats();
    if (kind==RxKind::Afc) { double a=-std::expm1(-double(iq.size())/rate*4.); reading_.offset+=a*(offset-reading_.offset); reading_.power=power; }
}
void NativeChannel::updateSpeechStats() {
    reading_.expiredSpeechFrames=expiredSpeechFrames_+(stream_?stream_->expiredFrames():0)+(broadcast_?broadcast_->dropped():0);
    reading_.speechDelayMs=double(broadcast_ ? broadcast_->buffered() : speechQueue_.size())/48.;
}
void NativeChannel::finish(std::stop_token stop) {
    if (finished_) return;
    finished_=true;
    const auto report=[this](Message m){record(std::move(m));};
    if (ft8_) ft8_->finish(report);
    if (stream_) {
        std::string status;
        stream_->finish(report,speech_,status,stop);
        expiredSpeechFrames_+=appendSpeech(speechQueue_,speech_);
        std::lock_guard lock(mutex_);reading_.status=std::move(status);updateSpeechStats();
    }
    if (video_) {
        auto state=video_->finish(stop);
        std::lock_guard lock(mutex_);reading_.frames=state.packets;reading_.status=state.status;
        if (state.dropped) reading_.status+=" · 丢弃 I/Q 样本 "+std::to_string(state.dropped);
    }
    if (terrestrial_) {
        terrestrial_->finish();
        std::lock_guard lock(mutex_);reading_.frames=terrestrial_->packets();reading_.status=terrestrial_->status();
    }
    if (observatory_) {
        observatory_->finish();
        if (auto e=observatory_->error(); !e.empty()) {std::lock_guard lock(mutex_);reading_.status="记录失败 · "+e;}
    }
    if (recorder_) {
        recorder_->stop();
        std::lock_guard lock(mutex_);
        reading_.status=recorder_->lastError().empty()?"录制已结束，文件已保存":recorder_->lastError();
    }
}
void NativeChannel::fail(std::string reason) {
    failed_=true;
    cancel();
    speechQueue_.clear();
    std::lock_guard lock(mutex_);
    reading_.speechDelayMs=0;
    reading_.status="解码器已停用 · "+std::move(reason);
}
void NativeChannel::cancel() {
    if (finished_) return;
    finished_=true;
    stream_.reset();video_.reset();
    // Explicit stop guarantees that a mounted IQ file can be reopened on return.
    if (recorder_) {
        fileClosed_=true;recorder_->stop();
        std::lock_guard lock(mutex_);
        reading_.status=recorder_->lastError().empty()?"录制已结束，文件已保存":recorder_->lastError();
        recorder_.reset();
    }
    if (kind==RxKind::DvbS || kind==RxKind::DvbS2) fileClosed_=true;
    auto& cleanup=ReceiverCleanup::shared();
    cleanup.retire(ft8_);cleanup.retire(broadcast_);
    if (terrestrial_ || observatory_) fileClosed_=true;
    cleanup.retire(terrestrial_);cleanup.retire(observatory_);
}
bool NativeChannel::renderSpeech(std::vector<float>& stereo) {
    if(kind==RxKind::P25cc) {std::fill(stereo.begin(),stereo.end(),0.f);return true;}
    if (broadcast_) {broadcast_->render(stereo); return true;}
    if (!dv_ && !digital_ && !m17_ && !angel_ && !(stream_ && stream_->hasVoice())) return false;
    if (speechQueue_.size()>=stereo.size()/2) voiceReady_=true;
    for(std::size_t i=0;i<stereo.size();i+=2) {
        float sample=0;
        if (voiceReady_ && !speechQueue_.empty()) {sample=speechQueue_.front(); speechQueue_.pop_front();} else voiceReady_=false;
        stereo[i]=stereo[i+1]=sample;
    }
    return true;
}
void NativeChannel::apt(std::span<const cf32> iq) {
    // An arbitrary IF block can begin halfway through a pixel. Keep two
    // envelope samples per pixel so both clock phases can be searched.
    constexpr int width=2080, line=2*width, guard=16;
    constexpr double tickRate=2.*4160, threshold=.72;
    double alpha=-std::expm1(-kTwoPi*1700/rate_);
    for (auto s : iq) {
        auto differential=s*std::conj(previous_); previous_=s;
        envelope_+=alpha*(carrier_*double(std::arg(differential))-envelope_);
        carrier_*=rotation_; pixelEnergy_+=std::abs(envelope_); ++pixelCount_;
        if ((pixelPhase_+=tickRate/rate_)<1) continue;
        pixelPhase_-=1; halfPixels_.push_back(float(pixelEnergy_/pixelCount_)); pixelEnergy_=0; pixelCount_=0;
    }
    const auto pixel=[&](int at) {return .5f*(halfPixels_[at]+halfPixels_[at+1]);};
    // Seven four-word sync-A cycles after four leading pixels. Require a
    // second marker half a second later before trusting a new line clock.
    constexpr int syncTicks=2*(4+28), drift=2;
    const auto correlation=[&](int start) {
        double sum=0,var=0,cross=0;
        for (int i=0;i<28;++i) {
            const double x=pixel(start+2*(4+i));
            sum+=x; var+=x*x; cross+=(i%4<2 ? 1:-1)*x;
        }
        return cross/std::sqrt(std::max(1e-14,28*var-sum*sum));
    };
    const auto stamp=advanceRf(firstClock_,sampleCount_,rate_).captureUtcNs;
    while (halfPixels_.size()>=std::size_t(aptLocked_ ? line+2*guard : 2*line+syncTicks+drift)) {
        int best=0; double score=0;
        const int stop=aptLocked_ ? 2*guard+1 : line;
        for (int start=0;start<stop;++start) {
            double corr=correlation(start);
            if (!aptLocked_ && corr>=threshold) {
                double next=0;
                for (int d=-drift;d<=drift;++d) next=std::max(next,correlation(start+line+d));
                corr=std::min(corr,next);
            }
            if (corr>score) { score=corr; best=start; }
        }
        if (score<threshold) {
            aptLocked_=false;
            halfPixels_.erase(halfPixels_.begin(),halfPixels_.begin()+stop);
            continue;
        }
        const bool reacquired = !aptLocked_;
        aptLocked_=true;
        std::array<float,width> sorted;
        for (int i=0;i<width;++i) sorted[i]=pixel(best+2*i);
        std::sort(sorted.begin(),sorted.end());
        const float lo=sorted[20], hi=std::max(lo+1e-8f,sorted[2058]);
        Bytes row(width);
        for (int i=0;i<width;++i) row[i]=std::uint8_t(std::clamp((pixel(best+2*i)-lo)/(hi-lo),0.f,1.f)*255);
        const auto rowCenterMs=stamp ? *stamp/1000000-std::llround((double(halfPixels_.size())+pixelPhase_-best-line/2)*1000/tickRate) : 0;
        {
            std::lock_guard lock(mutex_);
            if (reacquired) { rows_.clear(); aptRowTimes_.clear(); }
            // Keep up to 34 minutes of contiguous APT at two lines/s.
            if (rows_.size()==4096) { rows_.pop_front(); aptRowTimes_.pop_front(); }
            rows_.push_back(std::move(row)); aptRowTimes_.push_back(rowCenterMs); ++reading_.frames;
        }
        halfPixels_.erase(halfPixels_.begin(),halfPixels_.begin()+best+line-guard);
    }
}
} // namespace sdrx::radio
