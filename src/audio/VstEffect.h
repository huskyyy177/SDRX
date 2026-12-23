#pragma once
#include <QVariantList>
#include "plugin/PluginWorker.h"
#include <atomic>
#include <filesystem>
#include <memory>
#include <span>

namespace sdrx {
class VstEffect {
public:
    // Load/unload and controller access run on the UI thread. One DSP worker calls process().
    static std::shared_ptr<VstEffect> load(const std::filesystem::path& path, QString& error);
    ~VstEffect();
    QString name() const;
    QVariantList parameters() const;
    bool setParameter(int index,double value);
    bool process(std::span<float> stereo);
    PluginHealth health() const;
    void discontinuity();
    void setBypassed(bool value) { bypassed_.store(value); }
    bool bypassed() const { return bypassed_.load(); }
private:
    friend class PluginWorker;
    static std::shared_ptr<VstEffect> loadLocal(const std::filesystem::path& path,QString& error);
    VstEffect();
    struct State;
    std::unique_ptr<State> state_;
    std::atomic<bool> bypassed_{false};
};
}
