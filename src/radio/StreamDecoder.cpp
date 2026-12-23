#include "radio/StreamDecoder.h"
#include "radio/ReceiverBuffers.h"
#include "radio/ExternalStream.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QLocalServer>
#include <QLocalSocket>
#include <QUuid>
#include <QRegularExpression>
#include <QtEndian>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#endif

namespace sdrx::radio {
namespace {
bool nxdn(StreamMode mode) { return mode==StreamMode::Nxdn48 || mode==StreamMode::Nxdn96; }
bool trunkMode(StreamMode m) {return m>=StreamMode::TrunkP25 && m<=StreamMode::TrunkNxdn96;}
bool voice(StreamMode m) { return trunkMode(m) || m==StreamMode::P25p1 || m==StreamMode::P25p2 || nxdn(m); }
bool complexInput(StreamMode m) {return m==StreamMode::Vdl2 || m==StreamMode::Hfdl;}
int processingRate(StreamMode m) {
    if (voice(m)) return 48000;
    if (m==StreamMode::Hfdl) return 12000;
    if (m==StreamMode::Vdl2) return 105000;
    return 22050;
}
QString executable(StreamMode m) {
    QString program;
    if (voice(m)) program="p25/dsd-fme";
    else if (m==StreamMode::Hfdl) program="hfdl/dumphfdl";
    else if (m==StreamMode::Vdl2) {
#ifdef _WIN32
        program="vdl2/sdrx_vdl2";
#else
        program="vdl2/dumpvdl2";
#endif
    }
    else program="pager/multimon-ng";
#ifdef _WIN32
    wchar_t path[32768]; auto n=GetModuleFileNameW(nullptr,path,32768);
    if (!n || n>=32768) return {};
    return QFileInfo(QString::fromWCharArray(path,int(n))).dir().filePath("receivers/"+program+".exe");
#else
    return QDir(QCoreApplication::applicationDirPath()).filePath("receivers/"+program);
#endif
}
QStringList arguments(StreamMode m, double frequency,const QString& system,const TrunkOptions& trunk) {
    if (trunkMode(m)) {
        const char* mode=m==StreamMode::TrunkP25 ? "-ft" : m==StreamMode::TrunkDmr ? "-fs" : m==StreamMode::TrunkNxdn48 ? "-fi" : "-fn";
        QStringList args{mode,"-i","-","-o","-","-T","-U",QString::number(trunk.rigPort),"-p"};
        if (trunk.group) args<<"-I"<<QString::number(trunk.group);
        if (!trunk.channelMap.empty()) args<<"-C"<<QString::fromStdString(trunk.channelMap);
        return args;
    }
    if (nxdn(m)) return {m==StreamMode::Nxdn48 ? "-fi" : "-fn", "-i", "-", "-o", "-"};
    if (voice(m)) {
        QStringList args{m==StreamMode::P25p1 ? "-f1" : "-f2",m==StreamMode::P25p1 ? "-mc" : "-m2","-i","-","-o","-"};
        if (m==StreamMode::P25p2 && !system.isEmpty()) args<<"-X"<<system;
        return args;
    }
    if (complexInput(m)) {
        QStringList args{"--iq-file","-","--sample-format",m==StreamMode::Vdl2 ? "S16_LE" : "CS16"};
        QString freq=QString::number(m==StreamMode::Vdl2 ? frequency : frequency/1000.,'f',m==StreamMode::Vdl2 ? 0 : 3);
        if (m==StreamMode::Vdl2) args<<"--oversample"<<"1";
        else args<<"--sample-rate"<<"12000"<<"--read-buffer-size"<<"9600";
        return args<<"--output"<<"decoded:json:file:path=-"<<"--centerfreq"<<freq<<freq;
    }
    QStringList args{"-q","-c","-t","raw"};
    if (m==StreamMode::Pocsag) args<<"-e"<<"-a"<<"POCSAG512"<<"-a"<<"POCSAG1200"<<"-a"<<"POCSAG2400";
    else args<<"-a"<<"FLEX"<<"--flex-no-ts";
    return args<<"-";
}
}
bool StreamDecoder::available(StreamMode mode) {return QFileInfo(executable(mode)).isExecutable();}
struct StreamDecoder::Worker {
    std::mutex mutex;
    std::condition_variable changed;
    QByteArray queued;
    std::deque<Message> messages;
    std::vector<float> pcm;
    std::string status="搜索同步";
    std::uint64_t expiredFrames=0;
    bool failed=false;
    StreamEnd ending;
    QString program;
    std::jthread thread;
    Worker(StreamMode m,double frequency,QString system,TrunkOptions trunk,QString path) : program(std::move(path)),thread([this,m,frequency,system=std::move(system),trunk=std::move(trunk)](std::stop_token stop){run(stop,m,frequency,system,trunk);}) {}
    void cancel() {thread.request_stop();changed.notify_all();}
    ~Worker() {if (thread.joinable()) {cancel();thread.join();}}
    void fail(QString error) {std::lock_guard lock(mutex);failed=true;queued.clear();status=error.toStdString();}
    void run(std::stop_token stop,StreamMode mode,double frequency,const QString& system,const TrunkOptions& trunk) {
        QProcess child;
        child.setProgram(program.isEmpty() ? executable(mode) : program);
        auto args=arguments(mode,frequency,system,trunk);
#ifdef _WIN32
        // These Windows ports open ordinary filenames as binary, but leave
        // stdin in CRT text mode (0x1a becomes EOF and CR/LF is rewritten).
        QLocalServer pipe;
        if (complexInput(mode)) {
            pipe.setSocketOptions(QLocalServer::UserAccessOption);
            const auto name=QStringLiteral("sdrx-iq-")+QUuid::createUuid().toString(QUuid::Id128);
            if (!pipe.listen(name)) {fail(pipe.errorString());return;}
            args[1]=pipe.fullServerName();
        }
#endif
        child.setArguments(args);
        child.setWorkingDirectory(QFileInfo(child.program()).absolutePath());
#ifdef _WIN32
        child.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* a){a->flags|=CREATE_NO_WINDOW;});
#endif
        if (!StreamEnd::start(child,stop)) {fail(child.errorString());return;}
        QIODevice* input=&child;
#ifdef _WIN32
        if (complexInput(mode)) {
            const auto until=std::chrono::steady_clock::now()+std::chrono::milliseconds(2500);
            while (!stop.stop_requested() && std::chrono::steady_clock::now()<until && !pipe.hasPendingConnections()) {
                pipe.waitForNewConnection(15);
                if (child.waitForFinished(0)) break;
            }
            if (!pipe.hasPendingConnections()) {
                fail(QStringLiteral("解码器未连接到本地 I/Q 管道"));StreamEnd::cancel(child);return;
            }
            input=pipe.nextPendingConnection();pipe.close();
        }
#endif
        QByteArray stdoutTail, stderrTail;
        RationalResampler upsample(8000,48000);
        std::vector<float> mono, converted;
        const QRegularExpression ansi(QStringLiteral("\\x1b\\[[0-9;]*[A-Za-z]"));
        auto lines=[&](QByteArray& pending, bool diagnostics) {
            qsizetype eol;
            while ((eol=pending.indexOf('\n'))>=0) {
                const QByteArray raw=pending.first(eol).trimmed(); pending.remove(0,eol+1);
                if (raw.isEmpty() || raw.size()>65536) continue;
                auto text=QString::fromUtf8(raw).remove(ansi).trimmed();
                if (diagnostics) {
                    if (!voice(mode) || !(text.contains("Sync:") || text.contains("NAC:") || text.contains("P25p2 "))) continue;
                } else if (complexInput(mode)) {
                    const auto object=QJsonDocument::fromJson(raw).object();
                    if (!object.contains(mode==StreamMode::Vdl2 ? "vdl2" : "hfdl")) continue;
                    text=QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
                } else if (!(text.startsWith("POCSAG") || text.startsWith("FLEX"))) continue;
                std::lock_guard lock(mutex);
                if (messages.size()==128) messages.pop_front();
                messages.push_back(Message{text.left(1800).toStdString()});
                status="已接收报文";
            }
            if (pending.size()>131072) pending.clear();
        };
        using namespace std::chrono_literals;
        auto receive=[&](bool final) {
            stderrTail+=child.readAllStandardError();
            stdoutTail+=child.readAllStandardOutput();
            if (final) {
                if (!stderrTail.isEmpty()) stderrTail+='\n';
                if (!voice(mode) && !stdoutTail.isEmpty()) stdoutTail+='\n';
            }
            lines(stderrTail,true);
            if (!voice(mode)) {lines(stdoutTail,false);return;}
            const int channels=(mode==StreamMode::P25p2 || mode==StreamMode::TrunkP25 || mode==StreamMode::TrunkDmr) ? 2 : 1;
            const auto frames=stdoutTail.size()/(2*channels);
            if (!frames) return;
            mono.resize(frames);
            for (qsizetype i=0;i<frames;++i) {
                auto data=stdoutTail.constData()+i*2*channels;
                const int left=qFromLittleEndian<qint16>(data);
                const int right=channels==2 ? qFromLittleEndian<qint16>(data+2) : 0;
                mono[i]=(left+right)/(left && right ? 65536.f : 32768.f);
            }
            stdoutTail.remove(0,frames*2*channels);
            upsample.process(mono.data(),mono.size(),converted);
            std::lock_guard lock(mutex);
            expiredFrames+=appendSpeech(pcm,converted);
        };
        bool closed=false;
        auto lastInput=std::chrono::steady_clock::now();
        while (!stop.stop_requested()) {
            if (ending.expired()) {fail(QStringLiteral("解码器排空超时，末尾数据未完整保存"));break;}
            if (!closed) {
                QByteArray chunk;
                {
                    std::unique_lock lock(mutex);
                    const bool recent=std::chrono::steady_clock::now()-lastInput<100ms;
                    changed.wait_for(lock,recent ? 6ms : 100ms,[&]{ return !queued.isEmpty() || ending.sealed() || stop.stop_requested(); });
                    if (stop.stop_requested()) break;
                    if (input->bytesToWrite()<128*1024) chunk.swap(queued);
                    closed=ending.sealed() && chunk.isEmpty() && queued.isEmpty() && !input->bytesToWrite();
                }
                if (!chunk.isEmpty()) {
                    lastInput=std::chrono::steady_clock::now();
                    if (input->write(chunk)!=chunk.size()) {fail(input->errorString());break;}
                }
                if (input->bytesToWrite()) input->waitForBytesWritten(6);
                if (closed) {
                    if (input!=&child) input->close();
                    child.closeWriteChannel();
                }
            }
            if (closed) child.waitForFinished(8);
            else child.waitForReadyRead(2);
            if (child.state()==QProcess::NotRunning) {
                receive(true);
                if (!closed || child.exitStatus()!=QProcess::NormalExit || child.exitCode()!=0)
                    fail(QStringLiteral("解码器异常退出 (%1)").arg(child.exitCode()));
                else if (voice(mode) && !stdoutTail.isEmpty()) fail(QStringLiteral("解码器返回残缺 PCM 帧"));
                return;
            }
            receive(false);
        }
        StreamEnd::cancel(child);
        if (!stop.stop_requested()) receive(true);
    }
};
StreamDecoder::StreamDecoder(StreamMode mode,double rate,double frequency,std::string system,TrunkOptions trunk,std::filesystem::path program)
    : mode_(mode),rate_(rate),real_(rate,processingRate(mode)),imag_(rate,processingRate(mode)),worker_(std::make_unique<Worker>(mode,frequency,QString::fromStdString(system),std::move(trunk),QString::fromStdU16String(program.u16string()))) {}
StreamDecoder::~StreamDecoder() {
    if (worker_->thread.joinable()) {worker_->cancel();ReceiverCleanup::shared().retire(worker_);}
}
std::uint64_t StreamDecoder::expiredFrames() const {std::lock_guard lock(worker_->mutex);return worker_->expiredFrames;}
void StreamDecoder::finish(const Report& report,std::vector<float>& audio,std::string& status,std::stop_token stop) {
    if (worker_->thread.joinable()) {
        worker_->ending.seal();worker_->changed.notify_one();
        std::stop_callback cancel(stop,[this,source=worker_->thread.get_stop_source()]() mutable {source.request_stop();worker_->changed.notify_one();});
        worker_->thread.join();
    }
    collect(report,audio,status);
}
bool StreamDecoder::hasVoice() const { return voice(mode_); }
void StreamDecoder::feed(std::span<const cf32> iq,const Report& report,std::vector<float>& audio,std::string& status) {
    const bool complex=complexInput(mode_);
    workI_.resize(iq.size()); if (complex) workQ_.resize(iq.size());
    for (size_t i=0;i<iq.size();++i) {
        if (complex) {workI_[i]=iq[i].real();workQ_[i]=iq[i].imag();}
        else {workI_[i]=float(std::arg(iq[i]*std::conj(previous_))*rate_/(kTwoPi*(voice(mode_)?6000.:4500.)));previous_=iq[i];}
    }
    real_.process(workI_.data(),workI_.size(),outI_);
    if (complex) imag_.process(workQ_.data(),workQ_.size(),outQ_);
    QByteArray bytes(qsizetype(outI_.size()*(complex ? 4 : 2)),Qt::Uninitialized);
    char* out=bytes.data();
    auto put=[&](float sample){qToLittleEndian<qint16>(qint16(std::clamp(sample,-1.f,1.f)*32767),out);out+=2;};
    for (size_t i=0;i<outI_.size();++i) {put(outI_[i]);if(complex)put(outQ_[i]);}
    {
        std::lock_guard lock(worker_->mutex);
        if (!worker_->ending.sealed() && !worker_->failed && !bytes.isEmpty()) {
            if (worker_->queued.size()+bytes.size()<=4*1024*1024) {worker_->queued+=bytes;worker_->changed.notify_one();}
            else worker_->status="解码器输入过载，已丢弃采样块";
        }
    }
    collect(report,audio,status);
}
void StreamDecoder::collect(const Report& report,std::vector<float>& audio,std::string& status) {
    std::deque<Message> messages;audio.clear();
    {
        std::lock_guard lock(worker_->mutex);
        messages.swap(worker_->messages); audio.swap(worker_->pcm); status=worker_->status;
    }
    for (auto& m:messages) report(std::move(m));
}
}
