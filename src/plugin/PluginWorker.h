#pragma once
#include "plugin/PluginApi.h"
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>
#include <utility>
#include <QString>
#include <QVariantList>

namespace sdrx {
struct PluginHealth {
    std::string name;
    std::uint64_t calls=0,timeouts=0,bypassed=0,dropped=0,faults=0;
    double lastMs=0,peakMs=0;
    bool alive=false;
};
class PluginWorker {
public:
    PluginWorker();
    ~PluginWorker();
    bool start(const QString& path,bool vst=false);
    std::vector<std::pair<std::string,double>> modes;
    bool dsp(const sdrx_channel_block& block,float* iq,float* mono);
    bool audio(float* samples,std::size_t count,bool skipDemo);
    void startObserver();
    void observe(const sdrx_channel_block& block);
    std::string decoderText(int id) const;
    void reset(int channel); // -2 all, -1 audio
    bool alive() const;
    PluginHealth health() const;
    std::string summary;
    unsigned capabilities=0,pluginCount=0;
    QVariantList parameters;
    bool vstAudio(std::span<float> stereo,std::span<const double> updates);
    static int serve(const QString& path,const QString& mapping,const QString& parent);
private:
    bool prepare();
    bool exchange(unsigned op,unsigned timeoutMs);
    std::string channel(const sdrx_channel_block& block);
    struct State;
    struct Observer;
    std::unique_ptr<State> s_;
    std::unique_ptr<Observer> observer_;
};
}
