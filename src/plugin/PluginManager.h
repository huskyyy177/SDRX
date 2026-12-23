#pragma once

#include "plugin/PluginApi.h"
#include "plugin/PluginWorker.h"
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
    std::size_t scanIsolated(const std::filesystem::path& directory,const std::vector<std::string>& disabled={});
    void swapIsolated(PluginManager& next); // receiver stopped
    struct Entry {
        std::string file,description,state;
        unsigned capabilities=0;
        std::vector<std::string> modes;
        bool enabled=true;
    };
    const std::vector<Entry>& inventory() const {return inventory_;}
    const std::string& scanError() const {return scanError_;}
    struct Mode { std::string id; double bandwidth; };
    std::vector<Mode> modes() const;
    bool faulted() const {return faulted_;} // isolated helper only
    bool hasIfProcessors() const { return hasIf_; } // Fixed between scans.
    bool processDsp(const sdrx_channel_block& block,float* iq,float* mono,bool filters=true);
    bool processAudio(float* samples, std::size_t frames, bool skipDemoAgc = false);
    void reset();
    void resetAudio();
    void resetChannel(int id);
    void processChannel(const sdrx_channel_block& block);
    std::string decoderText(int id) const;

    const std::vector<PluginInfo>& plugins() const { return infos_; }
    std::size_t processorCount() const { return processors_.size(); }
    std::string summary() const;
    std::vector<PluginHealth> health() const;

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
    std::vector<std::unique_ptr<PluginWorker>> workers_,observers_;
    std::vector<std::string> failedLoads_;
    std::vector<Entry> inventory_;
    std::string scanError_;
    bool isolated_=false,faulted_=false;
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
