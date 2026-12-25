// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/AppController.h"
#include "ui/Palette.h"
#include "dsp/DspUtil.h"
#include <QtConcurrentRun>
#include <QTextStream>
#include <algorithm>
#include <cmath>

namespace sdrx {

void AppController::configureZoom(double offset,double span,double rbw,double vbw,int detector,int measurement) {
    ZoomSettings settings{offset,span,rbw,vbw,Detector(detector),ZoomMeasurement(measurement)};
    if (!settings.valid() || settings==zoomSettings_) return;
    const bool retune=!settings.samePassband(zoomSettings_);
    zoomSettings_=settings;
    if (displayTap_!=ProbeTap::Zoom) return;
    if (retune) resetProbe();
    else renderZoom();
}

void AppController::configureVector(int mode,double baud,bool equalize,const QVariantMap& options) {
    VectorSettings settings{VectorMode(mode),baud,equalize};
    settings.filter=ReferenceFilter(options.value("filter",0).toInt());
    settings.rolloff=options.value("rolloff",.35).toDouble();
    settings.trackClock=options.value("timing").toBool();
    settings.trackPhase=options.value("phase").toBool();
    settings.burst=options.value("burst").toBool();
    settings.gaussianBt=options.value("bt",.3).toDouble();
    if (settings==vectorSettings_) return;
    vectorSettings_=settings;
    if (displayTap_==ProbeTap::Vector) refreshInstrument();
}

void AppController::refreshInstrument() {
    if (!instrumentHold_ || !instrumentReading_) return resetProbe();
    // Refit exactly the frozen observation. A previous result can neither
    // overwrite this request nor be exported with the new parameters.
    ++instrumentRevision_;
    vectorResult_={};
    ofdmResult_={};
    probeFrame_={{"hold",true},{"ofdm",displayTap_==ProbeTap::Ofdm}};
    instrumentPending_=true;
    emit probeChanged();
    runPendingInstrument();
}

void AppController::runPendingInstrument() {
    if (!instrumentPending_ || !instrumentReading_ || !instrumentHold_) return;
    const bool vector=displayTap_==ProbeTap::Vector;
    if (vector ? vectorBusy_ : ofdmBusy_) return;
    instrumentPending_=false;
    if (vector) updateVector(*instrumentReading_);
    else if (displayTap_==ProbeTap::Ofdm) updateOfdm(*instrumentReading_);
}

void AppController::holdInstrument(bool hold) {
    if ((displayTap_!=ProbeTap::Vector && displayTap_!=ProbeTap::Zoom && displayTap_!=ProbeTap::Ofdm) || instrumentHold_==hold) return;
    if (!hold) return resetProbe();
    ++instrumentRevision_;
    instrumentHold_=true;
    probeFrame_["hold"]=true;
    updateProbeRouting();
    emit probeChanged();
}

void AppController::renderZoom() {
    const auto& reading=zoomReading_;
    if (reading.samples.empty()) return;
    zoomTrace_=zoomSpectrum_.measure(reading.samples,reading.rate,reading.end,zoomSettings_);
    if (zoomTrace_.db.empty()) {
        probeFrame_.remove("zoom");
        emit probeChanged();
        return;
    }
    const auto& z=zoomTrace_;
    QVariantList trace;
    for (auto v:z.display(1024,zoomSettings_.detector)) trace.push_back(v);
    const auto binHz=reading.rate/reading.samples.size();
    QVariantMap view{{"firstHz",z.firstHz},{"lastHz",z.lastHz},{"trace",trace},
        {"peakHz",z.peakHz},{"peakDb",z.peakDb},{"binHz",binHz},{"videoHz",z.videoHz},
        {"rate",reading.rate},{"end",qulonglong(reading.end)}};
    if (z.densityDbHz) view["noise"]=*z.densityDbHz;
    if (z.carrier.fraction>0) {
        view["carrierHz"]=probeFrequency_+zoomSettings_.offsetHz+z.carrier.tone.hz;
        view["carrierDb"]=z.carrier.tone.levelDb();
        view["fraction"]=100*z.carrier.fraction;
        const auto& ssb=z.carrier.ssb;
        if (ssb.size()>1) {
            QVariantList phase;
            const auto groups=std::min<std::size_t>(1024,ssb.size());
            for (std::size_t i=0;i<groups;++i)
                phase<<*std::max_element(ssb.begin()+i*ssb.size()/groups,ssb.begin()+(i+1)*ssb.size()/groups);
            view["phaseNoise"]=QVariantMap{{"firstHz",4*binHz},{"lastHz",(3+ssb.size())*binHz},{"trace",phase}};
        }
    }
    const auto& im=z.intermod;
    if (im.state==measurement::Intermodulation::State::Measured) {
        view["tone1"]=probeFrequency_+zoomSettings_.offsetHz+im.first.hz;
        view["tone2"]=probeFrequency_+zoomSettings_.offsetHz+im.second.hz;
        view["lower"]=im.lowerDbc;
        view["upper"]=im.upperDbc;
        view["imd"]=im.imdPercent;
    }
    probeFrame_["zoom"]=std::move(view);
    emit probeChanged();
}

void AppController::updateVector(ProbeReading reading) {
    if (reading.generation!=probeGeneration_) {
        clearProbeReading();
        probeGeneration_=reading.generation;
    }
    if (vectorBusy_ || reading.samples.empty()) return;
    vectorBusy_=true;
    auto data=std::make_shared<const ProbeReading>(std::move(reading));
    auto* job=new QFutureWatcher<VectorResult>(this);
    connect(job,&QFutureWatcher<VectorResult>::finished,this,
        [this,job,revision=instrumentRevision_,data] {
        vectorBusy_=false;
        job->deleteLater();
        if (revision!=instrumentRevision_ || displayTap_!=ProbeTap::Vector || !running_) return runPendingInstrument();
        instrumentReading_=data;
        vectorResult_=job->future().takeResult();
        const auto& r=vectorResult_;
        QVariantMap v{{"state",int(r.state)},{"mode",int(r.mode)},{"baud",r.baud},
            {"samples",int(data->samples.size())},{"endSample",qulonglong(data->end)},
            {"rate",data->rate},{"frequency",probeFrequency_+data->format.shift},{"vfo",probeVfo_},{"hold",instrumentHold_}};
        if (r.state==VectorResult::State::Locked) {
            QVariantList reference,points,eye;
            for (auto p:r.constellation) reference<<p.real()<<p.imag();
            const std::size_t budget=r.constellation.size()>64 ? 4096 : 512;
            const auto step=(r.symbols.size()+budget-1)/budget;
            for (std::size_t i=0;i<r.symbols.size();i+=step) {
                const auto& p=r.symbols[i];
                points<<p.measured.real()<<p.measured.imag()<<p.ideal.real()<<p.ideal.imag();
            }
            for (auto p:r.eye) eye<<p.real()<<p.imag();
            v["frequencyMode"]=frequencyMode(r.mode);
            v["deviation"]=r.deviationHz;
            v["frequencyError"]=r.frequencyErrorHz;
            v["clockPpm"]=r.clockPpm;
            v["burstCount"]=r.bursts;
            v["begin"]=int(r.begin);
            v["end"]=int(r.end);
            if (r.iqValid) {
                v["iqGain"]=r.iqGainDb;
                v["iqSkew"]=r.iqSkewDeg;
            }
            // Peak-preserving display. Export retains every individual symbol.
            QVariantList trend;
            const auto groups=std::min<std::size_t>(768,r.symbols.size());
            for (std::size_t j=0;j<groups;++j) {
                const auto first=r.symbols.begin()+j*r.symbols.size()/groups;
                const auto last=r.symbols.begin()+(j+1)*r.symbols.size()/groups;
                const auto p=std::max_element(first,last,[fm=frequencyMode(r.mode)](const auto& a,const auto& b){
                    return fm ? std::abs(a.frequencyErrorHz)<std::abs(b.frequencyErrorHz) : a.evmPercent<b.evmPercent;
                });
                const double signedError=frequencyMode(r.mode) ? p->frequencyErrorHz : p->magnitudePercent;
                trend<<int(p-r.symbols.begin())<<1000*p->sample/r.sampleRate<<p->evmPercent<<signedError
                     <<p->phaseDeg<<p->trackedPhaseDeg<<p->timingSamples;
            }
            v["trend"]=trend;
            v.insert("reference",reference);
            v.insert("points",points);
            v.insert("eye",eye);
            v.insert("evm",r.evmPercent);
            v.insert("peak",r.peakPercent);
            v.insert("raw",r.rawEvmPercent);
            v.insert("equalized",r.equalized);
            v.insert("mer",r.merDb);
            v.insert("phase",r.phaseRmsDeg);
            v.insert("gainError",r.magnitudeRmsPercent);
            v.insert("offset",r.offsetHz);
            v.insert("count",int(r.symbols.size()));
            v.insert("bits",QString::fromStdString(r.bits));
        }
        probeFrame_=std::move(v);
        emit probeChanged();
    });
    job->setFuture(QtConcurrent::run([data,settings=vectorSettings_] {
        try { return analyzeVector(data->samples,data->rate,settings); }
        catch (const std::exception&) { return VectorResult{}; }
    }));
}

namespace {
QVariantMap scfImages(const SpectralCorrelation& s) {
    if (!s.bins) return {};
    const auto& lut=makeColormap(0);
    auto color=[&](double x) {
        const int k=4*int(std::clamp(x,0.,1.)*255+.5);
        return qRgb(lut[k],lut[k+1],lut[k+2]);
    };
    double top=-300;
    for (int i=s.firstAlphaHz>0 ? 0 : s.bins;i<int(s.density.size());++i)
        if (s.coherence[i]>=0) top=std::max(top,powerToDb(std::abs(s.density[i])));
    top=5*std::ceil(top/5);
    QImage density(s.bins,s.bins,QImage::Format_ARGB32);
    QImage coherence(s.bins,s.bins,QImage::Format_ARGB32);
    for (int row=0;row<s.bins;++row) {
        auto* d=reinterpret_cast<QRgb*>(density.scanLine(s.bins-1-row));
        auto* c=reinterpret_cast<QRgb*>(coherence.scanLine(s.bins-1-row));
        for (int col=0;col<s.bins;++col) {
            const int i=row*s.bins+col;
            d[col]=s.contains(row,col) ? color(1+(powerToDb(std::abs(s.density[i]))-top)/50) : 0;
            // Finite-window background often lies tens of dB below unity.
            // The cursor, slice and CSV retain the original linear MSC.
            c[col]=s.coherence[i]>=0 ? color(1+powerToDb(s.coherence[i])/40.) : 0;
        }
    }
    QImage legend(256,1,QImage::Format_RGB32);
    for (int i=0;i<256;++i) legend.setPixel(i,0,color(double(i)/255));
    return {{"bins",s.bins},{"frames",s.frames},{"density",density},{"coherence",coherence},
        {"legend",legend},{"maxDb",top},{"rbw",s.rbwHz},{"alphaStep",s.alphaHz},{"step",s.binHz},
        {"peak",s.peak},{"firstAlpha",s.firstAlphaHz},{"averages",s.frequencyAverages}};
}
}

bool AppController::configureOfdm(int useful,int divisor,int lag,const QVariantMap& options) {
    OfdmSettings settings{useful,divisor,lag};
    settings.modulation=VectorMode(options.value("modulation",0).toInt());
    settings.searchBins=options.value("searchBins",8).toInt();
    settings.scf={options.value("scfBins",0).toInt(),options.value("scfZoom",1).toInt(),
                  options.value("scfFocus",0).toDouble()};
    if (settings.modulation!=VectorMode::Auto) {
        settings.polarity=options.value("polarity").toString().trimmed().toStdString();
        // Signed bin with optional real and imaginary reference, e.g.
        // "-21,-7:1,7:0:1,21:-1". No inferred pilot polarity or protocol.
        const auto text=options.value("pilots").toString().trimmed();
        if (text.isEmpty() || text.size()>2048) return false;
        for (const auto& entry:text.split(',')) {
            const auto parts=entry.trimmed().split(':');
            if (parts.size()>3) return false;
            bool ok=false;
            const int bin=parts[0].toInt(&ok);
            if (!ok) return false;
            const float i=parts.size()>1 ? parts[1].toFloat(&ok) : 1.f;
            if (!ok) return false;
            const float q=parts.size()>2 ? parts[2].toFloat(&ok) : 0.f;
            if (!ok) return false;
            settings.pilots.push_back({bin,{i,q}});
        }
    }
    if (!settings.valid()) return false;
    if (settings!=ofdmSettings_) {
        ofdmSettings_=std::move(settings);
        if (displayTap_==ProbeTap::Ofdm) refreshInstrument();
    }
    return true;
}

QVariantMap AppController::ofdmCarrier(int bin) const {
    const auto& r=ofdmResult_;
    if (displayTap_!=ProbeTap::Ofdm || !r.locked() || bin< -r.useful/2 || bin>=r.useful/2) return {};
    const auto& t=r.tracking;
    const auto k=bin+r.useful/2;
    const bool corrected=t.valid() && (t.kinds[k]==OfdmTracking::Pilot || t.kinds[k]==OfdmTracking::Data);
    const int observed=k+(t.valid() ? t.integerOffset : 0);
    if (observed<0 || observed>=r.useful) return {};
    QVariantList points,reference;
    double scale=0;
    for (int i=0;i<r.symbols;++i) {
        const auto p=corrected ? t.equalized[i*r.useful+k] : r.grid[i*r.useful+observed];
        points<<p.real()<<p.imag();
        scale=std::max(scale,double(std::max(std::abs(p.real()),std::abs(p.imag()))));
    }
    QVariantMap v{{"points",points},{"level",r.carriersDb[observed]},{"corrected",corrected},
                  {"observed",observed-r.useful/2},{"bin",bin}};
    if (t.valid()) {
        v["kind"]=int(t.kinds[k]);
        if (t.kinds[k]!=OfdmTracking::Outside) {
            v["gain"]=powerToDb(std::norm(t.channel[k]));
            v["phase"]=std::arg(t.channel[k])*180/kPi;
        }
        if (t.evm[k]>=0) {
            v["evm"]=t.evm[k];
            const Constellation table(ofdmSettings_.modulation);
            for (const auto p:table.points) reference<<p.real()<<p.imag();
            scale=std::max(scale,1.5);
        }
    }
    v["reference"]=reference;
    v["scale"]=std::max(.000001,scale*1.12);
    return v;
}

QVariantMap AppController::inspectScf(int column,int row) const {
    const auto& s=ofdmResult_.scf;
    if (displayTap_!=ProbeTap::Ofdm || !s.contains(row,column)) return {};
    const auto i=row*s.bins+column;
    const auto z=s.density[i];
    QVariantMap v{{"f",s.frequency(column)},{"alpha",s.alpha(row)},
                  {"db",powerToDb(std::abs(z))},{"phase",std::arg(z)*180/kPi}};
    if (s.coherence[i]>=0) v["msc"]=s.coherence[i];
    return v;
}

QVariantList AppController::scfSlice(int index,bool column,bool coherence) const {
    const auto& s=ofdmResult_.scf;
    QVariantList samples;
    if (displayTap_!=ProbeTap::Ofdm || index<0 || index>=s.bins) return samples;
    samples.reserve(2*s.bins);
    for (int j=0;j<s.bins;++j) {
        const int row=column ? j : index,col=column ? index : j;
        const auto i=row*s.bins+col;
        samples<<(column ? s.alpha(row) : s.frequency(col));
        if (!s.contains(row,col) || (coherence && s.coherence[i]<0)) samples<<QVariant::fromValue(nullptr);
        else samples<<(coherence ? s.coherence[i] : powerToDb(std::abs(s.density[i])));
    }
    return samples;
}

bool AppController::exportScf(const QUrl& path) const {
    const auto& s=ofdmResult_.scf;
    if (!path.isLocalFile() || displayTap_!=ProbeTap::Ofdm || !s.bins) return false;
    QFile file(path.toLocalFile());
    if (!file.open(QIODevice::WriteOnly|QIODevice::NewOnly)) return false;
    QTextStream out(&file);
    out.setRealNumberPrecision(15);
    out<<"alpha_hz,offset_hz,real_fs2_per_hz,imag_fs2_per_hz,abs_dbfs_per_hz,msc,frames,rbw_hz,if_rate_hz,center_hz,"
          "smoothing,frequency_bins,alpha_step_hz,frequency_step_hz\n";
    for (int row=0;row<s.bins;++row) for (int col=0;col<s.bins;++col) {
        if (!s.contains(row,col)) continue;
        const auto i=row*s.bins+col;
        const auto z=s.density[i];
        out<<s.alpha(row)<<','<<s.frequency(col)<<','<<z.real()<<','<<z.imag()<<','<<powerToDb(std::abs(z))<<',';
        if (s.coherence[i]>=0) out<<s.coherence[i];
        out<<','<<s.frames<<','<<s.rbwHz<<','<<s.rate<<','<<probeFrame_.value("frequency").toDouble()
           <<','<<(s.frequencyAverages ? "frequency" : "time")<<','<<s.frequencyAverages<<','<<s.alphaHz<<','<<s.binHz<<'\n';
    }
    out.flush();
    if (out.status()==QTextStream::Ok && file.flush()) return true;
    file.remove();
    return false;
}

void AppController::updateOfdm(ProbeReading reading) {
    if (reading.generation!=probeGeneration_) {
        clearProbeReading();
        probeGeneration_=reading.generation;
    }
    if (ofdmBusy_ || reading.samples.empty()) return;
    ofdmBusy_=true;
    auto data=std::make_shared<const ProbeReading>(std::move(reading));
    auto* job=new QFutureWatcher<OfdmResult>(this);
    connect(job,&QFutureWatcher<OfdmResult>::finished,this,
        [this,job,revision=instrumentRevision_,data] {
        ofdmBusy_=false;
        job->deleteLater();
        if (revision!=instrumentRevision_ || displayTap_!=ProbeTap::Ofdm || !running_) return runPendingInstrument();
        instrumentReading_=data;
        ofdmResult_=job->future().takeResult();
        const auto& r=ofdmResult_;
        const auto plot=[](const std::vector<float>& bins,double first,double step) {
            QVariantMap view;
            if (bins.empty()) return view;
            const auto groups=std::min<std::size_t>(1024,bins.size());
            QVariantList points;
            for (std::size_t i=0;i<groups;++i)
                points<<*std::max_element(bins.begin()+i*bins.size()/groups,bins.begin()+(i+1)*bins.size()/groups);
            return QVariantMap{{"firstHz",first},{"lastHz",first+step*(bins.size()-1)},{"trace",points}};
        };
        QVariantMap v{{"ofdm",true},{"hold",instrumentHold_},{"rate",r.rate},{"frequency",probeFrequency_+data->format.shift},{"vfo",probeVfo_},
            {"samples",int(data->samples.size())},{"endSample",qulonglong(data->end)},
            {"useful",r.useful},{"prefix",r.prefix},{"correlation",r.correlation},{"symbols",r.symbols},
            {"offset",r.offsetHz},{"lag",r.lag},{"papr",r.paprDb},{"first",r.first},
            {"cyclic",plot(r.cyclicDbTrace,0,r.cycleStep)},{"cycleHz",r.cyclicHz},{"cycleDb",r.cyclicDb}};
        v["scf"]=scfImages(r.scf);
        v["tracking"]=int(r.tracking.state);
        if (r.tracking.valid()) {
            const auto& t=r.tracking;
            v["integer"]=t.integerOffset;
            v["totalHz"]=t.totalHz;
            v["pilotScore"]=t.score;
            v["dataCount"]=t.dataCount;
            if (t.dataCount) v["evm"]=t.evmPercent;
            QVariantList profile,phases;
            for (int k=0;k<r.useful;++k) {
                if (t.kinds[k]==OfdmTracking::Outside) continue;
                profile<<k-r.useful/2<<t.evm[k]<<powerToDb(std::norm(t.channel[k]))
                       <<std::arg(t.channel[k])*180/kPi<<int(t.kinds[k]);
            }
            for (const auto phase:t.phaseDeg) phases<<phase;
            v["profile"]=profile;
            v["phases"]=phases;
        }
        if (r.locked()) {
            v["spacing"]=r.rate/r.useful;
            v["symbolRate"]=r.rate/(r.useful+r.prefix);
            v["carriers"]=plot(r.carriersDb,-r.rate*.5,r.rate/r.useful);
        }
        probeFrame_=std::move(v);
        emit probeChanged();
    });
    job->setFuture(QtConcurrent::run([data,settings=ofdmSettings_] {
        try { return analyzeOfdm(data->samples,data->rate,settings); }
        catch (const std::exception&) { return OfdmResult{}; }
    }));
}

QVariantMap AppController::bitErrors(const QString& received,const QString& known,int frameBits) const {
    if (frameBits<1 || received.size()>1'000'000 || known.size()>1'000'000) return {};
    const auto r=compareBits(received.toStdString(),known.toStdString(),std::size_t(frameBits));
    if (!r.bits) return {};
    return {{"bits",int(r.bits)},{"errors",int(r.errors)},{"frames",int(r.frames)},{"failed",int(r.failed)}};
}

QVariantMap AppController::matchVector(const QString& known,int training,int frameBits) const {
    if (displayTap_!=ProbeTap::Vector || !instrumentHold_ || known.size()>65536 || frameBits<1 || frameBits>65536)
        return {};
    const auto r=matchReference(vectorResult_,known.toStdString(),std::size_t(training),std::size_t(frameBits));
    if (r.state!=VectorReference::State::Matched) return {{"state",int(r.state)}};
    QVariantMap map{{"state",int(r.state)},{"start",int(r.start)},{"phase",r.phaseDeg},{"correlation",r.correlation},
            {"evm",r.evmPercent},{"mer",r.merDb},{"bits",int(r.errors.bits)},{"errors",int(r.errors.errors)},
            {"frames",int(r.errors.frames)},{"failed",int(r.errors.failed)}};
    if (r.iqValid) {
        map["iqGain"]=r.iqGainDb;
        map["iqSkew"]=r.iqSkewDeg;
    }
    return map;
}

bool AppController::exportInstrument(const QUrl& path) const {
    if (!path.isLocalFile()) return false;
    const bool zoom=displayTap_==ProbeTap::Zoom && !zoomTrace_.db.empty();
    const bool vsa=displayTap_==ProbeTap::Vector && vectorResult_.state==VectorResult::State::Locked;
    const bool ofdm=displayTap_==ProbeTap::Ofdm && !ofdmResult_.cyclicDbTrace.empty();
    if (!zoom && !vsa && !ofdm) return false;
    QFile file(path.toLocalFile());
    if (!file.open(QIODevice::WriteOnly|QIODevice::NewOnly)) return false;
    QTextStream out(&file);
    out.setRealNumberPrecision(15);
    if (zoom) {
        const auto z=probeFrame_.value("zoom").toMap();
        const auto& noise=zoomTrace_.carrier.ssb;
        const auto& im=zoomTrace_.intermod;
        const bool pair=im.state==measurement::Intermodulation::State::Measured;
        out<<"frequency_hz,offset_hz,level_dbfs,rbw_hz,vbw_hz";
        if (z.contains("carrierHz")) out<<",carrier_hz,carrier_dbfs";
        if (!noise.empty()) out<<",phase_offset_hz,ssb_dbc_per_hz";
        if (pair) out<<",f1_hz,f2_hz,lower_im3_dbc,upper_im3_dbc,imd3_percent";
        if (zoomTrace_.densityDbHz) out<<",mean_dbfs_per_hz";
        out<<'\n';
        for (std::size_t i=0;i<zoomTrace_.db.size();++i) {
            const auto hz=zoomTrace_.firstHz+i*z.value("binHz").toDouble();
            out<<probeFrequency_+hz<<','<<hz<<','<<zoomTrace_.db[i]<<','<<probeFrame_.value("rbw").toDouble()
               <<','<<z.value("videoHz").toDouble();
            if (z.contains("carrierHz")) out<<','<<z["carrierHz"].toDouble()<<','<<z["carrierDb"].toDouble();
            if (!noise.empty()) {
                if (i<noise.size()) out<<','<<(i+4)*z["binHz"].toDouble()<<','<<noise[i];
                else out<<",,";
            }
            if (pair) out<<','<<z["tone1"].toDouble()<<','<<z["tone2"].toDouble()<<','<<im.lowerDbc<<','<<im.upperDbc<<','<<im.imdPercent;
            if (zoomTrace_.densityDbHz) out<<','<<*zoomTrace_.densityDbHz;
            out<<'\n';
        }
    } else if (ofdm) {
        const auto& r=ofdmResult_;
        const auto& t=r.tracking;
        out<<"kind,symbol,bin,offset_hz,i,q,level_db,lag_samples,fft_size,cp_samples,fractional_cfo_hz,"
              "integer_cfo_bins,total_cfo_hz,corrected_bin,role,h_i,h_q,common_phase_deg,eq_i,eq_q,bin_evm_percent\n";
        for (std::size_t k=0;k<r.cyclicDbTrace.size();++k)
            out<<"cycle,,"<<k<<','<<k*r.cycleStep<<",,,"<<r.cyclicDbTrace[k]<<','<<r.lag<<",,,,,,,,,,,,,\n";
        for (int i=0;i<r.symbols;++i) for (int k=0;k<r.useful;++k) {
            const int bin=k-r.useful/2;
            const auto p=r.grid[i*r.useful+k];
            out<<"carrier,"<<i<<','<<bin<<','<<bin*r.rate/r.useful<<','<<p.real()<<','<<p.imag()<<','
               <<r.carriersDb[k]<<",,"<<r.useful<<','<<r.prefix<<','<<r.offsetHz;
            const auto j=k-t.integerOffset;
            if (!t.valid() || j<0 || j>=r.useful) out<<",,,,,,,,,,";
            else {
                const auto kind=t.kinds[j];
                const char* roles[]={"outside","null","pilot","data"};
                out<<','<<t.integerOffset<<','<<t.totalHz<<','<<j-r.useful/2<<','<<roles[int(kind)]<<',';
                if (kind!=OfdmTracking::Outside) out<<t.channel[j].real()<<','<<t.channel[j].imag();
                else out<<',';
                out<<','<<t.phaseDeg[i]<<',';
                if (kind==OfdmTracking::Pilot || kind==OfdmTracking::Data) {
                    const auto z=t.equalized[i*r.useful+j];
                    out<<z.real()<<','<<z.imag();
                } else out<<',';
                out<<',';
                if (t.evm[j]>=0) out<<t.evm[j];
            }
            out<<'\n';
        }
    } else {
        const auto& r=vectorResult_;
        const bool fm=frequencyMode(r.mode);
        out<<"symbol,i,q,ideal_i,ideal_q,gray_code,baud,offset_hz,evm_percent,mer_db,equalized,"
              "sample,time_s,symbol_evm_percent,magnitude_error_percent,phase_error_deg,tracked_phase_deg,"
              "timing_error_samples,iq_gain_db,iq_skew_deg,burst_begin,burst_end,outer_deviation_hz,frequency_error_hz\n";
        std::size_t i=0;
        for (auto& p:r.symbols) {
            out<<i++<<','<<p.measured.real()<<','<<p.measured.imag()<<','<<p.ideal.real()<<','<<p.ideal.imag()<<','
               <<p.code<<','<<r.baud<<','<<r.offsetHz<<',';
            if (!fm) out<<r.evmPercent<<','<<r.merDb;
            else out<<',';
            out<<','<<int(r.equalized)<<','<<p.sample<<','<<p.sample/r.sampleRate<<',';
            if (!fm) out<<p.evmPercent<<','<<p.magnitudePercent<<','<<p.phaseDeg<<','<<p.trackedPhaseDeg<<','<<p.timingSamples;
            else out<<",,,,";
            out<<',';
            if (r.iqValid) out<<r.iqGainDb<<','<<r.iqSkewDeg;
            else out<<',';
            out<<','<<r.begin<<','<<r.end<<',';
            if (fm) out<<r.deviationHz<<','<<p.frequencyErrorHz;
            else out<<',';
            out<<'\n';
        }
    }
    out.flush();
    if (out.status()==QTextStream::Ok && file.flush()) return true;
    file.remove();
    return false;
}
} // namespace sdrx
