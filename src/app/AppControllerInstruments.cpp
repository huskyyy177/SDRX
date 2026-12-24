// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/AppController.h"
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

void AppController::configureVector(int mode,double baud,bool equalize) {
    VectorSettings settings{VectorMode(mode),baud,equalize};
    if (mode<0 || mode>int(VectorMode::Qam64) || !(baud>=0 && baud<=1e7) || settings==vectorSettings_) return;
    vectorSettings_=settings;
    if (displayTap_==ProbeTap::Vector) resetProbe();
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
    auto* job=new QFutureWatcher<VectorResult>(this);
    connect(job,&QFutureWatcher<VectorResult>::finished,this,
        [this,job,revision=instrumentRevision_,rate=reading.rate,shift=reading.format.shift] {
        vectorBusy_=false;
        job->deleteLater();
        if (revision!=instrumentRevision_ || displayTap_!=ProbeTap::Vector || !running_ || instrumentHold_) return;
        vectorResult_=job->future().takeResult();
        const auto& r=vectorResult_;
        QVariantMap v{{"state",int(r.state)},{"mode",int(r.mode)},{"baud",r.baud},
            {"rate",rate},{"frequency",probeFrequency_+shift},{"vfo",probeVfo_}};
        if (r.state==VectorResult::State::Locked) {
            QVariantList reference,points,eye;
            for (auto p:r.constellation) reference<<p.real()<<p.imag();
            const auto step=(r.symbols.size()+511)/512;
            for (std::size_t i=0;i<r.symbols.size();i+=step) {
                const auto& p=r.symbols[i];
                points<<p.measured.real()<<p.measured.imag()<<p.ideal.real()<<p.ideal.imag();
            }
            for (auto p:r.eye) eye<<p.real()<<p.imag();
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
    job->setFuture(QtConcurrent::run([data=std::move(reading),settings=vectorSettings_] {
        try { return analyzeVector(data.samples,data.rate,settings); }
        catch (const std::exception&) { return VectorResult{}; }
    }));
}

void AppController::configureOfdm(int useful,int divisor,int lag) {
    const OfdmSettings settings{useful,divisor,lag};
    if (!settings.valid() || settings==ofdmSettings_) return;
    ofdmSettings_=settings;
    if (displayTap_==ProbeTap::Ofdm) resetProbe();
}

void AppController::updateOfdm(ProbeReading reading) {
    if (reading.generation!=probeGeneration_) {
        clearProbeReading();
        probeGeneration_=reading.generation;
    }
    if (ofdmBusy_ || reading.samples.empty()) return;
    ofdmBusy_=true;
    auto* job=new QFutureWatcher<OfdmResult>(this);
    connect(job,&QFutureWatcher<OfdmResult>::finished,this,
        [this,job,revision=instrumentRevision_,shift=reading.format.shift] {
        ofdmBusy_=false;
        job->deleteLater();
        if (revision!=instrumentRevision_ || displayTap_!=ProbeTap::Ofdm || !running_ || instrumentHold_) return;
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
        QVariantMap v{{"ofdm",true},{"rate",r.rate},{"frequency",probeFrequency_+shift},{"vfo",probeVfo_},
            {"useful",r.useful},{"prefix",r.prefix},{"correlation",r.correlation},{"symbols",r.symbols},
            {"offset",r.offsetHz},{"lag",r.lag},{"papr",r.paprDb},{"first",r.first},
            {"cyclic",plot(r.cyclicDbTrace,0,r.cycleStep)},{"cycleHz",r.cyclicHz},{"cycleDb",r.cyclicDb}};
        if (r.locked()) {
            v["spacing"]=r.rate/r.useful;
            v["symbolRate"]=r.rate/(r.useful+r.prefix);
            v["carriers"]=plot(r.carriersDb,-r.rate*.5,r.rate/r.useful);
        }
        probeFrame_=std::move(v);
        emit probeChanged();
    });
    job->setFuture(QtConcurrent::run([data=std::move(reading),settings=ofdmSettings_] {
        try { return analyzeOfdm(data.samples,data.rate,settings); }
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
    return {{"state",int(r.state)},{"start",int(r.start)},{"phase",r.phaseDeg},{"correlation",r.correlation},
            {"evm",r.evmPercent},{"mer",r.merDb},{"bits",int(r.errors.bits)},{"errors",int(r.errors.errors)},
            {"frames",int(r.errors.frames)},{"failed",int(r.errors.failed)}};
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
        out<<"kind,symbol,bin,offset_hz,i,q,level_db,lag_samples,fft_size,cp_samples,fractional_cfo_hz\n";
        for (std::size_t k=0;k<r.cyclicDbTrace.size();++k)
            out<<"cycle,,"<<k<<','<<k*r.cycleStep<<",,,"<<r.cyclicDbTrace[k]<<','<<r.lag<<",,,\n";
        for (int i=0;i<r.symbols;++i) for (int k=0;k<r.useful;++k) {
            const int bin=k-r.useful/2;
            const auto p=r.grid[i*r.useful+k];
            out<<"carrier,"<<i<<','<<bin<<','<<bin*r.rate/r.useful<<','<<p.real()<<','<<p.imag()<<','
               <<r.carriersDb[k]<<",,"<<r.useful<<','<<r.prefix<<','<<r.offsetHz<<'\n';
        }
    } else {
        const auto& r=vectorResult_;
        out<<"symbol,i,q,ideal_i,ideal_q,gray_code,baud,offset_hz,evm_percent,mer_db,equalized\n";
        std::size_t i=0;
        for (auto& p:r.symbols)
            out<<i++<<','<<p.measured.real()<<','<<p.measured.imag()<<','<<p.ideal.real()<<','<<p.ideal.imag()<<','
               <<p.code<<','<<r.baud<<','<<r.offsetHz<<','<<r.evmPercent<<','<<r.merDb<<','<<int(r.equalized)<<'\n';
    }
    out.flush();
    if (out.status()==QTextStream::Ok && file.flush()) return true;
    file.remove();
    return false;
}
} // namespace sdrx
