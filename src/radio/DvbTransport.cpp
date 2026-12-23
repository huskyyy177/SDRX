#include "radio/DvbTransport.h"
#include "radio/ExternalStream.h"
#include "radio/ReceiverBuffers.h"
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QProcess>
#include <QFileDevice>
#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <QCoreApplication>
#endif

namespace sdrx::radio {
namespace {
QString helper(bool transmit, bool s2) {
    const QString name = QStringLiteral("sdrx_%1_%2").arg(s2 ? "dvbs2" : "dvbs", transmit ? "tx" : "rx");
#ifdef _WIN32
    wchar_t path[32768];
    const DWORD count=GetModuleFileNameW(nullptr,path,32768);
    if (!count || count>=32768) return {};
    const auto dir=QFileInfo(QString::fromWCharArray(path,int(count))).dir();
    return dir.filePath(name + ".exe");
#else
    return QDir(QCoreApplication::applicationDirPath()).filePath(name);
#endif
}
void configure(QProcess& child,bool tx,bool s2) {
    child.setProgram(helper(tx,s2));
    child.setStandardErrorFile(QProcess::nullDevice());
#ifdef _WIN32
    child.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args){args->flags |= CREATE_NO_WINDOW;});
#endif
}
void stop(QProcess& child) {
    if (child.state()!=QProcess::NotRunning) {child.kill();child.waitForFinished(1000);}
}
}
bool DvbTransport::available(bool tx,bool s2) {return QFileInfo(helper(tx,s2)).isExecutable();}
struct DvbTransport::Worker {
    Worker(double rate,int symbols,const std::filesystem::path& file,bool s2,const std::filesystem::path& program)
        : program_(QString::fromStdU16String(program.u16string())),thread([this,rate,symbols,file,s2](std::stop_token stop){run(stop,rate,symbols,file,s2);}) {}
    void cancel(){thread.request_stop();ready.notify_one();}
    ~Worker() {if (thread.joinable()) {cancel();thread.join();}}
    QString program_;
    StreamEnd ending;
    bool failed=false;
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<QByteArray> queue;
    qsizetype bytes=0;
    State state{0,0,"搜索卫星电视传输流"};
    std::jthread thread; // last: the state above must exist before the worker starts
    void setError(const QString& error) {
        std::lock_guard lock(mutex);
        if (!failed) state.status=error.toStdString();
        state.dropped+=bytes/sizeof(cf32);
        failed=true;queue.clear();bytes=0;
    }
    void run(std::stop_token stopping,double rate,int symbols,const std::filesystem::path& path,bool s2) {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly|QIODevice::NewOnly)) {setError(file.errorString());return;}
        QProcess child;
        configure(child,false,s2);
        if (!program_.isEmpty()) child.setProgram(program_);
        // An adaptive notch can remove part of a clean, repeated QPSK waveform during acquisition.
        QStringList args{"--f32", "--float-scale", "64", "--anf", "0", "-f", QString::number(rate, 'f', 2),
                         "--sr", QString::number(symbols), "--sampler", "linear", "--fastlock"};
        args += s2 ? QStringList{"--standard", "DVB-S2", "--ldpc-bf", "30"} : QStringList{"--cr", "1/2", "--viterbi"};
        child.setArguments(args);
        if (!StreamEnd::start(child,stopping)) {setError(child.errorString());file.remove();return;}
        QByteArray output;
        const auto drain=[&] {
            output+=child.readAllStandardOutput();
            const auto count=output.size()/188;
            if (!count) return true;
            for (qsizetype i=0;i<count;++i) {
                if (output.at(i*188)!=0x47) {setError("传输流失去包同步");return false;}
            }
            const auto amount=count*188;
            auto offset=file.pos();
            if (file.write(output.constData(),amount)!=amount || !file.flush()) {setError(file.errorString());file.resize(offset);return false;}
            output.remove(0,amount);
            std::lock_guard lock(mutex);
            state.packets+=count;
            state.status=(s2 ? "DVB-S2 已同步 · " : "DVB-S 已同步 · ")+file.fileName().toStdString();
            return true;
        };
        bool closed=false;
        while (!stopping.stop_requested()) {
            if (ending.expired()) {setError("卫星电视解码器排空超时");break;}
            QByteArray chunk;
            if (!closed && child.bytesToWrite()<131072) {
                std::unique_lock lock(mutex);
                if (queue.empty() && !ending.sealed()) ready.wait_for(lock,std::chrono::milliseconds(4));
                while (!queue.empty() && chunk.size()<131072) {
                    if (chunk.isEmpty()) chunk=std::move(queue.front()); else chunk+=queue.front();
                    queue.pop_front();
                }
                bytes-=chunk.size();
                if (ending.sealed() && chunk.isEmpty() && !child.bytesToWrite()) {
                    closed=true;child.closeWriteChannel();
                }
            }
            if (!chunk.isEmpty() && child.write(chunk)!=chunk.size()) {setError(child.errorString());break;}
            if (child.bytesToWrite()) child.waitForBytesWritten(8);
            if (closed) child.waitForFinished(8);
            else child.waitForReadyRead(chunk.isEmpty() && child.bytesToWrite()==0 ? 2 : 0);
            if (!drain()) break;
            if (child.state()==QProcess::NotRunning) {
                if (!closed || child.exitStatus()!=QProcess::NormalExit || child.exitCode()!=0)
                    setError("卫星电视解码器异常退出");
                else if (!output.isEmpty()) setError("未写入残缺的 TS 尾包");
                break;
            }
        }
        StreamEnd::cancel(child);
        if (!file.flush()) setError(file.errorString());
        if (file.size()==0) file.remove();
    }
};
DvbTransport::DvbTransport(double rate,int symbols,const std::filesystem::path& file,bool s2,std::filesystem::path program)
    : worker_(std::make_unique<Worker>(rate,symbols,file,s2,program)) {}
DvbTransport::~DvbTransport() {
    if (worker_->thread.joinable()) {worker_->cancel();ReceiverCleanup::shared().retire(worker_);}
}
DvbTransport::State DvbTransport::finish(std::stop_token stop) {
    auto& w=*worker_;
    if (w.thread.joinable()) {
        w.ending.seal();w.ready.notify_one();
        std::stop_callback cancel(stop,[&w,source=w.thread.get_stop_source()]() mutable {source.request_stop();w.ready.notify_one();});
        w.thread.join();
    }
    std::lock_guard lock(w.mutex);
    return w.state;
}
DvbTransport::State DvbTransport::feed(std::span<const cf32> iq) {
    auto& w=*worker_; const qsizetype bytes=qsizetype(iq.size_bytes());
    std::lock_guard lock(w.mutex);
    if (bytes && !w.failed && !w.ending.sealed() && w.bytes+bytes<=8*1024*1024 && w.queue.size()<4096) {
        w.queue.emplace_back(reinterpret_cast<const char*>(iq.data()),bytes);w.bytes+=bytes;w.ready.notify_one();
    } else w.state.dropped+=iq.size();
    return w.state;
}
struct DvbModulator::Source {
    QProcess child;
    QByteArray pending;
    Source(const std::filesystem::path& ts,bool s2) {
        QFile file(ts);
        if (!file.open(QIODevice::ReadOnly) || file.size()<188 || file.size()%188) throw std::invalid_argument("请选择 188 字节对齐的 MPEG-TS 文件");
        const auto first=file.read(188*16);
        for (qsizetype i=0;i<first.size();i+=188) if (first.at(i)!=0x47) throw std::invalid_argument("无效的 TS 同步字节");
        configure(child,true,s2);
        QStringList args{"-f", "2", "--power", "-8"};
        args += s2 ? QStringList{"--standard", "DVB-S2", "--modcod", "4", "--pilots", "--shortframes"} : QStringList{"--cr", "1/2"};
        child.setArguments(args);
        child.setStandardInputFile(file.fileName());child.start();
        if (!child.waitForStarted(1500)) throw std::runtime_error("无法打开发射电视编码器");
    }
    ~Source(){stop(child);}
    void read(std::span<cf32> output) {
        const qsizetype bytes=qsizetype(output.size_bytes());
        while (pending.size()<bytes) {
            if (!child.bytesAvailable() && !child.waitForReadyRead(500)) throw std::runtime_error("卫星电视编码器无输出");
            pending+=child.read(bytes-pending.size());
        }
        std::memcpy(output.data(),pending.constData(),bytes);pending.remove(0,bytes);
    }
};
DvbModulator::DvbModulator(const std::filesystem::path& ts,int symbols,double rate,bool s2)
    : source_(std::make_unique<Source>(ts,s2)),real_(2.*symbols,rate),imag_(2.*symbols,rate) {}
DvbModulator::~DvbModulator()=default;
cf32 DvbModulator::next() {
    if (cursor_==i_.size()) {
        std::array<cf32,4096> iq;source_->read(iq);scratch_.resize(iq.size());
        for (size_t k=0;k<iq.size();++k) scratch_[k]=iq[k].real();
        real_.process(scratch_.data(),iq.size(),i_);
        for (size_t k=0;k<iq.size();++k) scratch_[k]=iq[k].imag();
        imag_.process(scratch_.data(),iq.size(),q_); cursor_=0;
    }
    const auto pos=cursor_++;return {i_[pos],q_[pos]};
}
}
