#pragma once
#include <QProcess>
#include <chrono>
#include <atomic>
#include <stop_token>

namespace sdrx::radio {
// Either an explicit EOF seals the queue and all writes must reach the child,
// or cancellation discards the queue. Keep pumping both pipes during shutdown.
class StreamEnd {
public:
    void seal() { sealed_.store(true,std::memory_order_release); }
    bool sealed() const { return sealed_.load(std::memory_order_acquire); }
    bool expired() {
        if (!sealed()) return false;
        auto now=Clock::now();
        if (deadline_==Clock::time_point{}) deadline_=now+std::chrono::seconds(4);
        return now>=deadline_;
    }
    static void cancel(QProcess& child) {
        if (child.state()!=QProcess::NotRunning) {child.kill();child.waitForFinished(500);}
    }
    static bool start(QProcess& child,std::stop_token stop) {
        if (stop.stop_requested()) return false;
        child.start();
        const auto until=Clock::now()+std::chrono::seconds(2);
        while (!stop.stop_requested() && Clock::now()<until) {
            if (child.waitForStarted(20)) return true;
            if (child.state()==QProcess::NotRunning) return false;
        }
        cancel(child);return false;
    }
private:
    using Clock=std::chrono::steady_clock;
    std::atomic<bool> sealed_{false};
    Clock::time_point deadline_{}; // worker only
};
}
