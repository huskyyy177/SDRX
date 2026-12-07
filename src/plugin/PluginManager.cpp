#include "plugin/PluginManager.h"
#include "plugin/PluginWorker.h"

#include "log/Metrics.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <exception>
#include <cmath>
#include <string>
#include <string_view>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace sdrx {
namespace {

void* loadPluginLibrary(const std::filesystem::path& path) {
#if defined(_WIN32)
    HMODULE module = LoadLibraryExW(path.wstring().c_str(), nullptr,
                                    LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (module == nullptr) {
        module = LoadLibraryW(path.wstring().c_str());
    }
    return module;
#else
    return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
}

void freePluginLibrary(void* handle) {
#if defined(_WIN32)
    if (handle != nullptr) {
        FreeLibrary(static_cast<HMODULE>(handle));
    }
#else
    if (handle != nullptr) {
        dlclose(handle);
    }
#endif
}

void* findPluginSymbol(void* handle, const char* name) {
#if defined(_WIN32)
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(handle), name));
#else
    return dlsym(handle, name);
#endif
}

void hostLog(int level, const char* tag, const char* message) {
    const int clamped = std::clamp(level, 0, 5);
    spdlog::log(static_cast<spdlog::level::level_enum>(clamped), "[plugin:{}] {}", tag != nullptr ? tag : "?",
                message != nullptr ? message : "");
}

void hostMetricSet(const char* name, double value) {
    if (name != nullptr) {
        metricSet(std::string("plugin.") + name, value);
    }
}

void hostMetricAdd(const char* name, double value) {
    if (name != nullptr) {
        metricAdd(std::string("plugin.") + name, value);
    }
}

double hostMetricGet(const char* name) {
    return name != nullptr ? metricGet(std::string("plugin.") + name) : 0.0;
}

std::string safeString(const char* value, const char* fallback) {
    return (value != nullptr && *value != '\0') ? value : fallback;
}

} // namespace

PluginManager::PluginManager() {
    hostApi_.size = static_cast<std::uint32_t>(sizeof(sdrx_host_api));
    hostApi_.abi_version = SDRX_PLUGIN_ABI_VERSION;
    hostApi_.log = &hostLog;
    hostApi_.metric_set = &hostMetricSet;
    hostApi_.metric_add = &hostMetricAdd;
    hostApi_.metric_get = &hostMetricGet;
}

PluginManager::~PluginManager() {
    unloadAll();
}

std::size_t PluginManager::scanIsolated(const std::filesystem::path& directory) {
#ifdef _WIN32
    std::lock_guard lock(mutex_);
    unloadAll();
    worker_ = std::make_unique<PluginWorker>();
    if (!worker_->start(QString::fromStdWString(directory.wstring()))) {
        spdlog::warn("Plugin helper unavailable"); return 0;
    }
    hasIf_=(worker_->capabilities & SDRX_CAP_IF_PROCESSOR)!=0;
    for (const auto& item:worker_->modes) modes_.push_back({item.first,item.second});
    return worker_->pluginCount;
#else
    return scan(directory);
#endif
}
std::size_t PluginManager::scan(const std::filesystem::path& directory) {
    std::lock_guard lock(mutex_);
    unloadAll();

    std::error_code error;
    std::vector<std::filesystem::path> candidates;
    for (std::filesystem::directory_iterator it(directory, error), end; it != end; it.increment(error)) {
        if (error) {
            break;
        }
        const auto& path = it->path();
        if (path.extension() == ".dll" || path.extension() == ".so" || path.extension() == ".dylib") {
            candidates.push_back(path);
        }
    }
    std::sort(candidates.begin(), candidates.end());

    for (const auto& path : candidates) {
        void* handle = loadPluginLibrary(path);
        if (handle == nullptr) {
            spdlog::warn("Plugin load failed: {}", path.string());
            continue;
        }

        auto entry = reinterpret_cast<sdrx_plugin_entry_fn>(findPluginSymbol(handle, "sdrx_plugin_entry"));
        if (entry == nullptr) {
            spdlog::warn("Plugin has no sdrx_plugin_entry: {}", path.string());
            freePluginLibrary(handle);
            continue;
        }

        const sdrx_plugin_desc* desc = nullptr;
        try {
            desc = entry(SDRX_PLUGIN_ABI_VERSION, &hostApi_);
        } catch (const std::exception& exception) {
            spdlog::warn("Plugin entry threw: {} ({})", path.string(), exception.what());
        } catch (...) {
            spdlog::warn("Plugin entry threw an unknown exception: {}", path.string());
        }

        const bool valid = desc != nullptr && desc->size >= sizeof(sdrx_plugin_desc)
                           && desc->abi_version == SDRX_PLUGIN_ABI_VERSION
                           && desc->min_host_abi <= SDRX_PLUGIN_ABI_VERSION
                           && desc->max_host_abi >= SDRX_PLUGIN_ABI_VERSION
                           && (desc->capabilities & (SDRX_CAP_AUDIO_PROCESSOR | SDRX_CAP_CHANNEL_DECODER | SDRX_CAP_DEMODULATOR | SDRX_CAP_IF_PROCESSOR)) != 0 && desc->vtable != nullptr
                           && desc->vtable->size >= offsetof(sdrx_plugin_vtable, channel_decoder);
        if (!valid) {
            spdlog::warn("Plugin rejected by capability/ABI negotiation: {}", path.string());
            freePluginLibrary(handle);
            continue;
        }

        PluginInfo info;
        info.id = safeString(desc->id, path.stem().string().c_str());
        info.name = safeString(desc->name, info.id.c_str());
        info.version = safeString(desc->version, "0.0.0");
        info.author = safeString(desc->author, "");
        info.path = path.string();
        info.capabilities = desc->capabilities;

        std::uint32_t declaredCount = 0;
        try {
            declaredCount = (desc->capabilities & SDRX_CAP_AUDIO_PROCESSOR) && desc->vtable->audio_processor_count != nullptr
                ? desc->vtable->audio_processor_count() : 0;
        } catch (...) {
            spdlog::warn("Plugin processor enumeration threw: {}", info.id);
            freePluginLibrary(handle);
            continue;
        }
        const std::uint32_t count = std::min<std::uint32_t>(declaredCount, 256);
        for (std::uint32_t i = 0; i < count; ++i) {
            if (desc->vtable->audio_processor_at == nullptr) {
                break;
            }
            const sdrx_audio_processor_desc* processor = nullptr;
            try { processor = desc->vtable->audio_processor_at(i); }
            catch (...) { spdlog::warn("Plugin processor descriptor threw: {}", info.id); continue; }
            if (processor == nullptr || processor->size < sizeof(sdrx_audio_processor_desc)
                || processor->create == nullptr || processor->process == nullptr) {
                continue;
            }

            void* instance = nullptr;
            try {
                instance = processor->create(&hostApi_, nullptr);
            } catch (const std::exception& exception) {
                spdlog::warn("Plugin processor create threw: {} ({})", info.id, exception.what());
            } catch (...) {
                spdlog::warn("Plugin processor create threw: {}", info.id);
            }
            if (instance == nullptr) {
                continue;
            }

            Processor loaded;
            loaded.desc = processor;
            loaded.instance = instance;
            const std::string fallbackName = safeString(processor->id, "processor");
            loaded.isDemoAgc = info.id == "demo.core" && fallbackName == "demo.agc";
            loaded.name = safeString(processor->display_name, fallbackName.c_str());
            processors_.push_back(loaded);
            info.processors.push_back(loaded.name);
        }

        if ((desc->capabilities & SDRX_CAP_CHANNEL_DECODER) && desc->vtable->size >= offsetof(sdrx_plugin_vtable,channel_dsp)
                && desc->vtable->channel_decoder) {
            try {
                const auto* decoder = desc->vtable->channel_decoder();
                if (decoder && decoder->size >= sizeof(sdrx_channel_decoder_desc) && decoder->create && decoder->destroy && decoder->process) {
                    decoders_.emplace_back().desc = decoder;
                    info.processors.push_back(safeString(decoder->name, "IQ decoder"));
                }
            } catch (...) { spdlog::warn("Plugin decoder descriptor threw: {}", info.id); }
        }
        if ((desc->capabilities & (SDRX_CAP_DEMODULATOR|SDRX_CAP_IF_PROCESSOR)) && desc->vtable->size>=sizeof(sdrx_plugin_vtable) && desc->vtable->channel_dsp) {
            const auto* stage=desc->vtable->channel_dsp();
            if (stage && stage->size>=sizeof(sdrx_channel_dsp_desc) && stage->create && stage->destroy) {
                const bool filter=(desc->capabilities & SDRX_CAP_IF_PROCESSOR) && stage->process_if;
                std::string id=stage->mode_id ? stage->mode_id : "";
                if (!(desc->capabilities & SDRX_CAP_DEMODULATOR) || !stage->demodulate || !id.starts_with("X-") || id.size()<3 || id.size()>15 ||
                    id.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789",2)!=id.npos || !(stage->bandwidth_hz>=100 && stage->bandwidth_hz<=1e7) || modes_.size()>=32 ||
                    std::any_of(modes_.begin(),modes_.end(),[&](const Mode& m){return m.id==id;})) id.clear();
                if (!id.empty()) { modes_.push_back({id,stage->bandwidth_hz}); info.processors.push_back(id); }
                if (filter || !id.empty()) stages_.push_back({stage,id,filter});
                hasIf_|=filter;
            }
        }
        infos_.push_back(info);
        libraries_.push_back(Library{handle, path});
        spdlog::info("Loaded plugin {} {} ({} processor(s))", info.name, info.version,
                     info.processors.size());
    }

    metricSet("plugin.count", static_cast<double>(infos_.size()));
    metricSet("plugin.processors", static_cast<double>(processors_.size()));
    return infos_.size();
}

bool PluginManager::processAudio(float* samples, std::size_t frames, bool skipDemoAgc) {
    if (samples == nullptr || frames == 0) return false;
    bool processed = false;
    std::lock_guard lock(mutex_);
    if (worker_) return worker_->audio(samples, frames, skipDemoAgc);
    for (Processor& processor : processors_) {
        if (processor.failed || processor.instance == nullptr || processor.desc == nullptr || processor.desc->process == nullptr) {
            continue;
        }
        if (skipDemoAgc && processor.isDemoAgc) {
            processor.needsReset = true;
            continue;
        }
        try {
            if (processor.needsReset && processor.desc->reset) processor.desc->reset(processor.instance);
            processor.needsReset = false;
            processed = true;
            processor.desc->process(processor.instance, samples, static_cast<std::uint32_t>(frames));
        } catch (...) {
            spdlog::warn("Plugin audio processor threw: {}", processor.name);
            processor.failed = true;
        }
    }
    return processed;
}

std::vector<PluginManager::Mode> PluginManager::modes() const { return modes_; }
bool PluginManager::processDsp(const sdrx_channel_block& block,float* iq,float* mono) {
    if (!block.frame_count || block.channel_id>=kMaxVfos || !iq) return false;
    std::lock_guard lock(mutex_);
    if (worker_) return worker_->dsp(block,iq,mono);
    auto invoke=[&](Stage& stage,bool demod){
        auto& state=stage.state[block.channel_id];
        if (!state) state=stage.desc->create(&hostApi_);
        if (!state) return false;
        if (demod) stage.desc->demodulate(state,&block,mono);
        else stage.desc->process_if(state,&block,iq);
        return true;
    };
    for (auto& stage:stages_) if (stage.filter) invoke(stage,false);
    if (mono && block.mode) for (auto& stage:stages_) if (stage.id==block.mode) return invoke(stage,true);
    return false;
}
void PluginManager::clearDecoderChannel(int id) {
    for (auto& stage:stages_) if (auto& instance=stage.state[id]) { stage.desc->destroy(instance); instance=nullptr; }
    for (auto& decoder : decoders_) {
        if (decoder.instances[id]) {
            try { decoder.desc->destroy(decoder.instances[id]); }
            catch (...) { spdlog::warn("Plugin decoder destroy threw"); }
            decoder.instances[id] = nullptr;
        }
        decoder.text[id].clear();
        decoder.failed[id] = false;
    }
}
void PluginManager::resetChannel(int id) {
    if (!validVfo(id)) return;
    std::lock_guard lock(mutex_);
    if (worker_) { worker_->reset(id); workerText_[id].clear(); return; }
    clearDecoderChannel(id);
}
void PluginManager::processChannel(const sdrx_channel_block& block) {
    if (block.channel_id >= kMaxVfos || !block.frame_count || !block.interleaved_iq) return;
    const auto id = block.channel_id;
    std::lock_guard lock(mutex_);
    if (worker_) { workerText_[id] = worker_->channel(block); return; }
    for (auto& decoder : decoders_) {
        if (decoder.failed[id] || (decoder.desc->mode && std::string_view(decoder.desc->mode) != block.mode)) continue;
        try {
            auto& instance = decoder.instances[id];
            if (!instance) instance = decoder.desc->create(&hostApi_);
            if (!instance) { decoder.failed[id] = true; continue; }
            char text[512]{};
            if (decoder.desc->process(instance, &block, text, sizeof(text))) {
                text[sizeof(text)-1] = 0;
                decoder.text[id] = text;
            }
        } catch (...) { decoder.failed[id] = true; spdlog::warn("Plugin decoder failed on VFO {}", vfoName(id)); }
    }
}
std::string PluginManager::decoderText(int id) const {
    std::lock_guard lock(mutex_);
    if (worker_) return validVfo(id) && worker_->alive() ? workerText_[id] : std::string{};
    std::string result;
    if (validVfo(id)) for (const auto& decoder : decoders_) if (!decoder.text[id].empty()) {
        if (!result.empty()) result += '\n';
        result += decoder.text[id];
    }
    return result;
}
void PluginManager::reset() {
    { std::lock_guard lock(mutex_); if (worker_) { worker_->reset(-2); workerText_ = {}; return; } }
    resetAudio();
    std::lock_guard lock(mutex_);
    for (int id = 0; id < kMaxVfos; ++id) clearDecoderChannel(id);
}
void PluginManager::resetAudio() {
    std::lock_guard lock(mutex_);
    if (worker_) { worker_->reset(-1); return; }
    for (Processor& processor : processors_) {
        processor.failed = false;
        processor.needsReset = false;
        if (processor.instance != nullptr && processor.desc != nullptr && processor.desc->reset != nullptr) {
            try {
                processor.desc->reset(processor.instance);
            } catch (...) {
                spdlog::warn("Plugin reset threw: {}", processor.name);
            }
        }
    }
}

std::string PluginManager::summary() const {
    std::lock_guard lock(mutex_);
    if (worker_) return worker_->alive() ? worker_->summary : "插件辅助进程已退出，处理已旁路";
    std::string result;
    for (const PluginInfo& info : infos_) {
        if (!result.empty()) {
            result += '\n';
        }
        result += info.name + " " + info.version + " [" + info.id + "]";
        for (const std::string& processor : info.processors) {
            result += "\n  · " + processor;
        }
    }
    return result.empty() ? "未加载插件" : result;
}

void PluginManager::unloadAll() {
    worker_.reset(); workerText_ = {};
    for (int id = 0; id < kMaxVfos; ++id) clearDecoderChannel(id);
    decoders_.clear(); stages_.clear(); modes_.clear(); hasIf_=false;
    for (Processor& processor : processors_) {
        if (processor.instance != nullptr && processor.desc != nullptr && processor.desc->destroy != nullptr) {
            try {
                processor.desc->destroy(processor.instance);
            } catch (...) {
                spdlog::warn("Plugin processor destroy threw: {}", processor.name);
            }
        }
    }
    processors_.clear();
    infos_.clear();

    for (Library& library : libraries_) {
        freePluginLibrary(library.handle);
    }
    libraries_.clear();
}

} // namespace sdrx
