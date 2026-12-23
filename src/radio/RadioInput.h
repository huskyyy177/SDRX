#pragma once
#include "core/SampleSource.h"
#include "core/IqQueue.h"
#include <span>
#include <functional>
#include <memory>
class QThread;
namespace sdrx::radio {
struct InputSettings { std::string host="127.0.0.1"; int port=7355, rate=240000; };
enum class Input { Udp, Kiwi, Remote };
class RadioInput final : public ISampleSource {
public:
    RadioInput(Input kind,InputSettings settings,double hz,bool paceReads=true);
    ~RadioInput() override;
    const SourceInfo& info() const override { return initial_; }
    SourceInfo streamInfo() const override;
    double streamSampleRate() const override {return rate_.load();}
    double lastReadCenterFrequency() const override { return readCenter_.load(); }
    bool setCenterFrequency(double hz) override;
    bool start(std::string* error) override;
    void requestStop() override {stop_=true; pacer_.cancel();}
    void stop() override;
    std::ptrdiff_t read(cf32* output,std::size_t count) override;
    bool ready() const override {return ready_;}
    std::string lastError() const override;
    InputLoss inputLoss() const override { std::lock_guard lock(mutex_); return losses_; }
    std::optional<SampleGap> lastReadGap() const override { return lastGap_; }
    std::uint64_t droppedSamples() const override {return dropped_;}
private:
    void receiveUdp();
    void receiveKiwi();
    void resetQueueLocked();
    void publishLocked(std::span<const cf32> iq);
    InputLoss losses_;
    SampleGap lastGap_,queuedGap_;
    const bool paceReads_;
    Input kind_; InputSettings settings_; SourceInfo initial_;
    mutable std::mutex mutex_; std::string error_;
    IqQueue queue_{1<<18};
    SourcePacer pacer_;
    std::vector<cf32> interpolation_;
    bool primed_ = false;
    double cursor_ = 0, clockRatio_ = 1;
    std::unique_ptr<QThread> worker_;
    std::atomic<double> rate_, center_, readCenter_;
    std::atomic<bool> stop_{false},ready_{false},failed_{false};
    std::atomic<std::uint64_t> dropped_{0};
};
}
