#pragma once
#include "plugin/PluginApi.h"
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <utility>
#include <QString>

namespace sdrx {
class PluginWorker {
public:
    PluginWorker();
    ~PluginWorker();
    bool start(const QString& directory);
    std::vector<std::pair<std::string,double>> modes;
    bool dsp(const sdrx_channel_block& block,float* iq,float* mono);
    bool audio(float* samples, std::size_t count, bool skipDemo);
    std::string channel(const sdrx_channel_block& block);
    void reset(int channel); // -2 all, -1 audio
    bool alive() const;
    std::string summary;
    unsigned capabilities = 0, pluginCount = 0;
    static int serve(const QString& directory, const QString& mapping, const QString& parent);
private:
    bool exchange(unsigned op, unsigned timeoutMs);
    struct State;
    std::unique_ptr<State> s_;
};
}
