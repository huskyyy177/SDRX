#include "core/RecordingTimeline.h"
#include <QJsonDocument>
#include <QDateTime>
#include <QTimeZone>
#include <QJsonArray>
#include <QJsonObject>
#include <algorithm>
#include <cmath>
#include <limits>

namespace sdrx {
std::string captureIsoUtc(std::int64_t ns) {
    const auto sec=ns/1'000'000'000-(ns%1'000'000'000<0);
    const auto frac=(ns%1'000'000'000+1'000'000'000)%1'000'000'000;
    return (QDateTime::fromSecsSinceEpoch(sec,QTimeZone::utc()).toString("yyyy-MM-dd'T'hh:mm:ss.")+
        QString::number(frac).rightJustified(9,'0')+'Z').toStdString();
}
std::string encodeTimeline(std::span<const RecordingEvent> events) {
    QJsonArray array;
    for (const auto& event:events) {
        const auto& rf=event.rf;
        const auto& gap=rf.gap;
        QJsonObject state{{"version",1},{"session_frame",qint64(event.sessionFrame)},
            {"source_index_exact",rf.indexExact},{"revision",qint64(rf.revision)},{"block",qint64(rf.sequence)},
            {"center_hz",rf.centerHz},{"ppm",rf.ppm},{"automatic_gain",rf.automaticGain},
            {"iq_correction",rf.processing.correction},{"invert_spectrum",rf.processing.invertSpectrum},{"remove_dc",rf.processing.removeDc},
            {"gap_mask",qint64(gap.reasons)},{"gap_reason",QString::fromStdString(gap.names())},
            {"known_lost_samples",qint64(gap.samples)},{"unknown_length",gap.unknown},{"lost_frames",qint64(gap.frames)},
            {"writer_dropped",qint64(event.writerDropped)}};
        if (rf.deviceTimeNs) state.insert("device_time_ns",QString::number(*rf.deviceTimeNs));
        if (rf.estimatedTuning) state.insert("estimated_tuning",true);
        if (rf.captureUtcNs) {
            state.insert("capture_utc_ns",QString::number(*rf.captureUtcNs));
            state.insert("estimated_utc",rf.estimatedUtc);
        }
        if (rf.sourceIndex) state.insert("source_index",qint64(*rf.sourceIndex));
        if (rf.gainDb) state.insert("gain_db",*rf.gainDb);
        array.append(QJsonObject{{"core:sample_start",qint64(event.offset)},
            {"core:label",event.writerDropped ? "SDRX writer loss" : gap ? "SDRX input boundary" : "SDRX RF state"},
            {"sdrx:rf",state}});
    }
    return QJsonDocument(array).toJson(QJsonDocument::Compact).toStdString();
}
bool decodeTimeline(std::string_view json,RecordingTimeline& events,std::uint64_t first,std::uint64_t frames) {
    if (json.size()>4*1024*1024) return false;
    auto doc=QJsonDocument::fromJson(QByteArray::fromRawData(json.data(),qsizetype(json.size())));
    if (!doc.isArray()) return false;
    RecordingTimeline result;
    for (const auto item:doc.array()) {
        const auto row=item.toObject();
        if (!row.contains("sdrx:rf")) continue;
        const auto v=row["sdrx:rf"].toObject();
        const auto start=row["core:sample_start"].toInteger(-1);
        if (v["version"].toInt()!=1 || start<0 || std::uint64_t(start)<first || std::uint64_t(start)-first>frames ||
            result.size()>=maxRecordingEvents+1) return false;
        RecordingEvent e;
        e.offset=std::uint64_t(start)-first;
        if (!result.empty() && result.back().offset>=e.offset) return false;
        auto& rf=e.rf;
        const auto u=[&](const char* key,std::uint64_t& out) {
            auto n=v[key].toInteger(-1);
            if (n<0) return false;
            out=std::uint64_t(n); return true;
        };
        std::uint64_t mask=0;
        if (!u("session_frame",e.sessionFrame) || !u("block",rf.sequence) || !u("revision",rf.revision) ||
            !u("gap_mask",mask) || mask>8191 || !u("known_lost_samples",rf.gap.samples) ||
            !u("lost_frames",rf.gap.frames) || !u("writer_dropped",e.writerDropped)) return false;
        if (v.contains("source_index")) {
            std::uint64_t n=0;
            if (!u("source_index",n)) return false;
            rf.sourceIndex=n;
        }
        if (v.contains("device_time_ns")) {
            bool ok=false;
            rf.deviceTimeNs=v["device_time_ns"].toString().toLongLong(&ok);
            if (!ok) return false;
        }
        if (v.contains("capture_utc_ns")) {
            bool ok=false;
            rf.captureUtcNs=v["capture_utc_ns"].toString().toLongLong(&ok);
            if (!ok) return false;
            rf.estimatedUtc=v["estimated_utc"].toBool();
        }
        rf.estimatedTuning=v["estimated_tuning"].toBool();
        rf.gap.reasons=std::uint32_t(mask);
        rf.gap.unknown=v["unknown_length"].toBool();
        rf.indexExact=v["source_index_exact"].toBool();
        if (!v["ppm"].isDouble() || !v["center_hz"].isDouble()) return false;
        rf.ppm=v["ppm"].toDouble(); rf.centerHz=v["center_hz"].toDouble();
        if (!(std::abs(rf.ppm)<=1000.) || !(rf.centerHz>=0 && rf.centerHz<=1.e11)) return false;
        rf.automaticGain=v["automatic_gain"].toBool();
        if (v["gain_db"].isDouble()) rf.gainDb=v["gain_db"].toDouble();
        rf.processing={v["iq_correction"].toBool(),v["invert_spectrum"].toBool(),v["remove_dc"].toBool()};
        result.push_back(e);
    }
    events=std::move(result);
    return true;
}
RfBlockState advanceRf(RfBlockState rf,std::uint64_t frames,double rate) {
    if (!frames) return rf;
    rf.gap={};
    if (rf.sourceIndex) {
        if (frames>std::numeric_limits<std::uint64_t>::max()-*rf.sourceIndex) rf.sourceIndex.reset();
        else *rf.sourceIndex+=frames;
    }
    for (auto clock:{&rf.deviceTimeNs,&rf.captureUtcNs,&rf.playbackNs}) if (*clock) {
        const auto ns=double(frames)*1.e9/rate;
        if (!(ns>=0 && ns<9.22e18) || **clock>std::numeric_limits<std::int64_t>::max()-std::llround(ns))
            clock->reset();
        else **clock+=std::llround(ns);
    }
    return rf;
}
namespace {
auto after(std::span<const RecordingEvent> timeline,std::uint64_t offset) {
    return std::upper_bound(timeline.begin(),timeline.end(),offset,
        [](auto index,const RecordingEvent& e){return index<e.offset;});
}
}
std::optional<RfBlockState> rfAt(std::span<const RecordingEvent> timeline,std::uint64_t offset,double rate) {
    const auto following=after(timeline,offset);
    if (following==timeline.begin()) return {};
    const auto& event=*std::prev(following);
    return advanceRf(event.rf,offset-event.offset,rate);
}
std::size_t beforeNextEvent(std::span<const RecordingEvent> events,std::uint64_t offset,std::size_t count) {
    const auto next=after(events,offset);
    return next==events.end() ? count : std::min<std::uint64_t>(count,next->offset-offset);
}
} // namespace sdrx
