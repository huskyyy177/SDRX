// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/PairAnalyzer.h"
#include "app/UiText.h"
#include "dsp/DspUtil.h"
#include <QFile>
#include <QFutureWatcher>
#include <QTextStream>
#include <QtConcurrentRun>
#include <cmath>

namespace sdrx {
void PairAnalyzer::load(const QUrl& signal,const QUrl& calibration) {
    if (busy_) return;
    data_.reset();
    result_.clear();
    error_.clear();
    if (!signal.isLocalFile() || (!calibration.isEmpty() && !calibration.isLocalFile())) {
        error_=uiText("请选择本地双通道 SigMF 元数据");
        emit changed();
        return;
    }
    busy_=true;
    emit changed();
    struct Loaded {std::shared_ptr<const PairSpectrum> data; QString error;};
    auto* job=new QFutureWatcher<Loaded>(this);
    connect(job,&QFutureWatcher<Loaded>::finished,this,[this,job] {
        const auto loaded=job->result();
        job->deleteLater();
        busy_=false;
        data_=loaded.data;
        if (!data_) {
            error_=uiText("无法分析双路采集 · %1").arg(loaded.error);
            emit changed();
            return;
        }
        const auto& d=*data_;
        result_={{"center",d.center},{"rate",d.rate},{"peak",int(d.peak)},{"windows",int(d.windows)},
            {"first",d.firstRx},{"second",d.secondRx},{"calibrated",d.calibration.locked},
            {"lag",d.calibration.delay},{"gain",d.relativeGainDb},{"phase",d.calibration.phaseDegrees},
            {"correlation",d.calibration.correlation},{"spread",d.calibration.phaseSpread},
            {"firstHz",d.frequency(0)-d.center},{"lastHz",d.frequency(d.size-1)-d.center}};
        QVariantList a,b,c,msc;
        for (const auto& bin:d.bins) {
            a<<powerToDb(bin.primary);
            b<<powerToDb(bin.reference);
            c<<powerToDb(std::abs(bin.cross));
            msc<<100*bin.coherence();
        }
        result_["primary"]=a;result_["secondary"]=b;result_["cross"]=c;result_["coherence"]=msc;
        steer(meters_*1000,angle_);
    });
    job->setFuture(QtConcurrent::run([file=signal.toLocalFile(),ref=calibration.toLocalFile()] {
        try {return Loaded{std::make_shared<PairSpectrum>(PairSpectrum::load(file,ref)),{}};}
        catch (const std::exception& e) {return Loaded{{},QString::fromUtf8(e.what())};}
    }));
}

void PairAnalyzer::steer(double baselineMm,double degrees) {
    if (!(baselineMm>0 && baselineMm<=100000 && std::abs(degrees)<=90)) return;
    meters_=baselineMm/1000;angle_=degrees;
    if (!data_) return;
    const auto& d=*data_;
    result_.remove("direction");
    result_.remove("sum");
    result_.remove("difference");
    if (d.unaliased(meters_)) {
        if (const auto angle=d.direction(meters_)) result_["direction"]=*angle;
        QVariantList sum,difference;
        for (unsigned k=0;k<d.size;++k) {
            const auto [s,v]=d.beam(k,meters_,angle_);
            sum<<powerToDb(s);
            difference<<powerToDb(v);
        }
        result_["sum"]=sum;
        result_["difference"]=difference;
    }
    emit changed();
}

QVariantMap PairAnalyzer::at(int index) const {
    if (!data_ || index<0 || unsigned(index)>=data_->size) return {};
    const auto& d=*data_;
    const auto& b=d.bins[index];
    QVariantMap row{{"frequency",d.frequency(index)},{"a",powerToDb(b.primary)},{"b",powerToDb(b.reference)},
        {"cross",powerToDb(std::abs(b.cross))},{"msc",b.coherence()}};
    if (b.coherence()>=.6) row["phase"]=std::arg(b.cross)*180/kPi;
    if (d.unaliased(meters_)) {
        const auto [sum,diff]=d.beam(index,meters_,angle_);
        row["sum"]=powerToDb(sum);
        row["difference"]=powerToDb(diff);
    }
    return row;
}

bool PairAnalyzer::exportCsv(const QUrl& path) const {
    if (!path.isLocalFile() || !data_) return false;
    const auto& d=*data_;
    const bool beam=d.unaliased(meters_);
    QFile file(path.toLocalFile());
    if (!file.open(QIODevice::WriteOnly|QIODevice::NewOnly)) return false;
    QTextStream stream(&file);
    stream.setRealNumberPrecision(15);
    stream<<"frequency_hz,a_dbfs,b_dbfs,cross_real_fs2,cross_imag_fs2,coherence,phase_b_minus_a_deg,averages,calibrated";
    if (d.calibration.locked) stream<<",path_delay_samples,path_gain_db,path_phase_deg";
    if (beam) stream<<",spacing_m,steer_deg,sum_dbfs,difference_dbfs";
    stream<<'\n';
    for (unsigned k=0;k<d.size;++k) {
        const auto& b=d.bins[k];
        stream<<d.frequency(k)<<','<<powerToDb(b.primary)<<','<<powerToDb(b.reference)<<','
              <<b.cross.real()<<','<<b.cross.imag()<<','<<b.coherence()<<',';
        if (b.coherence()>=.6) stream<<std::arg(b.cross)*180/kPi;
        stream<<','<<d.windows<<','<<int(d.calibration.locked);
        if (d.calibration.locked)
            stream<<','<<d.calibration.delay<<','<<d.relativeGainDb<<','<<d.calibration.phaseDegrees;
        if (beam) {
            const auto [sum,diff]=d.beam(k,meters_,angle_);
            stream<<','<<meters_<<','<<angle_<<','<<powerToDb(sum)<<','<<powerToDb(diff);
        }
        stream<<'\n';
    }
    stream.flush();
    if (stream.status()==QTextStream::Ok && file.flush()) return true;
    file.remove();
    return false;
}
} // namespace sdrx
