#include "app/AppController.h"
#include "app/AppControllerUtils.h"
#include "dsp/AnalysisBank.h"
#include <QtConcurrentRun>
#include <QDir>
#include <QUuid>
namespace sdrx {
bool AppController::recordBank(bool enabled,int count,double spacing,const QString& mode) {
    if (!enabled) { if(bankCancel_) *bankCancel_=true; return true; }
    const double center=centerFrequency(),rate=sampleRate(), anchor=activeFrequency();
    if (bankJob_.isRunning() || !receiveReady() || count<2 || count>20 || !(spacing>=6000 && spacing<=48000) ||
        (mode!="AM" && mode!="NFM") || anchor-(count/2+.5)*spacing<center-rate/2 || anchor+(count-1-count/2+.5)*spacing>center+rate/2) {
        emit errorOccurred(uiText("通道组须位于当前采样带宽内，间隔为 6–48 kHz")); return false;
    }
    auto reader=feeds_->iq.subscribe(); if (!reader) return false;
    auto dir=QDir(recordingDirectory()).filePath("bank_"+QUuid::createUuid().toString(QUuid::Id128)); if(!QDir().mkpath(dir)) return false;
    auto cancel=bankCancel_=std::make_shared<std::atomic_bool>(false);
    bankStatus_=dir; emit statsChanged();
    bankJob_.setFuture(QtConcurrent::run([reader=std::move(reader),cancel,center,rate,anchor,spacing,count,dir,mode]() mutable -> QString {
        try {
            AnalysisBank bank; RationalResampler ri(rate,spacing*bank.bins),rq(rate,spacing*bank.bins); Nco mixer(rate,anchor-center);
            std::vector<std::unique_ptr<WavRecorder>> files; std::vector<std::vector<float>> buses(count);
            std::vector<float> i,q,ii,qq; std::vector<cf32> iq,previous(count); std::vector<double> dc(count);
            for(int c=0;c<count;++c) {
                const double hz=anchor+(c-count/2)*spacing; RecordingOptions opt; opt.tunedFrequencyHz=hz; opt.demodulation=mode.toStdString(); opt.encoding=WavEncoding::Pcm16;
                auto rec=std::make_unique<WavRecorder>();
                if (!rec->start(controller_detail::fsPath(QDir(dir).filePath(QString::number(qRound64(hz))+"Hz.wav")),spacing,1,NAN,opt)) return QString::fromStdString(rec->lastError());
                files.push_back(std::move(rec));
            }
            std::optional<std::uint64_t> session;
            const double follow=1-std::exp(-kTwoPi*35/spacing);
            while (!*cancel) {
                std::uint64_t gap=0; auto b=reader->read(std::chrono::milliseconds(30),gap); if (!b) continue;
                if (b->rate!=rate || b->center!=center || gap || (session && *session!=b->session)) return uiText("通道组已停止：采样不连续或调谐改变");
                session=b->session; const auto frames=b->pairs.size()/2; iq.resize(frames); i.resize(frames); q.resize(frames);
                for(size_t n=0;n<frames;++n) iq[n]={b->pairs[n*2],b->pairs[n*2+1]};
                mixer.mixInPlace(iq.data(),frames);
                for(size_t n=0;n<frames;++n) {i[n]=iq[n].real();q[n]=iq[n].imag();}
                ri.process(i.data(),frames,ii); rq.process(q.data(),frames,qq); iq.resize(ii.size());
                for(size_t n=0;n<ii.size();++n) iq[n]={ii[n],qq[n]}; for(auto& bus:buses) bus.clear();
                bank.process(iq,[&](const auto& bins){ for(int c=0;c<count;++c) {
                    auto x=bins[(32+c-count/2)%32]; double y=mode=="AM" ? std::abs(x) : std::arg(x*std::conj(previous[c]))/kPi;
                    previous[c]=x; dc[c]+=follow*(y-dc[c]); buses[c].push_back(float(y-dc[c]));
                }});
                for(int c=0;c<count;++c) if (!buses[c].empty() && !files[c]->push(buses[c].data(),buses[c].size())) return QString::fromStdString(files[c]->lastError());
            }
            for(auto& file:files) {file->stop(); if(!file->lastError().empty()) return QString::fromStdString(file->lastError());}
            return dir;
        } catch(const std::exception& e) {return QString::fromUtf8(e.what());}
    })); return true;
}
}
