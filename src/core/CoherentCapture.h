// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Types.h"
#include <atomic>
#include <optional>
#include <span>
#include <vector>
#include <QString>

namespace sdrx {
struct Coherence {
    int delay=0;
    double phaseDegrees=0,correlation=0,minimum=0,phaseSpread=0;
    bool locked=false;
};

// Single acquisition thread, one immutable snapshot after completion. Never
// align or interpolate synchronously with the driver. Store primary then reference.
class CoherentCapture {
public:
    static constexpr std::size_t length=65536;
    enum class State { Recording, Complete, Lost };
    CoherentCapture():iq_(length*2) {}
    void feed(std::span<const cf32> primary,std::span<const cf32> reference,
              double rate,double center,std::optional<std::int64_t> stamp);
    State state() const {return state_.load();}
    void gap();
    Coherence estimate() const;
    static Coherence estimate(std::span<const cf32> interleaved);
    QString save(const QString& path,int primary,int reference,const Coherence& result) const;
private:
    std::atomic<State> state_{State::Recording};
    std::vector<cf32> iq_;
    std::size_t filled_=0;
    double rate_=0,center_=0;
    std::optional<std::int64_t> startNs_;
};
} // namespace sdrx
