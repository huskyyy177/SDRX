#pragma once
#include "radio/Aircraft.h"
#include "radio/AngelVoice.h"
#include "radio/AcarsReceiver.h"
#include "radio/DroneBurstMeter.h"
#include "radio/GeoReceivers.h"
#include "radio/ChirpModem.h"
#include "radio/BroadcastReceiver.h"
#include "radio/Ft8Receiver.h"
#include "radio/DvbTransport.h"
#include "radio/Terrestrial.h"
#include "radio/Observatory.h"
#include "radio/StreamDecoder.h"
#include "radio/P25Control.h"
#include "radio/RadioClock.h"
#include "radio/Narrowband.h"
#include "radio/AnalogTelevision.h"
#include "radio/FreeDv.h"
#include "radio/DigitalVoice.h"
#include "radio/M17Modem.h"
#include "core/WavRecorder.h"
#include <deque>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>

namespace sdrx::radio {
enum class RxKind { Rtty, Packet, Ais, Aircraft, Apt, File, Afc, M17, Dv1600, Dv700, Dmr, DStar, Dpmr, Ysf, Nxdn48, Nxdn96, DscHf, DscVhf, Rs41, Vor, Lora, Dab, Ft8, Atv625, Atv525, Drm, DvbS, DvbT, DvbT2, DvbS2, Hydrogen, Solar, Sid, Psk31, Ils, Wefax, Dcf77, Tdf, Wwvb, Jjy, Msf, Acars, Pocsag, Flex, P25p1, P25p2, Vdl2, Hfdl, Navtex, Angel61, DroneBurst, P25cc, Trunk };
struct RxModule { RxKind kind; const char* id; const char* label; double bandwidth; double minimumRate; };
inline constexpr RxModule rxModules[] = {
    {RxKind::Rtty,"rtty","RTTY · ITA2",1200,24000}, {RxKind::Packet,"ax25","AX.25 / APRS · Bell 202",12500,24000},
    {RxKind::Ais,"ais","AIS · 9 600 Bd",24000,48000}, {RxKind::Aircraft,"adsb","ADS-B · 1090ES",1600000,2000000},
    {RxKind::Dv1600,"dv1600","FreeDV 1600",6500,24000},{RxKind::Dv700,"dv700","FreeDV 700D",6500,24000},
    {RxKind::Angel61,"angel61","Angel61 · WB Opus 18.4k",13000,48000},
    {RxKind::M17,"m17","M17 · Codec2 3200",12500,24000},
    {RxKind::Dmr,"dmr","DMR / MOTOTRBO",12500,24000},{RxKind::DStar,"dstar","D-Star",12500,24000},
    {RxKind::Dpmr,"dpmr","dPMR",6250,24000},{RxKind::Ysf,"ysf","Yaesu System Fusion",12500,24000},
    {RxKind::Nxdn48,"nxdn48","NXDN · 4 800 bit/s",6250,24000},{RxKind::Nxdn96,"nxdn96","NXDN · 9 600 bit/s",12500,24000},
    {RxKind::DscHf,"dsc_hf","DSC · MF/HF 100 Bd",1000,12000}, {RxKind::DscVhf,"dsc_vhf","DSC · VHF 1200 Bd",16000,24000},
    {RxKind::Atv625,"atv625","ATV · 625/50 亮度",1500000,2000000},{RxKind::Atv525,"atv525","ATV · 525/59.94 亮度",1500000,2000000},
    {RxKind::Navtex,"navtex","NAVTEX · SITOR-B 100 Bd",650,8000},
    {RxKind::Pocsag,"pocsag","POCSAG · 512/1200/2400 Bd",16000,24000}, {RxKind::Flex,"flex","FLEX · 寻呼",18000,24000},
    {RxKind::P25p1,"p25p1","P25 · Phase 1",12500,24000},{RxKind::P25p2,"p25p2","P25 · Phase 2",12500,24000},
    {RxKind::Vdl2,"vdl2","VDL Mode 2 · AVLC",24000,48000},{RxKind::Hfdl,"hfdl","HFDL · 航空短波数据",5500,12000},
    {RxKind::DroneBurst,"droneburst","DJI DroneID · 机体识别与定位",9600000,10000000},
    {RxKind::Acars,"acars","ACARS · VHF MSK 2400",12500,24000},
    {RxKind::Psk31,"psk31","PSK31 · BPSK / Varicode",200,12000},
    {RxKind::Ils,"ils","ILS · 90/150 Hz 调制度",8000,12000},
    {RxKind::Wefax,"wefax","WEFAX · IOC 576 / 120 LPM",2200,12000},
    {RxKind::Dcf77,"dcf77","DCF77 · 德国授时",400,1000}, {RxKind::Tdf,"tdf","TDF / ALS162 · 法国授时",400,1000},
    {RxKind::Wwvb,"wwvb","WWVB · 美国授时",400,1000}, {RxKind::Jjy,"jjy","JJY · 日本授时",400,1000},
    {RxKind::Msf,"msf","MSF · 英国授时",400,1000},
    {RxKind::Ft8,"ft8","FT8 · USB 数据",6200,12000},
    {RxKind::DvbT,"dvbt","DVB-T · 地面电视",6000000,7500000},
    {RxKind::DvbT2,"dvbt2","DVB-T2 · 地面电视",1712000,2140000},
    {RxKind::Hydrogen,"hline","射电天文 · 氢线频谱",0,24000},{RxKind::Solar,"solar","太阳射电 · 连续谱功率",0,1000},
    {RxKind::Sid,"sid","SID · 授时/长波信标功率",0,1000},
    {RxKind::DvbS2,"dvbs2","DATV · DVB-S2",350000,500000},
    {RxKind::DvbS,"dvbs","DATV · DVB-S QPSK 1/2",350000,500000},
    {RxKind::Drm,"drm","DRM30 · 数字广播",22000,32000},
    {RxKind::Dab,"dab","DAB / DAB+ · Mode I",1580000,2000000},
    {RxKind::Lora,"lora","LoRa · SF7–12",145000,192000},
    {RxKind::Rs41,"rs41","RS41 · 探空定位",14000,24000}, {RxKind::Vor,"vor","VOR · 径向方位",28000,48000},
    {RxKind::Apt,"apt","APT · 气象图像",40000,64000}, {RxKind::File,"file","File Sink · 信道 I/Q",0,1000},
    {RxKind::Afc,"afc","AFC · 窄带载波跟踪",0,1000},
    {RxKind::P25cc,"p25cc","P25 · FDMA 控制信道",12500,24000}
};
bool rxAvailable(RxKind kind);
struct GeoFix { double latitude, longitude; std::optional<double> altitudeFt; };
struct MapTarget : Message {
    std::int64_t receivedMs = 0;
    double dbfs=-180;
    std::deque<GeoFix> trail;
};
struct HeardFt8 {
    std::string text;
    double hz;
    std::int64_t decodedUtcMs;
    std::optional<std::int64_t> captureUtcMs,deviceTimeNs;
    std::int64_t relativeMs=0;
    bool estimated=false;
};
struct RxReading {
    std::uint64_t grantSequence=0,expiredSpeechFrames=0;
    double speechDelayMs=0;
    std::optional<std::int64_t> captureUtcMs,deviceTimeNs;
    bool estimatedUtc=false;
    std::deque<HeardFt8> heard;
    std::string text, status;
    std::uint64_t frames = 0, samples = 0, pulseTrains = 0;
    std::optional<std::uint64_t> rejected;
    double frequency = 0, rate = 0, offset = 0, power = -180;
    std::vector<MapTarget> targets;
};
struct VorSite { std::string name; double lat, lon, declination; };
class NativeChannel {
public:
    NativeChannel(RxKind kind, double baud = 45.45, double shift = 170, bool reverse = false, std::filesystem::path file = {}, std::optional<VorSite> site = {}, std::string service = {}, int symbols=250000, int tvWidthKhz=8000, double integrateSeconds=5);
    void feed(std::span<const cf32> iq, double rate, double frequency, double bandwidth, const RfBlockState& clock={});
    void finish(std::stop_token stop={});
    void cancel();
    // Only the owning DSP worker transitions a decoder to the failed state.
    void fail(std::string reason);
    bool failed() const { return failed_; }
    GrantBatch grantsAfter(std::uint64_t cursor) const { std::lock_guard lock(mutex_);return grants_.after(cursor); }
    bool renderSpeech(std::vector<float>& stereo); // DSP worker
    void followDoppler(bool enabled) { doppler_=enabled; }
    bool tracksStep(double before,double after,double bandwidth) const;
    void setChirp(ChirpSettings settings) { chirp_=settings; } // before mounting
    void setSurfaceReference(double lat,double lon) { surfaceReference_={{lat,lon}}; }
    void configureTrunk(StreamMode mode,TrunkOptions options) { trunkMode_=mode; trunk_=std::move(options); } // before mounting
    void discontinuity(); // DSP worker, or after it has joined
    struct Event {
        Message message;
        std::int64_t utcMs;
        double hz, dbfs;
        bool estimated;
        std::optional<std::int64_t> playbackNs;
    };
    std::deque<Event> takeEvents(std::uint64_t& missed) {
        std::lock_guard lock(mutex_);
        missed+=missed_; missed_=0;
        std::deque<Event> out;
        out.swap(events_);
        return out;
    }
    RxReading reading() const;
    const std::filesystem::path& outputPath() const { return path_; }
    Bytes image(int& rows, int* width=nullptr, std::int64_t* firstLineMs=nullptr) const;
    const RxKind kind;
private:
    void record(Message message);
    void apt(std::span<const cf32> iq);
    void resetFormat();
    mutable std::mutex mutex_;
    RxReading reading_;
    std::deque<Event> events_;
    std::map<std::string,TrafficInfo> vessels_;
    std::uint64_t missed_=0;
    std::atomic_bool doppler_=false;
    RfBlockState eventClock_;
    double eventPower_=-180;
    GrantQueue grants_;
    RfBlockState firstClock_;
    std::uint64_t sampleCount_=0,expiredSpeechFrames_=0;
    bool finished_=false;
    std::atomic_bool failed_=false;
    void updateSpeechStats();
    std::deque<Bytes> rows_;
    std::deque<std::int64_t> aptRowTimes_;
    std::vector<float> halfPixels_;
    bool aptLocked_ = false, fileClosed_ = false;
    cf32 previous_{};
    std::complex<double> carrier_{1,0}, rotation_{1,0}, envelope_{};
    double pixelPhase_ = 0, pixelEnergy_ = 0;
    unsigned pixelCount_ = 0;
    const double baud_, shift_;
    const bool reverse_;
    const std::filesystem::path path_;
    double rate_ = 0, frequency_ = 0, width_ = 0;
    std::unique_ptr<AngelVoice> angel_;
    std::unique_ptr<M17Modem> m17_;
    std::unique_ptr<DigitalVoice> digital_;
    std::unique_ptr<FreeDv> dv_; std::vector<float> speech_; std::deque<float> speechQueue_; bool voiceReady_=false;
    std::unique_ptr<FskReceiver> fsk_;
    std::unique_ptr<StreamDecoder> stream_;
    StreamMode trunkMode_=StreamMode::TrunkP25;
    TrunkOptions trunk_;
    std::unique_ptr<P25Control> p25_;
    std::unique_ptr<AcarsReceiver> acars_;
    std::unique_ptr<DroneBurstMeter> droneBursts_;
    std::uint64_t droneBurstCount_=0;
    ChirpSettings chirp_;
    std::optional<std::pair<double,double>> surfaceReference_;
    std::unique_ptr<AircraftReceiver> aircraft_;
    std::unique_ptr<SondeReceiver> sonde_;
    std::unique_ptr<VorReceiver> vor_;
    std::unique_ptr<ChirpReader> lora_;
    const std::optional<VorSite> site_;
    const std::string service_;
    const int symbols_, tvWidthKhz_;
    const double integrateSeconds_;
    std::unique_ptr<RadioClock> clock_;
    std::unique_ptr<Psk31Receiver> psk31_;
    std::unique_ptr<IlsReceiver> ils_;
    std::unique_ptr<WeatherFax> weatherFax_;
    std::unique_ptr<Observatory> observatory_;
    std::unique_ptr<TerrestrialReceiver> terrestrial_;
    std::unique_ptr<DvbTransport> video_;
    std::unique_ptr<AtvReader> atv_;
    Bytes tvPicture_;
    std::unique_ptr<BroadcastReceiver> broadcast_;
    std::unique_ptr<Ft8Receiver> ft8_;
    std::unique_ptr<WavRecorder> recorder_;
};
} // namespace sdrx::radio
