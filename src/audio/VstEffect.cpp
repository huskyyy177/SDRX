#include "audio/VstEffect.h"
#include "vst3_c_api.h"
#include <QDir>
#include <QFileInfo>
#include <QLibrary>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace sdrx {
namespace {
using Result = Steinberg_tresult;
using Count = Steinberg_uint32;
using Index = Steinberg_int32;
using ParamId = Steinberg_Vst_ParamID;
using Buffer = Steinberg_Vst_AudioBusBuffers;
constexpr int blockSize = 1024;
constexpr int maxParameters = 256;
constexpr auto ok = Steinberg_kResultOk;
constexpr auto fail = Steinberg_kResultFalse;
constexpr auto audio = Steinberg_Vst_MediaTypes_kAudio;
constexpr auto input = Steinberg_Vst_BusDirections_kInput;
constexpr auto output = Steinberg_Vst_BusDirections_kOutput;
constexpr auto sample32 = Steinberg_Vst_SymbolicSampleSizes_kSample32;
constexpr auto realtime = Steinberg_Vst_ProcessModes_kRealtime;
#define VCALL SMTG_STDMETHODCALLTYPE
// Host context lives for the process, parameter queues for the duration of process().
Count VCALL retain(void*) { return 1; }
template<const Steinberg_TUID& Type>
Result VCALL query(void* self,const Steinberg_TUID iid,void** out) {
    if (!out) return Steinberg_kInvalidArgument;
    *out = nullptr;
    if (std::memcmp(iid,Type,16) && std::memcmp(iid,Steinberg_FUnknown_iid,16)) return Steinberg_kNoInterface;
    *out = self;
    return ok;
}
Result VCALL hostName(void*,Steinberg_Vst_String128 name) {
    std::copy_n(u"SDRX",5,name);
    return ok;
}
Result VCALL hostCreate(void*,Steinberg_TUID,Steinberg_TUID,void** out) { if(out) *out=nullptr; return Steinberg_kNoInterface; }
Steinberg_Vst_IHostApplicationVtbl hostMethods{query<Steinberg_Vst_IHostApplication_iid>,retain,retain,hostName,hostCreate};
Steinberg_Vst_IHostApplication host{&hostMethods};

struct ValueQueue : Steinberg_Vst_IParamValueQueue { ParamId id; double value; };
ParamId VCALL queueId(void* p) { return static_cast<ValueQueue*>(p)->id; }
Index VCALL queueSize(void*) { return 1; }
Result VCALL point(void* p,Index n,Index* offset,double* v) {
    if (n!=0 || !offset || !v) return fail;
    *offset=0; *v=static_cast<ValueQueue*>(p)->value; return ok;
}
Result VCALL readOnly(void*,Index,double,Index*) { return Steinberg_kNotImplemented; }
Steinberg_Vst_IParamValueQueueVtbl queueMethods{query<Steinberg_Vst_IParamValueQueue_iid>,retain,retain,queueId,queueSize,point,readOnly};
struct Changes : Steinberg_Vst_IParameterChanges { std::array<ValueQueue,maxParameters> queues; Index used=0; };
Index VCALL changeCount(void* p) { return static_cast<Changes*>(p)->used; }
Steinberg_Vst_IParamValueQueue* VCALL getQueue(void* p,Index n) {
    auto& changes = *static_cast<Changes*>(p);
    return n>=0 && n<changes.used ? &changes.queues[n] : nullptr;
}
Steinberg_Vst_IParamValueQueue* VCALL noQueue(void*,const ParamId*,Index*) { return nullptr; }
Steinberg_Vst_IParameterChangesVtbl changesMethods{query<Steinberg_Vst_IParameterChanges_iid>,retain,retain,changeCount,getQueue,noQueue};

template<class T> void release(T*& object) { if(object) { object->lpVtbl->release(object); object=nullptr; } }
void check(bool good,const char* why) { if(!good) throw std::runtime_error(why); }
QString binaryPath(const std::filesystem::path& path) {
    const QFileInfo info(QString::fromStdU16String(path.u16string()));
    check(info.suffix().compare("vst3",Qt::CaseInsensitive)==0,"请选择 VST3 文件或插件包");
    if (!info.isDir()) { check(info.isFile(),"找不到 VST3 文件"); return info.canonicalFilePath(); }
    QDir binaries(info.absoluteFilePath()+"/Contents/x86_64-win");
    QFileInfo module(binaries.filePath(info.fileName()));
    if (module.isFile()) return module.canonicalFilePath();
    const auto found=binaries.entryInfoList({"*.vst3"},QDir::Files);
    check(found.size()==1,"插件包未提供唯一的 Windows x64 模块");
    return found.first().canonicalFilePath();
}
}
struct VstEffect::State {
    std::unique_ptr<PluginWorker> helper;
    QLibrary library;
    bool (VCALL *exitModule)() = nullptr;
    Steinberg_IPluginFactory* factory=nullptr;
    Steinberg_Vst_IComponent* component=nullptr;
    Steinberg_Vst_IAudioProcessor* processor=nullptr;
    Steinberg_Vst_IEditController* control=nullptr;
    bool initialized=false, controllerInitialized=false, active=false, processing=false;
    QString name;
    struct Parameter { ParamId id; QString title; double value; std::atomic<double> pending{-1}; };
    std::array<Parameter,maxParameters> params{};
    int numParams=0;
    Changes changes{};
    std::array<std::array<float,blockSize>,4> planar{};
    ~State() {
        if (processing) processor->lpVtbl->setProcessing(processor,false);
        if (active) component->lpVtbl->setActive(component,false);
        if (controllerInitialized) control->lpVtbl->terminate(control);
        release(control);
        if (initialized) component->lpVtbl->terminate(component);
        release(processor); release(component); release(factory);
        if (exitModule) exitModule();
    }
    void open(const QString& file) {
        library.setFileName(file);
        check(library.load(),"无法加载 VST3 模块或其运行库");
        using Init = bool (VCALL *)();
        if (auto init=reinterpret_cast<Init>(library.resolve("InitDll"))) check(init(),"VST3 模块初始化失败");
        exitModule=reinterpret_cast<Init>(library.resolve("ExitDll"));
        using FactoryFn = Steinberg_IPluginFactory* (VCALL *)();
        auto getFactory=reinterpret_cast<FactoryFn>(library.resolve("GetPluginFactory"));
        check(getFactory && (factory=getFactory()),"文件未提供 VST3 工厂");
        const int classes=std::clamp(factory->lpVtbl->countClasses(factory),0,4096);
        for(int i=0;i<classes;++i) {
            Steinberg_PClassInfo info{};
            if(factory->lpVtbl->getClassInfo(factory,i,&info)!=ok || std::strncmp(info.category,"Audio Module Class",sizeof(info.category))!=0) continue;
            if(factory->lpVtbl->createInstance(factory,info.cid,Steinberg_Vst_IComponent_iid,reinterpret_cast<void**>(&component))!=ok || !component) continue;
            name=QString::fromUtf8(info.name,qsizetype(std::find(std::begin(info.name),std::end(info.name),'\0')-std::begin(info.name)));
            break;
        }
        check(component,"插件未提供音频效果组件");
        auto* hostContext=reinterpret_cast<Steinberg_FUnknown*>(&host);
        check(component->lpVtbl->initialize(component,hostContext)==ok,"VST3 组件初始化失败");
        initialized=true;
        check(component->lpVtbl->queryInterface(component,Steinberg_Vst_IAudioProcessor_iid,reinterpret_cast<void**>(&processor))==ok && processor,"插件未提供音频处理接口");
        check(component->lpVtbl->getBusCount(component,audio,input)==1 && component->lpVtbl->getBusCount(component,audio,output)==1,"当前支持单输入总线、单输出总线的立体声效果");
        auto layout=Steinberg_Vst_SpeakerArr_kStereo;
        auto outLayout=layout;
        auto buses=processor->lpVtbl->setBusArrangements(processor,&layout,1,&outLayout,1);
        if(buses!=ok) {
            check(processor->lpVtbl->getBusArrangement(processor,input,0,&layout)==ok && layout==Steinberg_Vst_SpeakerArr_kStereo &&
                  processor->lpVtbl->getBusArrangement(processor,output,0,&outLayout)==ok && outLayout==layout,"插件不支持立体声通道布局");
        }
        check(processor->lpVtbl->canProcessSampleSize(processor,sample32)==ok,"插件不支持 Float32 音频");
        setupController(hostContext);
        Steinberg_Vst_ProcessSetup setup{realtime,sample32,blockSize,48000.};
        check(processor->lpVtbl->setupProcessing(processor,&setup)==ok,"插件拒绝 48 kHz 音频格式");
        check(component->lpVtbl->activateBus(component,audio,input,0,true)==ok && component->lpVtbl->activateBus(component,audio,output,0,true)==ok,"VST3 音频总线激活失败");
        check(component->lpVtbl->setActive(component,true)==ok,"无法启用 VST3 组件");
        active=true;
        auto start=processor->lpVtbl->setProcessing(processor,true);
        check(start==ok || start==Steinberg_kNotImplemented,"VST3 处理启动失败");
        processing=start==ok;
        changes.lpVtbl=&changesMethods;
    }
    void setupController(Steinberg_FUnknown* context) {
        if (component->lpVtbl->queryInterface(component,Steinberg_Vst_IEditController_iid,reinterpret_cast<void**>(&control))!=ok || !control) {
            Steinberg_TUID id{};
            if (component->lpVtbl->getControllerClassId(component,id)!=ok ||
                factory->lpVtbl->createInstance(factory,id,Steinberg_Vst_IEditController_iid,reinterpret_cast<void**>(&control))!=ok || !control) return;
            if (control->lpVtbl->initialize(control,context)!=ok) { release(control); return; }
            controllerInitialized=true;
        }
        const auto count=std::clamp(control->lpVtbl->getParameterCount(control),0,16384);
        for (int i=0; i<count && numParams<maxParameters; ++i) {
            Steinberg_Vst_ParameterInfo info{};
            if(control->lpVtbl->getParameterInfo(control,i,&info)!=ok || (info.flags & (Steinberg_Vst_ParameterInfo_ParameterFlags_kIsReadOnly | Steinberg_Vst_ParameterInfo_ParameterFlags_kIsHidden))) continue;
            auto& p=params[numParams++];
            p.id=info.id;
            p.title=QString::fromUtf16(info.title,qsizetype(std::find(std::begin(info.title),std::end(info.title),0)-std::begin(info.title)));
            p.value=control->lpVtbl->getParamNormalized(control,p.id);
        }
    }
    bool block(std::span<float> interleaved) {
        const auto frames=int(interleaved.size()/2);
        for(int i=0;i<frames;++i){planar[0][i]=interleaved[2*i];planar[1][i]=interleaved[2*i+1];}
        float* in[]={planar[0].data(),planar[1].data()};
        float* out[]={planar[2].data(),planar[3].data()};
        Buffer inBus{2,0,{in}},outBus{2,0,{out}};
        changes.used=0;
        for (int i=0;i<numParams;++i) {
            const double v=params[i].pending.exchange(-1,std::memory_order_relaxed);
            if(v<0) continue;
            auto& queue=changes.queues[changes.used++];
            queue.lpVtbl=&queueMethods;queue.id=params[i].id;queue.value=v;
        }
        Steinberg_Vst_ProcessData data{};
        data.processMode=realtime;data.symbolicSampleSize=sample32;data.numSamples=frames;
        data.numInputs=data.numOutputs=1;data.inputs=&inBus;data.outputs=&outBus;
        data.inputParameterChanges=&changes;
        if(processor->lpVtbl->process(processor,&data)!=ok) return false;
        for(int i=0;i<frames;++i) for(int c=0;c<2;++c) {
            const float v=(outBus.silenceFlags & (Steinberg_uint64(1)<<c)) ? 0.f : out[c][i];
            interleaved[2*i+c]=std::isfinite(v) ? v : 0.f;
        }
        return true;
    }
};
VstEffect::VstEffect() : state_(std::make_unique<State>()) {}
VstEffect::~VstEffect()=default;
std::shared_ptr<VstEffect> VstEffect::load(const std::filesystem::path& path,QString& error) {
#ifdef _WIN32
    auto effect=std::shared_ptr<VstEffect>(new VstEffect);
    auto& state=*effect->state_;
    state.helper=std::make_unique<PluginWorker>();
    auto& helper=*state.helper;
    if (!helper.start(QFileInfo(path).absoluteFilePath(),true)) {
        error=helper.summary.empty() ? QStringLiteral("VST3 辅助进程加载失败") : QString::fromStdString(helper.summary);
        return {};
    }
    state.name=QString::fromStdString(helper.summary);
    for (const auto& p:helper.parameters) {
        const auto row=p.toMap();
        auto& param=state.params[state.numParams++];
        param.title=row["label"].toString();param.value=row["value"].toDouble();
    }
    return effect;
#else
    return loadLocal(path,error);
#endif
}
PluginHealth VstEffect::health() const {
    return state_->helper ? state_->helper->health() : PluginHealth{state_->name.toStdString()};
}
std::shared_ptr<VstEffect> VstEffect::loadLocal(const std::filesystem::path& path,QString& error) {
    try {
        auto effect=std::shared_ptr<VstEffect>(new VstEffect);
        effect->state_->open(binaryPath(path));
        return effect;
    } catch(const std::exception& e) { error=QString::fromUtf8(e.what()); return {}; }
}
QString VstEffect::name() const {return state_->name;}
QVariantList VstEffect::parameters() const {
    QVariantList result;
    for(int i=0;i<state_->numParams;++i) {
        const auto& p=state_->params[i];
        result.append(QVariantMap{{"label",p.title},{"value",p.value}});
    }
    return result;
}
bool VstEffect::setParameter(int index,double value) {
    if(index<0 || index>=state_->numParams || !(value>=0 && value<=1)) return false;
    auto& p=state_->params[index]; auto* controller=state_->control;
    if (state_->helper) {
        if (!state_->helper->alive()) return false;
        p.value=value;p.pending.store(value,std::memory_order_release);return true;
    }
    if(controller->lpVtbl->setParamNormalized(controller,p.id,value)!=ok) return false;
    p.value=controller->lpVtbl->getParamNormalized(controller,p.id);
    if (!(p.value>=0 && p.value<=1)) return false;
    p.pending.store(p.value,std::memory_order_relaxed);
    return true;
}
void VstEffect::discontinuity() {
    if (state_->helper) {state_->helper->reset(-1);return;}
    if (!state_ || !state_->processing) return;
    auto* p=state_->processor;
    if (p->lpVtbl->setProcessing(p,false)!=ok || p->lpVtbl->setProcessing(p,true)!=ok) {
        state_->processing=false; setBypassed(true);
    }
}
bool VstEffect::process(std::span<float> stereo) {
    if(stereo.size()%2) return false;
    if(bypassed()) return true;
    if (state_->helper) {
        std::array<double,maxParameters> changes;
        for (int i=0;i<state_->numParams;++i) changes[i]=state_->params[i].pending.exchange(-1);
        if (state_->helper->vstAudio(stereo,std::span(changes).first(state_->numParams))) return true;
        // A timed-out change is retried only if the UI hasn't superseded it.
        for (int i=0;i<state_->numParams;++i) if (changes[i]>=0) {
            double empty=-1;state_->params[i].pending.compare_exchange_strong(empty,changes[i]);
        }
        if (state_->helper->alive()) return true; // dry audio during cooldown
        setBypassed(true);return false;
    }
    while(!stereo.empty()) {
        const auto chunk=stereo.first(std::min<std::size_t>(stereo.size(),2*blockSize));
        if(!state_->block(chunk)) return false;
        stereo=stereo.subspan(chunk.size());
    }
    return true;
}
} // namespace sdrx
