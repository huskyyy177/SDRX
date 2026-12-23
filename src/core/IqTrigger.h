// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/SampleEvents.h"
#include <atomic>
#include <memory>
#include <span>
#include <vector>
#include <QString>

namespace sdrx {
struct TriggerOptions {
    enum class Track { AmplitudeDb, PhaseDegrees, FrequencyHz };
    enum class Edge { Rising, Falling, Level };
    Track track{};
    Edge edge{};
    double threshold=-20;
    int widthUs=0,holdMs=1000;
    bool single=true;
};
struct TriggerClip {
    TriggerOptions options;
    RfBlockState first;
    double rate=0;
    std::uint64_t number=0,absolute=0;
    std::size_t start=0,marker=0;
    std::vector<cf32> iq;
    cf32 at(std::size_t i) const { return iq[(start+i)%iq.size()]; }
    QString save(const QString& path,const std::atomic_bool& cancel) const;
};

// Exactly one producer. The writer fills the rolling pre/post buffer in
// place. Pinned captures are immutable, including during asynchronous export.
class IqTrigger {
public:
    IqTrigger(double rate, TriggerOptions options);
    void push(std::span<const cf32> input,double rate,const RfBlockState& rf);
    std::shared_ptr<const TriggerClip> clip() const {return latest_.load();}
    bool armed() const {return armed_.load();}
    unsigned resets() const {return resets_.load();}
    unsigned missed() const {return missed_.load();}
private:
    void restart(const RfBlockState& rf);
    bool acquire();
    double rate_,threshold_;
    TriggerOptions options_;
    std::size_t pre_,post_,width_,hold_,written_=0;
    std::uint64_t next_=0,eligible_=0,count_=0;
    std::optional<std::uint64_t> candidate_;
    RfBlockState anchor_;
    cf32 previous_{};
    bool positive_=false,triggered_=false;
    std::vector<std::shared_ptr<TriggerClip>> pool_;
    TriggerClip* current_=nullptr;
    std::atomic<std::shared_ptr<const TriggerClip>> latest_;
    std::atomic_bool armed_{true};
    std::atomic_uint resets_{0},missed_{0};
};
} // namespace sdrx
