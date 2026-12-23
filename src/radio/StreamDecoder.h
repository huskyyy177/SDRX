#pragma once
#include "radio/Packet.h"
#include "dsp/Resampler.h"
#include <memory>
#include <stop_token>
#include <filesystem>

namespace sdrx::radio {
enum class StreamMode { Pocsag, Flex, P25p1, P25p2, Vdl2, Hfdl, Nxdn48, Nxdn96, TrunkP25, TrunkDmr, TrunkNxdn48, TrunkNxdn96 };
struct TrunkOptions { int rigPort=0, group=0; std::string channelMap; };
class StreamDecoder {
public:
    static bool available(StreamMode mode);
    StreamDecoder(StreamMode mode, double rate, double frequency, std::string system = {}, TrunkOptions trunk = {}, std::filesystem::path program = {});
    ~StreamDecoder();
    bool hasVoice() const;
    void finish(const Report& report, std::vector<float>& audio, std::string& status, std::stop_token stop={});
    std::uint64_t expiredFrames() const;
    void feed(std::span<const cf32> iq, const Report& report, std::vector<float>& audio, std::string& status);
private:
    struct Worker;
    void collect(const Report&,std::vector<float>&,std::string&);
    StreamMode mode_;
    double rate_;
    RationalResampler real_, imag_;
    std::vector<float> workI_, workQ_, outI_, outQ_;
    cf32 previous_{};
    std::unique_ptr<Worker> worker_;
};
}
