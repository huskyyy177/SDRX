#include "plugin/PluginManager.h"
#include "plugin/PluginWorker.h"

#include "log/Metrics.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <exception>
#include <fstream>
#include <QFileInfo>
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

std::vector<std::filesystem::path> pluginPaths(const std::filesystem::path& directory) {
    if (std::error_code ec; std::filesystem::is_regular_file(directory,ec)) return {directory};
    std::error_code error;
    std::vector<std::filesystem::path> candidates;
    for (std::filesystem::directory_iterator it(directory, error), end; it != end; it.increment(error)) {
        if (error) {
            break;
        }
        const auto& path = it->path();
        const auto ext=QFileInfo(path).suffix().toLower();
        if (ext=="dll" || ext=="so" || ext=="dylib") {
            candidates.push_back(path);
        }
    }
    std::sort(candidates.begin(), candidates.end());

    return candidates;
}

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

void PluginManager::swapIsolated(PluginManager& next) {
    std::scoped_lock lock(mutex_,next.mutex_);
    if (!next.isolated_ || !isolated_) return;
    workers_.swap(next.workers_);
    observers_.swap(next.observers_);
    failedLoads_.swap(next.failedLoads_);
    modes_.swap(next.modes_);
    inventory_.swap(next.inventory_);
    std::swap(hasIf_,next.hasIf_);
}

#if defined(_WIN32)
namespace {
bool compatibleDll(const std::filesystem::path& path) {
    std::ifstream file(path,std::ios::binary);
    IMAGE_DOS_HEADER dos{};
    if (!file.read(reinterpret_cast<char*>(&dos),sizeof(dos)) ||
        dos.e_magic!=IMAGE_DOS_SIGNATURE || dos.e_lfanew<0) return false;
    file.seekg(dos.e_lfanew);
    DWORD signature{};
    IMAGE_FILE_HEADER header{};
    return file.read(reinterpret_cast<char*>(&signature),sizeof(signature)) && signature==IMAGE_NT_SIGNATURE &&
        file.read(reinterpret_cast<char*>(&header),sizeof(header)) &&
        (header.Characteristics & IMAGE_FILE_DLL) && header.Machine==IMAGE_FILE_MACHINE_AMD64;
}
}
#endif
std::size_t PluginManager::scanIsolated(const std::filesystem::path& directory,const std::vector<std::string>& disabled) {
#ifdef _WIN32
    std::lock_guard lock(mutex_);
    unloadAll();
    isolated_=true;
    std::size_t loaded=0;
    for (const auto& path:pluginPaths(directory)) {
        const auto name=QString::fromStdWString(std::filesystem::absolute(path).wstring());
        const auto file=QFileInfo(name).fileName();
        auto& item=inventory_.emplace_back();
        item.file=file.toStdString();
        item.enabled=std::none_of(disabled.begin(),disabled.end(),[&](const auto& f){
            return file.compare(QString::fromStdString(f),Qt::CaseInsensitive)==0;
        });
        if (!compatibleDll(path)) {
            item.state="architecture";
            if (item.enabled) failedLoads_.push_back(item.file);
            continue;
        }
        if (!item.enabled) {item.state="disabled";continue;}
        auto worker=std::make_unique<PluginWorker>();
        if (!worker->start(name) || !worker->pluginCount) {
            item.state=worker->summary=="abi" ? "abi" : worker->summary=="dependency" ? "dependency":"load";
            failedLoads_.push_back(item.file);continue;
        }
        item.state="ready";
        item.description=worker->summary;
        item.capabilities=worker->capabilities;
        for (const auto& m:worker->modes) item.modes.push_back(m.first);
        loaded+=worker->pluginCount;
        hasIf_|=(worker->capabilities & SDRX_CAP_IF_PROCESSOR)!=0;
        for (const auto& item:worker->modes) {
            if (modes_.size()<32 && std::none_of(modes_.begin(),modes_.end(),[&](const auto& m){return m.id==item.first;}))
                modes_.push_back({item.first,item.second});
        }
        const bool decoder=worker->capabilities & SDRX_CAP_CHANNEL_DECODER;
        const bool effect=worker->capabilities & (SDRX_CAP_AUDIO_PROCESSOR|SDRX_CAP_IF_PROCESSOR|SDRX_CAP_DEMODULATOR);
        if (decoder) {
            // A DLL implementing both APIs gets a dedicated observer process
            // so its read-only decoder can never own a real-time request slot.
            auto observer=effect ? std::make_unique<PluginWorker>() : std::move(worker);
            if (effect && !observer->start(name)) {failedLoads_.push_back(item.file+" (decoder)");item.state="observer";}
            else {observer->startObserver();observers_.push_back(std::move(observer));}
        }
        if (effect) workers_.push_back(std::move(worker));
    }
    return loaded;
#else
    (void)disabled;
    return scan(directory);
#endif
}
std::size_t PluginManager::scan(const std::filesystem::path& directory) {
    std::lock_guard lock(mutex_);
    unloadAll();

    const auto candidates=pluginPaths(directory);
    for (const auto& path : candidates) {
        void* handle = loadPluginLibrary(path);
        if (handle == nullptr) {
            scanError_="dependency";
            spdlog::warn("Plugin load failed: {}", path.string());
            continue;
        }

        auto entry = reinterpret_cast<sdrx_plugin_entry_fn>(findPluginSymbol(handle, "sdrx_plugin_entry"));
        if (entry == nullptr) {
            scanError_="abi";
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
            scanError_="abi";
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
    if (isolated_) {
        for (const auto& worker:workers_) if (worker->capabilities & SDRX_CAP_AUDIO_PROCESSOR)
            processed|=worker->audio(samples,frames,skipDemoAgc);
        return processed;
    }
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
            processor.failed = true;faulted_=true;
        }
    }
    return processed;
}

std::vector<PluginManager::Mode> PluginManager::modes() const { return modes_; }
bool PluginManager::processDsp(const sdrx_channel_block& block,float* iq,float* mono,bool filters) {
    if (!block.frame_count || block.channel_id>=kMaxVfos || !iq) return false;
    std::lock_guard lock(mutex_);
    if (isolated_) {
        if (filters) for (const auto& worker:workers_)
            if (worker->capabilities & SDRX_CAP_IF_PROCESSOR) worker->dsp(block,iq,nullptr);
        if (mono && block.mode) for (const auto& worker:workers_) for (const auto& mode:worker->modes)
            if (mode.first==block.mode) return worker->dsp(block,iq,mono);
        return false;
    }
    auto invoke=[&](Stage& stage,bool demod){
        auto& state=stage.state[block.channel_id];
        if (!state) state=stage.desc->create(&hostApi_);
        if (!state) return false;
        if (demod) stage.desc->demodulate(state,&block,mono);
        else stage.desc->process_if(state,&block,iq);
        return true;
    };
    if (filters) for (auto& stage:stages_) if (stage.filter) invoke(stage,false);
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
    if (isolated_) {
        for (auto& w:workers_) if (w->capabilities & (SDRX_CAP_IF_PROCESSOR|SDRX_CAP_DEMODULATOR)) w->reset(id);
        for (auto& w:observers_) w->reset(id);
        return;
    }
    clearDecoderChannel(id);
}
void PluginManager::processChannel(const sdrx_channel_block& block) {
    if (block.channel_id >= kMaxVfos || !block.frame_count || !block.interleaved_iq) return;
    const auto id = block.channel_id;
    std::lock_guard lock(mutex_);
    if (isolated_) {for (auto& worker:observers_) worker->observe(block);return;}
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
        } catch (...) { faulted_=true;decoder.failed[id] = true; spdlog::warn("Plugin decoder failed on VFO {}", vfoName(id)); }
    }
}
std::string PluginManager::decoderText(int id) const {
    std::lock_guard lock(mutex_);
    std::string result;
    if (isolated_ && validVfo(id)) for (const auto& worker:observers_) {
        auto text=worker->decoderText(id);
        if (!text.empty()) {if (!result.empty()) result+='\n';result+=text;}
    }
    if (validVfo(id)) for (const auto& decoder : decoders_) if (!decoder.text[id].empty()) {
        if (!result.empty()) result += '\n';
        result += decoder.text[id];
    }
    return result;
}
void PluginManager::reset() {
    { std::lock_guard lock(mutex_); if (isolated_) {
        for (auto& w:workers_) w->reset(-2);
        for (auto& w:observers_) w->reset(-2);
        return;
    } }
    resetAudio();
    std::lock_guard lock(mutex_);
    for (int id = 0; id < kMaxVfos; ++id) clearDecoderChannel(id);
}
void PluginManager::resetAudio() {
    std::lock_guard lock(mutex_);
    if (isolated_) {for (auto& w:workers_) if (w->capabilities & SDRX_CAP_AUDIO_PROCESSOR) w->reset(-1); return;}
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

std::vector<PluginHealth> PluginManager::health() const {
    std::lock_guard lock(mutex_);
    std::vector<PluginHealth> out;
    for (const auto& w:workers_) out.push_back(w->health());
    for (const auto& w:observers_) out.push_back(w->health());
    for (const auto& name:failedLoads_) out.push_back({name,0,0,0,0,1});
    return out;
}
std::string PluginManager::summary() const {
    std::lock_guard lock(mutex_);
    std::string result;
    const auto describe=[&](const auto& worker) {
        auto stats=worker->health();
        if (!result.empty()) result+='\n';
        result+=stats.name;
        if (!stats.alive) result+=" · 已退出，处理已旁路";
        if (stats.timeouts || stats.bypassed || stats.dropped || stats.faults)
            result+=" · 超时 "+std::to_string(stats.timeouts)+" · 旁路 "+std::to_string(stats.bypassed)
                +" · 丢块 "+std::to_string(stats.dropped)+" · 故障 "+std::to_string(stats.faults);
    };
    for (const auto& w:workers_) describe(w);
    for (const auto& w:observers_) describe(w);
    for (const auto& name:failedLoads_) result+=name+" · 加载失败，已旁路\n";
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
    observers_.clear();workers_.clear();failedLoads_.clear();inventory_.clear();scanError_.clear();isolated_=faulted_=false;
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
