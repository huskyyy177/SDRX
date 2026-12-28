// SPDX-License-Identifier: GPL-3.0-or-later
#include "radio/SignalAnalysis.h"
#include "radio/NativeChannel.h"
#include "dsp/OfdmAnalyzer.h"
#include "dsp/ProtocolSlice.h"
#include "dsp/SignalClassifier.h"
#include "dsp/VectorAnalyzer.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace sdrx::radio {
namespace {
const RxModule* module(const QString& key) {
    for (const auto& m:rxModules) if (key==m.id) return &m;
    return nullptr;
}
QString vectorName(VectorMode mode) {
    static constexpr const char* names[]={"Unknown","BPSK","QPSK","8-PSK","16-QAM","64-QAM",
        "256-QAM","1024-QAM","16-APSK","OQPSK","2-FSK","4-FSK","GMSK"};
    return QString::fromLatin1(names[static_cast<unsigned>(mode)]);
}
QString family(const QVariantMap& a) {
    const auto mode=a["modulation"].toString();
    if (mode=="AM" || mode=="FM") return "analog";
    if (mode=="CW") return "carrier";
    if (mode=="OFDM") return "multicarrier";
    if (mode.endsWith("FSK") || mode=="GMSK") return "frequency-keyed";
    if (mode.endsWith("PSK") || mode.endsWith("QAM")) return "linear-digital";
    return a["pulsed"].toBool() ? "pulsed" : "unknown";
}
bool frameChecked(const QString& key) {
    return key=="ax25" || key=="ais" || key=="adsb" || key=="rs41" || key=="acars" || key=="dsc_vhf";
}
// Use increasingly long phase baselines to estimate the carrier despite
// discriminator noise. A strong carrier alone is ambiguous. After derotation,
// AM must have one-sided envelope modulation with little quadrature energy.
bool recoverCarrier(std::span<const cf32> x,double rate,QVariantMap& out) {
    using Complex=std::complex<double>;
    constexpr double tau=2*std::numbers::pi;
    double step=0,total=0;
    for (auto v:x) total+=std::norm(v);
    for (std::size_t lag=1;lag<=x.size()/4;lag*=2) {
        Complex sum{};
        for (auto i=lag;i<x.size();++i) sum+=Complex(x[i])*std::conj(Complex(x[i-lag]));
        if (std::abs(sum)<total*.32) return false;
        step+=std::remainder(std::arg(sum)-lag*step,tau)/lag;
    }
    const auto increment=std::polar(1.,-step);
    Complex carrier{},phase{1,0};
    for (auto v:x) {carrier+=Complex(v)*phase;phase*=increment;}
    const double fraction=std::norm(carrier)/(total*x.size());
    if (fraction<.58) return false;
    phase=std::conj(carrier)/std::abs(carrier);
    double quadrature=0,negative=0;
    for (auto v:x) {
        const auto z=Complex(v)*phase;
        quadrature+=z.imag()*z.imag();
        if (z.real()<0) negative+=z.real()*z.real();
        phase*=increment;
    }
    const double noise=quadrature/total;
    const double envelope=1-fraction-noise;
    const bool am=envelope>.006 && envelope>8*noise && negative<.001*total;
    if (!am && (fraction<.987 || envelope>noise*3+.002)) return false;
    out["modulation"]=am ? "AM" : "CW";
    out["synchronization"]="carrier";
    out["offsetHz"]=step*rate/tau;
    out["carrierFraction"]=fraction;
    out["phaseDeg"]=std::arg(carrier)*360/tau;
    out["classificationScore"]=std::clamp(.55+.35*fraction-2*std::sqrt(noise),.0,.9);
    return true;
}
// APT modulates a 2400 Hz subcarrier in FM. Detect the coherent tone in
// discriminator output and its envelope, then require a matching downlink
// context for unattended use. Only decoded image lines count as output.
bool aptFeature(std::span<const cf32> x,double rate,QVariantMap& out) {
    if (rate<40000 || out["width"].toDouble()<18000 || rate>x.size()*60.) return false;
    constexpr double tau=2*std::numbers::pi;
    auto step=std::polar(1.,-tau*2400/rate);
    std::complex<double> phase{1,0},sum{};
    double sum2=0,dc=0;
    for (std::size_t i=1;i<x.size();++i) {
        const double d=std::arg(x[i]*std::conj(x[i-1]));
        sum+=d*phase;dc+=d;sum2+=d*d;phase*=step;
    }
    const double n=double(x.size()-1);
    const auto variance=sum2/n-std::pow(dc/n,2);
    if (!(variance>0)) return false;
    const auto fraction=2*std::norm(sum)/(n*n*variance);
    const double rmsHz=std::sqrt(variance)*rate/tau;
    if (!(fraction>.30 && fraction<.994 && rmsHz>900 && rmsHz<19000)) return false;
    out["aptSubcarrier"]=fraction;
    out["modulation"]="FM";
    out["classificationScore"]=std::max(.65,out["classificationScore"].toDouble());
    return true;
}
void recover(std::span<const cf32> x,double rate,QVariantMap& out) {
    if (recoverCarrier(x,rate,out)) return;
    if (aptFeature(x,rate,out)) return;
    const auto ofdm=analyzeOfdm(x,rate);
    if (ofdm.locked()) {
        out["modulation"]="OFDM";
        out["classificationScore"]=ofdm.correlation;
        out["synchronization"]="cyclic-prefix";
        out["symbolRate"]=rate/(ofdm.useful+ofdm.prefix);
        out["subcarrierHz"]=rate/ofdm.useful;
        out["prefixSamples"]=ofdm.prefix;
        out["offsetHz"]=ofdm.offsetHz; // modulo subcarrier spacing
        out["timingSamples"]=ofdm.first;
        out["symbols"]=ofdm.symbols;
        return;
    }
    const auto kind=out["modulation"].toString();
    if (kind=="CW" || kind=="AM") return;
    auto slice=sliceProtocol(x,rate,true,.5,0);
    if (slice.baud>0) {
        out["sliceBaud"]=slice.baud;
        out["preambleBit"]=slice.preamble;
    }
    VectorResult lock;
    // Run-length timing is only a hypothesis until a populated frequency
    // alphabet fits the independent discriminator samples.
    if (slice.baud>0 && slice.baud<=rate/4 && out["amplitudeCv"].toDouble()<.28) {
        for (auto m:{VectorMode::Fsk2,VectorMode::Fsk4,VectorMode::Gmsk}) {
            auto trial=analyzeVector(x,rate,{m,slice.baud});
            if (trial.state==VectorResult::State::Locked &&
                (lock.symbols.empty() || trial.frequencyErrorHz<lock.frequencyErrorHz)) lock=std::move(trial);
        }
    }
    if (lock.symbols.empty() && kind!="FM" && kind!="2-FSK") {
        VectorSettings settings;
        settings.trackClock=settings.trackPhase=true;
        lock=analyzeVector(x,rate,settings);
        if (lock.state!=VectorResult::State::Locked && lock.baud>0) {
            settings.filter=ReferenceFilter::RootRaisedCosine;
            settings.baud=lock.baud;
            lock=analyzeVector(x,rate,settings);
        }
    }
    const bool locked=lock.state==VectorResult::State::Locked;
    const auto scf=estimateScf(x,rate,locked ? ScfSettings{64,0,lock.baud} : ScfSettings{64,1});
    if (scf.peak>=0) {
        out["cycleHz"]=scf.alpha(scf.peak/scf.bins);
        out["cycleCoherence"]=scf.coherence[scf.peak];
        out["cycleResolutionHz"]=scf.alphaHz;
    }
    if (!locked) return;
    out["symbolRate"]=lock.baud;
    out["offsetHz"]=lock.offsetHz;
    out["timingSymbols"]=lock.timing;
    out["symbols"]=int(lock.symbols.size());
    out["bitsPreview"]=QString::fromStdString(lock.bits.substr(0,96));
    out["modulation"]=vectorName(lock.mode);
    if (frequencyMode(lock.mode)) {
        out["synchronization"]="frequency-levels";
        out["deviationHz"]=lock.deviationHz;
        out["frequencyErrorHz"]=lock.frequencyErrorHz;
        out["classificationScore"]=std::clamp(1-lock.frequencyErrorHz/std::max(1.,lock.deviationHz),.0,.99);
    } else {
        out["synchronization"]="carrier-clock";
        out["clockPpm"]=lock.clockPpm;
        out["phaseDeg"]=lock.phaseDeg;
        out["evmPercent"]=lock.evmPercent;
        out["classificationScore"]=std::clamp(1-lock.evmPercent*.018,.0,.99);
    }
}

void tryFrames(QVariantMap& row,std::span<const cf32> iq,double rate,double center,const SignalRequest& request) {
    const auto key=row["decoder"].toString();
    const auto hz=request.hz;
    if (!frameChecked(key) || !row["usable"].toBool()) return;
    const auto* m=module(key);
    auto selected=isolateSignal(iq,rate,hz-center,m->bandwidth,m->minimumRate,SnapshotEdges::FullWindow);
    if (selected.samples.empty()) return;
    NativeChannel decoder(m->kind);
    auto samples=std::span<const cf32>(selected.samples);
    const auto chunk=std::clamp<std::size_t>(std::size_t(selected.rate*.005),64,4096);
    while (!samples.empty()) {
        auto block=samples.first(std::min(samples.size(),chunk));
        RfBlockState clock;
        if (request.windowUtcMs) {
            const auto sec=selected.firstSeconds+(selected.samples.size()-samples.size())/selected.rate;
            clock.captureUtcNs=*request.windowUtcMs*1000000+std::llround(sec*1e9);
            clock.estimatedUtc=true; // block timestamp, not a symbol-edge estimate
        }
        decoder.feed(block,selected.rate,hz,m->bandwidth,clock);
        samples=samples.subspan(block.size());
    }
    const auto result=decoder.reading();
    auto trial=decodeEvidence(key,result.frames,result.rejected,decoder.failed());
    if (key=="adsb") {
        trial["pulseTrains"]=qulonglong(result.pulseTrains);
        auto reasons=row["reasons"].toStringList();
        if (result.pulseTrains || result.frames) {
            reasons<<"mode-s-preamble";
            if (!reasons.contains("pulses")) row["score"]=std::min(.98,row["score"].toDouble()+.22);
        } else if (reasons.contains("pulses")) {
            row["score"]=std::max(0.,row["score"].toDouble()-.22);
            reasons<<"pulse-mismatch";
        }
        row["reasons"]=reasons;
    }
    if (result.frames) {
        if (request.windowUtcMs) {
            std::uint64_t missed=0;
            const auto decoded=decoder.takeEvents(missed);
            QVariantList events;
            for (const auto& event:decoded) {
                if (events.size()>=512) break;
                auto fields=messageFields(event.message);
                fields["time"]=qint64(event.utcMs);
                fields["dbfs"]=event.dbfs;fields["hz"]=hz;
                fields["estimated"]=true;fields["kind"]=key;
                events<<fields;
            }
            row["trialEvents"]=events;
            if (missed || events.size()<qsizetype(decoded.size()))
                trial["omittedEvents"]=qulonglong(missed+decoded.size()-events.size());
        }
        trial["text"]=QString::fromStdString(result.text).left(512);
        if (!result.targets.empty()) {
            const auto& target=result.targets.back();
            trial["target"]=QString::fromStdString(target.station);
            if (target.latitude && target.longitude) {
                trial["lat"]=*target.latitude;
                trial["lon"]=*target.longitude;
            }
        }
    }
    row["trial"]=trial;
}
} // namespace

QVariantMap messageFields(const Message& m) {
    QVariantMap fields{{"id",QString::fromStdString(m.station)},{"detail",QString::fromStdString(m.text)}};
    if (!m.raw.empty()) fields["raw"]=QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(m.raw.data()),m.raw.size()).toHex().toUpper());
    if (m.latitude && m.longitude && std::abs(*m.latitude)<=90 && std::abs(*m.longitude)<=180) {
        fields["lat"]=*m.latitude;fields["lon"]=*m.longitude;
    }
    if (!m.traffic.call.empty()) fields["call"]=QString::fromStdString(m.traffic.call);
    if (m.traffic.shipType) fields["shipType"]=*m.traffic.shipType;
    if (m.telemetry) {
        fields["sequence"]=QString::fromStdString(m.telemetry->sequence);
        QVariantList channels;
        for (auto value:m.telemetry->analog) channels<<value;
        fields["analog"]=channels;
        fields["digital"]=QString::fromStdString(m.telemetry->digital);
    }
    if (m.traffic.altitudeFt) fields["altFt"]=*m.traffic.altitudeFt;
    if (m.traffic.speedKt) fields["speedKt"]=*m.traffic.speedKt;
    if (m.traffic.course) fields["course"]=*m.traffic.course;
    if (m.traffic.climbFpm) fields["climbFpm"]=*m.traffic.climbFpm;
    if (m.radial) fields["bearing"]=*m.radial;
    return fields;
}

QVariantMap decodeEvidence(const QString& key,std::uint64_t frames,
                           std::optional<std::uint64_t> rejected,bool failed) {
    const bool checked=frameChecked(key);
    const bool lines=key=="apt" || key=="wefax";
    QString state=key.isEmpty() ? "not-attempted" : failed ? "failed" : !frames ? "no-frames" :
                  checked ? "validated-frames" : lines ? "image-lines" : "decoder-output";
    // A conservative evidence index, not a calibrated posterior. A count from
    // a text, audio or measurement sink cannot prove protocol identity.
    double score=0;
    if (!key.isEmpty() && !failed && frames) {
        const double cap=checked ? .99 : lines ? .75 : .45;
        score=cap*(1.-1./(1.+double(frames)*(checked ? 2. : .25)));
        if (rejected) score*=double(frames)/(double(frames)+*rejected);
    }
    QVariantMap evidence{{"decoder",key},{"state",state},{"frames",qulonglong(frames)},
                         {"score",score},{"validated",checked && frames>0 && !failed}};
    if (rejected) evidence["rejected"]=qulonglong(*rejected);
    return evidence;
}

QVariantList protocolCandidates(const QVariantMap& a,const SignalRequest& request,double rate) {
    const auto modulation=a["modulation"].toString();
    const auto band=request.band.toUpper();
    const double baud=a["symbolRate"].toDouble(),width=a["occupiedHz"].toDouble();
    const bool fm=modulation=="FM",binary=modulation=="2-FSK" || modulation=="GMSK";
    const bool fsk=binary || modulation=="4-FSK";
    QVariantList rows;
    auto add=[&](const QString& key,bool context,bool shape,std::initializer_list<double> rates,
                 bool narrowEnough,bool distinctive=false) {
        auto* m=module(key);
        if (!m) return;
        const bool clock=baud>0 && std::any_of(rates.begin(),rates.end(),[&](double r){return std::abs(baud-r)<r*.055;});
        const bool apt=key=="apt" && a.contains("aptSubcarrier");
        if (!(context || clock || apt || (shape && narrowEnough && frameChecked(key)))) return;
        QStringList why;
        double score=0;
        if (context) {score+=distinctive ? .5 : .25;why<<"band";}
        if (shape) {score+=.22;why<<(key=="adsb" ? "pulses" : "modulation");}
        if (clock) {score+=.34;why<<"symbol-rate";}
        if (apt) {score+=.30;why<<"subcarrier-2400";}
        if (narrowEnough) {score+=.09;why<<"bandwidth";}
        if (baud>0 && rates.size() && !clock && !fm) {score-=.30;why<<"rate-mismatch";}
        if (!shape && modulation!="Unknown" && !clock) {score-=.20;why<<"shape-mismatch";}
        const bool available=request.available.contains(key);
        if (!available) why<<"unavailable";
        if (rate<m->minimumRate) why<<"sample-rate";
        rows.append(QVariantMap{{"decoder",key},{"label",QString::fromUtf8(m->label)},
            {"score",std::clamp(score,0.,.98)},{"reasons",why},{"minRate",m->minimumRate},
            {"width",m->bandwidth},{"usable",available && rate>=m->minimumRate}});
    };
    auto fits=[&](double lo,double hi){return width>=lo && width<=hi;};
    add("adsb",band.contains("ADS-B") || band.contains("MODE S"),
        a["pulsed"].toBool(),{},request.width>=250000,true);
    add("ais",band.contains("AIS"),binary || fm,{9600},fits(4500,26000),true);
    add("ax25",band.contains("APRS") || band.contains("AX.25") || band.contains("业余通信"),
        fm || binary,{1200},fits(2000,18000));
    add("rs41",band.contains("RS41"),binary,{4800},fits(3000,20000),true);
    add("apt",band.contains("APT") || band.contains("卫星下行"),fm,{},fits(12000,48000));
    add("psk31",band.contains("PSK31"),modulation=="BPSK",{31.25},fits(15,250));
    add("rtty",band.contains("RTTY"),fsk,{45.45,50,75,100},fits(80,1400));
    add("navtex",band.contains("NAVTEX"),fsk,{100},fits(100,1200));
    add("dsc_vhf",(band.contains("DSC") && request.hz>=30000000) || band.contains("海事"),
        fm || binary,{1200},fits(2000,20000));
    add("dsc_hf",band.contains("DSC") && request.hz<30000000,binary,{100},fits(80,1400));
    add("acars",band.contains("ACARS") || band.contains("航空语音"),modulation=="AM",{2400},fits(2000,18000));
    add("vor",band.contains("VOR"),modulation=="AM",{},fits(100,30000));
    add("ils",band.contains("ILS"),modulation=="AM",{},fits(100,12000));
    for (auto key:{"dmr","m17","p25p1","ysf"}) add(key,band.contains(QString(key).toUpper()),
                                                    modulation=="4-FSK",{4800},fits(4000,17000));
    std::stable_sort(rows.begin(),rows.end(),[](const QVariant& x,const QVariant& y) {
        return x.toMap()["score"].toDouble()>y.toMap()["score"].toDouble();
    });
    return rows;
}

QString selectDecoder(const QVariantList& candidates) {
    QString selected,validated;
    double first=0,second=0;
    bool distinctive=false;
    for (const auto& candidate:candidates) {
        const auto row=candidate.toMap();
        const auto key=row["decoder"].toString();
        const bool usable=row["usable"].toBool();
        if (usable && row["trial"].toMap()["validated"].toBool()) {
            if (!validated.isEmpty()) return {}; // distinct valid protocols in one window
            validated=key;
        }
        const double s=row["score"].toDouble();
        // Missing optional codecs must never turn a tie into a confident pick.
        if (s>first) {
            second=first;first=s;selected=usable ? key : QString{};
            const auto why=row["reasons"].toStringList();
            distinctive=why.contains("mode-s-preamble") || why.contains("subcarrier-2400") ||
                (why.contains("symbol-rate") && why.contains("modulation"));
        }
        else second=std::max(second,s);
    }
    if (!validated.isEmpty()) return validated;
    // Only consider bounded native trials for unattended use. Avoid selecting
    // a protocol by its band alone or arbitrarily breaking a near tie.
    if (distinctive && first>=.64 && first-second>=.14 && (frameChecked(selected) || selected=="apt")) return selected;
    return {};
}

QVariantMap identifySignal(std::span<const cf32> iq,double rate,double center,const SignalRequest& request) {
    const auto overlap=std::min(request.overlapSamples,iq.size());
    QVariantMap out{{"hz",request.hz},{"width",request.width},{"band",request.band},
        {"modulation","Unknown"},{"classificationScore",0.},{"synchronization","unlocked"},
        {"inputSamples",qulonglong(iq.size())},{"overlapSamples",qulonglong(overlap)},
        {"decode",decodeEvidence({},0)}};
    if (!(request.hz>0 && request.hz<1e10 && request.width>=10 && rate>=1000 && rate<=1e8 &&
          std::abs(request.hz-center)+.5*request.width<=rate*.5)) {
        out["error"]="outside-passband";return out;
    }
    // A short high-rate capture may contain fewer than 4096 samples after
    // full decimation. Keep extra time samples for the feature estimators.
    const double rateFloor=rate*std::min(1.,8192./std::max(1.,double(iq.size())));
    auto base=isolateSignal(iq,rate,request.hz-center,request.width,rateFloor);
    if (base.samples.size()<4096) {out["error"]="insufficient-samples";return out;}
    // A steady carrier in a previous observation can be slightly stronger
    // than a newly arrived packet. Map the fresh input boundary through the
    // decimator and keep at least one classifier block when the tail is short.
    const auto newAt=std::max(0.,overlap/rate-base.firstSeconds)*base.rate;
    const auto first=std::min(base.samples.size()-4096,std::size_t(std::ceil(newAt)));
    const auto size=std::min<std::size_t>(32768,base.samples.size()-first);
    // Compare overlapping time windows in linear power. Brief packets may
    // finish well before the end of the snapshot. All frame trials below
    // still use the full contiguous input, not just the feature window.
    const auto channel=std::span<const cf32>(base.samples);
    std::size_t begin=0;
    double best=-1;
    for (std::size_t pos=first;;pos=std::min(pos+size/2,channel.size()-size)) {
        double energy=0;
        for (auto value:channel.subspan(pos,size)) energy+=std::norm(value);
        if (!std::isfinite(energy)) {out["error"]="no-signal";return out;}
        if (energy>=best) {best=energy;begin=pos;}
        if (pos+size==channel.size()) break;
    }
    const auto x=channel.subspan(begin,size);
    double power=0,peak=0,fourth=0;
    for (auto v:x) {const double p=std::norm(v);power+=p;peak=std::max(peak,p);fourth+=p*p;}
    if (!(power>size*1e-12 && std::isfinite(power))) {out["error"]="no-signal";return out;}
    out["rate"]=base.rate;
    out["basebandStartSeconds"]=base.firstSeconds;
    out["featureOffsetSamples"]=qulonglong(begin);
    out["samples"]=int(size);
    out["dbfs"]=10*std::log10(power/size);
    // For complex Gaussian noise the fourth moment ratio approaches two.
    // One unusually high peak is common over 32k samples of quiet spectrum.
    out["pulsed"]=peak>8*power/size && fourth*size>3*power*power;
    auto classifier=std::make_unique<SignalClassifier>(base.rate);
    // The streaming classifier publishes a single 4096-sample result per
    // hop. Do not accidentally classify a silent tail or an idle hop.
    std::size_t feature=0;
    double strongest=-1;
    for (std::size_t pos=0;;pos=std::min(pos+2048,size-4096)) {
        double sum=0;
        for (auto value:x.subspan(pos,4096)) sum+=std::norm(value);
        if (sum>strongest) {feature=pos;strongest=sum;}
        if (pos+4096==size) break;
    }
    out["classifierOffsetSamples"]=qulonglong(begin+feature);
    classifier->process(x.data()+feature,4096);
    auto result=classifier->estimate();
    out["modulation"]=signalKindName(result.kind);
    out["classificationScore"]=result.confidence;
    out["occupiedHz"]=result.occupiedBandwidthHz;
    out["amplitudeCv"]=result.amplitudeVariation;
    out["frequencyRmsHz"]=result.frequencyVariationHz;
    auto symbols=x;
    if (out["pulsed"].toBool()) {
        VectorSettings detect;
        detect.burst=true;
        const auto burst=analyzeVector(x,base.rate,detect);
        if (burst.bursts && burst.end>burst.begin+288 && burst.end-burst.begin<size*3/4) {
            // Trim the two edge blocks of the energy detector. Run clock
            // recovery only on the burst. Power remains the window average.
            symbols=x.subspan(burst.begin+16,burst.end-burst.begin-32);
            out["burstOffsetSamples"]=qulonglong(begin+burst.begin+16);
            out["burstSamples"]=qulonglong(symbols.size());
            double amplitude=0,sum=0;
            for (auto z:symbols) {amplitude+=std::abs(z);sum+=std::norm(z);}
            if (amplitude>0) out["amplitudeCv"]=std::sqrt(std::max(0.,sum*symbols.size()/(amplitude*amplitude)-1));
        }
    }
    recover(symbols,base.rate,out);
    out["family"]=family(out);
    auto candidates=protocolCandidates(out,request,rate);
    int attempts=0;
    for (auto& item:candidates) {
        auto row=item.toMap();
        if (!row["usable"].toBool()) continue;
        if (std::abs(request.hz-center)+row["width"].toDouble()*.5>rate*.5) {
            row["usable"]=false;
            auto why=row["reasons"].toStringList();why<<"passband";row["reasons"]=why;
        } else if (request.trials && attempts<3 && frameChecked(row["decoder"].toString())) {
            tryFrames(row,iq,rate,center,request);
            if (row["decoder"]=="adsb" && row["reasons"].toStringList().contains("mode-s-preamble")) {
                out["modulation"]="PPM";out["family"]="pulsed";out["pulsed"]=true;
                out["symbolRate"]=1000000.;out["synchronization"]="pulse-pairs";
                out["classificationScore"]=row["trial"].toMap()["validated"].toBool() ? .98 : .72;
                // The period is inferred from the matched Mode S pattern.
                // Discard unrelated hypotheses from an incidental carrier.
                for (auto k:{"offsetHz","clockPpm","phaseDeg","carrierFraction","timingSymbols","deviationHz",
                             "frequencyErrorHz","bitsPreview","evmPercent","prefixSamples","subcarrierHz","timingSamples",
                             "symbols","sliceBaud","preambleBit"}) out.remove(k);
            }
            ++attempts;
        }
        item=row;
    }
    out["attempts"]=attempts;
    std::stable_sort(candidates.begin(),candidates.end(),[](const auto& x,const auto& y) {
        return x.toMap()["score"].toDouble()>y.toMap()["score"].toDouble();
    });
    const auto decoder=selectDecoder(candidates);
    out["decoder"]=decoder;
    out["decision"]=decoder.isEmpty() ? (candidates.empty() ? "unknown" : "review") :
                    request.trials ? "trial" : "suggestion";
    for (auto& item:candidates) {
        auto row=item.toMap();
        const auto events=row.take("trialEvents");
        item=row;
        if (decoder==row["decoder"].toString() && row.contains("trial")) {
            out["decode"]=row["trial"];
            if (row["trial"].toMap()["validated"].toBool()) {
                out["decision"]="validated";
                if (events.isValid()) out["trialEvents"]=events;
            }
        }
    }
    out["candidates"]=candidates;
    if (attempts && decoder.isEmpty()) {
        const bool conflicting=std::any_of(candidates.cbegin(),candidates.cend(),[](const auto& item) {
            return item.toMap().value("trial").toMap().value("validated").toBool();
        });
        auto evidence=decodeEvidence({},0);
        evidence["state"]=conflicting ? "ambiguous-frames" : "no-frames";
        evidence["attempts"]=attempts;out["decode"]=evidence;
    }
    return out;
}
} // namespace sdrx::radio
