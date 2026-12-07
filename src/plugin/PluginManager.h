#pragma once

#include "plugin/PluginApi.h"
#include "core/Vfo.h"
#include <array>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace sdrx {

class PluginWorker;
struct PluginInfo {
    std::string id;
    std::string name;
    std::string version;
    std::string author;
    std::string path;
    std::uint32_t capabilities = 0;
    std::vector<std::string> processors;
};

class PluginManager {
public:
    PluginManager();
    ~PluginManager();

    PluginManager(const PluginManager&) = delete;
    PluginManager& operator=(const PluginManager&) = delete;

    std::size_t scan(const std::filesystem::path& directory);
    std::size_t scanIsolated(const std::filesystem::path& directory);
    struct Mode { std::string id; double bandwidth; };
    std::vector<Mode> modes() const;
    bool hasIfProcessors() const { return hasIf_; } // Fixed between scans.
    bool processDsp(const sdrx_channel_block& block,float* iq,float* mono);
    bool processAudio(float* samples, std::size_t frames, bool skipDemoAgc = false);
    void reset();
    void resetAudio();
    void resetChannel(int id);
    void processChannel(const sdrx_channel_block& block);
    std::string decoderText(int id) const;

    const std::vector<PluginInfo>& plugins() const { return infos_; }
    std::size_t processorCount() const { return processors_.size(); }
    std::string summary() const;

private:
    struct Library {
        void* handle = nullptr;
        std::filesystem::path path;
    };

    struct Processor {
        const sdrx_audio_processor_desc* desc = nullptr;
        void* instance = nullptr;
        bool isDemoAgc = false;
        bool needsReset = false;
        std::string name;
        bool failed = false;
    };

    struct Decoder {
        const sdrx_channel_decoder_desc* desc{};
        std::array<void*, kMaxVfos> instances{};
        std::array<bool, kMaxVfos> failed{};
        std::array<std::string, kMaxVfos> text;
    };
    std::unique_ptr<PluginWorker> worker_;
    std::array<std::string, kMaxVfos> workerText_;
    std::vector<Decoder> decoders_;
    struct Stage {
        const sdrx_channel_dsp_desc* desc;
        std::string id;
        bool filter;
        std::array<void*,kMaxVfos> state{};
    };
    std::vector<Stage> stages_;
    std::vector<Mode> modes_;
    bool hasIf_=false;
    void clearDecoderChannel(int id);
    void unloadAll();

    std::vector<Library> libraries_;
    std::vector<Processor> processors_;
    std::vector<PluginInfo> infos_;
    sdrx_host_api hostApi_{};
    mutable std::mutex mutex_;
};

} // namespace sdrx
