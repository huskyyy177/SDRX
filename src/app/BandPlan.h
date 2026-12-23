#pragma once
#include "app/UiText.h"

#include "core/TuningLimits.h"
#include <QByteArray>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>
#include <atomic>
#include <QString>
#include <QVariantList>
#include <QVector>
#include <QXmlStreamReader>

#include <algorithm>
#include <cmath>
#include <utility>

namespace sdrx {

struct BandPlanEntry {
    double start = 0.0;
    double end = 0.0;
    QString name;
    QString mode;
    double bandwidth = 12500.0;
    double step = 1000.0;
    bool hasPreset = true;
    QString type;
};

// User-maintained entries can be imported, exported and applied as presets.
// Built-in display labels are kept separate from that database.
// Intervals are [start, end): adjacent bands do not both match their boundary.
class BandPlan {
public:
    static constexpr qsizetype maximumEntries = 10000;
    static constexpr qint64 maximumFileBytes = 8 * 1024 * 1024;
    static constexpr double maximumFrequency = 1.0e10;

    const QVector<BandPlanEntry>& entries() const { return entries_; }
    bool empty() const { return entries_.isEmpty(); }
    void clear() { entries_.clear(); maxEnd_.clear(); }
    bool remove(int index) {
        if (index < 0 || index >= entries_.size()) return false;
        entries_.removeAt(index);reindex();
        return true;
    }

    QVector<BandPlanEntry> matching(double frequency) const {
        QVector<BandPlanEntry> result;
        if (!std::isfinite(frequency)) return result;
        for (auto i=firstOverlap(frequency);i<entries_.size();++i) {
            const auto& entry=entries_[i];
            if (entry.start > frequency) break;
            if (frequency < entry.end) result.append(entry);
        }
        return result;
    }

    QVariantList toVariantList() const {
        QVariantList result;
        result.reserve(entries_.size());
        for (qsizetype i=0;i<entries_.size();++i) result.append(label(i));
        return result;
    }

    // Interval starts are sorted. Prefix maxima retain overlaps which begin
    // before the viewport. Dense views sample across the entire visible span.
    QVariantList visible(double left,double right,int limit) const {
        QVariantList result;
        if (!(right>left) || !std::isfinite(right-left) || limit<1) return result;
        limit=std::min(limit,200);
        QVector<qsizetype> indices;
        for (auto i=firstOverlap(left);i<entries_.size() && entries_[i].start<right;++i)
            if (entries_[i].end>left) indices.append(i);
        if (indices.size()>limit) {
            QVector<qsizetype> bins(limit,-1);
            for (auto i:indices) {
                const auto& e=entries_[i];
                const double middle=(std::max(e.start,left)+std::min(e.end,right))*.5;
                auto& best=bins[std::clamp(int((middle-left)/(right-left)*limit),0,limit-1)];
                if (best<0 || (e.hasPreset!=entries_[best].hasPreset ? e.hasPreset :
                    e.end-e.start<entries_[best].end-entries_[best].start)) best=i;
            }
            indices.clear();
            for (auto i:bins) if (i>=0) indices.append(i);
        }
        for (auto i:indices) result.append(label(i));
        return result;
    }
    static const QVariantList& referenceLabels() {
        // Common receiving uses in mainland China / ITU Region 3. Equal endpoints
        // mark a channel centre (e.g. ADS-B), not an allocated frequency interval.
        static const QVariantList labels = [] {
            struct Band { double lowMHz; double highMHz; const char* name; };
            // The time-standard interval, LEO downlinks and 23 cm reference
            // also appear in the project's local SDR++ Mainland China plan.
            static constexpr Band bands[] = {
                {0.1357, 0.1378, "2200 米业余通信"}, {0.5265, 1.6065, "中波 AM 广播"},
                {1.8, 2.0, "160 米业余通信"}, {2.3, 2.495, "120 米短波广播"},
                {2.5, 2.5, "BPM 标准授时"}, {3.2, 3.4, "90 米短波广播"}, {3.5, 3.9, "80 米业余通信"},
                {3.9, 4.0, "75 米短波广播"}, {4.75, 4.995, "60 米短波广播"},
                {5, 5, "BPM 标准授时"}, {5.005, 5.06, "60 米短波广播"}, {5.9, 6.2, "49 米短波广播"},
                {7.0, 7.2, "40 米业余通信"}, {7.2, 7.45, "41 米短波广播"},
                {9.4, 9.9, "31 米短波广播"}, {10, 10, "BPM 标准授时"}, {10.1, 10.15, "30 米业余通信"},
                {11.6, 12.1, "25 米短波广播"}, {13.57, 13.87, "22 米短波广播"},
                {14.0, 14.35, "20 米业余通信"}, {15, 15, "BPM 标准授时"}, {15.1, 15.8, "19 米短波广播"},
                {17.48, 17.9, "16 米短波广播"}, {18.068, 18.168, "17 米业余通信"},
                {18.9, 19.02, "15 米短波广播"}, {21.0, 21.45, "15 米业余通信"},
                {21.45, 21.85, "13 米短波广播"}, {24.89, 24.99, "12 米业余通信"},
                {24.99, 25.01, "标准频率与授时"}, {25.67, 26.1, "11 米短波广播"}, {28.0, 29.7, "10 米业余通信"},
                {50, 54, "6 米业余通信"}, {87.5, 108, "FM 调频广播"},
                {108, 118, "航空导航 · VOR / ILS"}, {118, 137, "航空语音"},
                {137, 138, "低轨卫星下行"}, {144, 146, "2 米业余通信"}, {156.025, 157.425, "海事 VHF"},
                {160.625, 162.025, "海事 VHF"}, {161.975, 161.975, "AIS 1 · 船舶识别"},
                {162.025, 162.025, "AIS 2 · 船舶识别"}, {406.21, 407.70, "共用对讲机"}, {409.75, 409.99, "公众对讲机"},
                {430, 440, "70 厘米业余通信"}, {470, 566, "地面电视广播"},
                {606, 702, "地面电视广播"}, {703, 733, "700 MHz 5G 上行"},
                {758, 788, "700 MHz 5G 下行"}, {1090, 1090, "航空监视 · ADS-B / Mode S"},
                {1240, 1300, "23 厘米业余通信"}, {1559, 1610, "卫星导航 · 北斗 / GPS"}, {2400, 2483.5, "2.4 GHz · Wi-Fi / 蓝牙"},
                {5150, 5350, "5 GHz 无线局域网"}, {5725, 5850, "5.8 GHz 无线局域网"},
            };
            QVariantList result;
            for (const auto& band : bands) {
                result.append(QVariantMap{{"start", std::round(band.lowMHz * 1e6)}, {"end", std::round(band.highMHz * 1e6)},
                    {"name", QString::fromUtf8(band.name)}, {"index", -1}, {"marker", band.lowMHz == band.highMHz}});
            }
            return result;
        }();
        return labels;
    }

    QByteArray toJson() const { return encode(entries_); }

    // Import is transactional: any malformed entry rejects the whole batch.
    // append=false replaces the database; append=true retains existing entries.
    bool importData(const QByteArray& bytes, QString* error = nullptr, bool append = false) {
        if (error) error->clear();
        if (bytes.size() > maximumFileBytes) return fail(error, uiText("频段数据库不得超过 8 MiB"));
        QByteArray data = bytes.trimmed();
        if (data.startsWith("\xEF\xBB\xBF")) data = data.mid(3).trimmed();
        if (data.isEmpty()) return fail(error, uiText("频段数据库为空"));
        QVector<BandPlanEntry> imported;
        const bool parsed = data.startsWith('<') ? parseXml(data, imported, error) : parseJson(data, imported, error);
        if (!parsed) return false;
        if (imported.size() + (append ? entries_.size() : 0) > maximumEntries)
            return fail(error, uiText("最多保存 10000 条频段记录"));
        if (append) imported += entries_;
        std::stable_sort(imported.begin(), imported.end(), [](const auto& left, const auto& right) {
            if (left.start != right.start) return left.start < right.start;
            if (left.end != right.end) return left.end < right.end;
            return left.name < right.name;
        });
        // Appending or expanding compact JSON can exceed the input byte limit.
        // Commit only databases whose own saved representation can be reloaded.
        if (encode(imported).size() > maximumFileBytes)
            return fail(error, uiText("合并后的频段数据库超过 8 MiB，无法保存"));
        entries_ = std::move(imported);reindex();
        return true;
    }

    bool loadFile(const QString& path, QString* error = nullptr, bool append = false) {
        if (error) error->clear();
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return fail(error, uiText("无法读取频段数据库：%1").arg(file.errorString()));
        if (file.size() > maximumFileBytes) return fail(error, uiText("频段数据库不得超过 8 MiB"));
        const QByteArray bytes = file.read(maximumFileBytes + 1);
        if (file.error() != QFileDevice::NoError) return fail(error, uiText("频段数据库读取失败：%1").arg(file.errorString()));
        return importData(bytes, error, append);
    }

    // A transfer can be cancelled until the atomic replacement begins.
    enum class WriteState { Preparing, Cancelled, Committing };
    bool saveFile(const QString& path, QString* error = nullptr, std::atomic<WriteState>* state=nullptr) const {
        if (error) error->clear();
        const QByteArray data = toJson();
        if (data.size() > maximumFileBytes) return fail(error, uiText("频段数据库不得超过 8 MiB"));
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return fail(error, uiText("无法写入频段数据库：%1").arg(file.errorString()));
        if (file.write(data)!=data.size()) return fail(error,uiText("保存频段数据库失败：%1").arg(file.errorString()));
        auto expected=WriteState::Preparing;
        if (state && !state->compare_exchange_strong(expected,WriteState::Committing)) {file.cancelWriting();return false;}
        if (!file.commit())
            return fail(error, uiText("保存频段数据库失败：%1").arg(file.errorString()));
        return true;
    }

private:
    static QByteArray encode(const QVector<BandPlanEntry>& entries) {
        QJsonArray bands;
        for (const auto& entry : entries) {
            QJsonObject row{{"start", entry.start}, {"end", entry.end}, {"name", entry.name}};
            if (entry.hasPreset) {
                row.insert("mode", entry.mode);
                row.insert("bandwidth", entry.bandwidth);
                row.insert("step", entry.step);
            } else {
                row.insert("type", entry.type);
            }
            bands.append(row);
        }
        return QJsonDocument(QJsonObject{{"format", "SDRX band plan"}, {"version", 1},
            {"referenceOnly", true}, {"bands", bands}}).toJson();
    }

    static bool fail(QString* error, const QString& text) {
        if (error) *error = text;
        return false;
    }

    static double defaultBandwidth(const QString& mode) {
        if (mode == "AM") return 10000.0;
        if (mode == "WFM") return 150000.0;
        if (mode == "USB" || mode == "LSB") return 2700.0;
        if (mode == "CW") return 500.0;
        if (mode == "DSB") return 6000.0;
        if (mode == "RAW") return 48000.0;
        return 12500.0;
    }

    static bool validate(BandPlanEntry& entry, qsizetype index, QString* error) {
        entry.name = entry.name.trimmed();
        entry.mode = entry.mode.trimmed().toUpper();
        if (entry.name.isEmpty() || entry.name.size() > 160 || entry.name.contains(QChar::Null))
            return fail(error, uiText("第 %1 条频段名称须为 1–160 个字符").arg(index + 1));
        if (!std::isfinite(entry.start) || !std::isfinite(entry.end) || entry.start < 0.0
            || entry.end > maximumFrequency || entry.end <= entry.start)
            return fail(error, uiText("第 %1 条频段须满足 0 ≤ 起点 < 终点 ≤ 10 GHz").arg(index + 1));
        if (!entry.hasPreset) {
            entry.type = entry.type.trimmed();
            if (entry.type.isEmpty() || entry.type.size() > 120 || entry.type.contains(QChar::Null))
                return fail(error, uiText("第 %1 条频段的类别无效").arg(index + 1));
            return true;
        }
        if (entry.mode != "NFM" && entry.mode != "AM" && entry.mode != "WFM" && entry.mode != "USB"
            && entry.mode != "LSB" && entry.mode != "CW" && entry.mode != "DSB" && entry.mode != "RAW")
            return fail(error, uiText("第 %1 条频段的解调模式不受支持：%2").arg(index + 1).arg(entry.mode));
        if (!std::isfinite(entry.bandwidth) || entry.bandwidth < 100.0 || entry.bandwidth > maximumBandwidth(kMaxSourceSampleRate))
            return fail(error, uiText("第 %1 条频段的带宽须介于 100 Hz 和 %2 MHz").arg(index + 1).arg(maximumBandwidth(kMaxSourceSampleRate) / 1e6));
        if (!std::isfinite(entry.step) || entry.step < 1.0 || entry.step > 100000000.0)
            return fail(error, uiText("第 %1 条频段的步进须介于 1 Hz 和 100 MHz").arg(index + 1));
        return true;
    }

    static bool parseJson(const QByteArray& data, QVector<BandPlanEntry>& result, QString* error) {
        QJsonParseError parseError;
        const auto document = QJsonDocument::fromJson(data, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject())
            return fail(error, uiText("频段 JSON 格式无效：%1").arg(parseError.errorString()));
        const auto root = document.object();
        const bool native = root.contains("format") || root.contains("version");
        if ((native && (root.value("format").toString() != "SDRX band plan" || root.value("version").toDouble(-1) != 1.0))
            || (!native && !root.value("name").isString()) || !root.value("bands").isArray())
            return fail(error, uiText("需要 SDRX band plan version 1，且 bands 必须为数组"));
        const auto bands = root.value("bands").toArray();
        if (bands.size() > maximumEntries) return fail(error, uiText("最多导入 10000 条频段记录"));
        for (qsizetype i = 0; i < bands.size(); ++i) {
            if (!bands[i].isObject()) return fail(error, uiText("第 %1 条频段必须为对象").arg(i + 1));
            const auto object = bands[i].toObject();
            if (object.value("type").isString() && !object.contains("mode") && !object.contains("bandwidth") && !object.contains("step")) {
                BandPlanEntry entry{object.value("start").toDouble(-1), object.value("end").toDouble(-1),
                    object.value("name").toString(), {}, 0, 0, false, object.value("type").toString()};
                if (!validate(entry, i, error)) return false;
                result.append(std::move(entry));
                continue;
            }
            if (!native || !object.value("start").isDouble() || !object.value("end").isDouble()
                || !object.value("name").isString() || !object.value("mode").isString()
                || !object.value("bandwidth").isDouble()
                || (object.contains("step") && !object.value("step").isDouble()))
                return fail(error, uiText("第 %1 条频段缺少有效的 start/end/name/mode/bandwidth 字段").arg(i + 1));
            BandPlanEntry entry{object.value("start").toDouble(), object.value("end").toDouble(),
                object.value("name").toString(), object.value("mode").toString(), object.value("bandwidth").toDouble(),
                object.value("step").toDouble(1000.0)};
            if (!validate(entry, i, error)) return false;
            result.append(std::move(entry));
        }
        return true;
    }

    static bool parseXml(const QByteArray& data, QVector<BandPlanEntry>& result, QString* error) {
        QXmlStreamReader xml(data);
        bool rootSeen = false;
        bool rootClosed = false;
        while (!xml.atEnd()) {
            const auto token = xml.readNext();
            if (token == QXmlStreamReader::DTD || token == QXmlStreamReader::EntityReference)
                return fail(error, uiText("频段 XML 不允许 DTD 或自定义实体"));
            if (token == QXmlStreamReader::StartElement) {
                if (!rootSeen) {
                    if (xml.name() != QStringLiteral("ArrayOfRangeEntry"))
                        return fail(error, uiText("需要 SDR# ArrayOfRangeEntry 频段 XML"));
                    rootSeen = true;
                    continue;
                }
                if (rootClosed || xml.name() != QStringLiteral("RangeEntry"))
                    return fail(error, uiText("频段 XML 包含不支持的元素：%1").arg(xml.name().toString()));
                if (result.size() >= maximumEntries) return fail(error, uiText("最多导入 10000 条频段记录"));
                const auto attributes = xml.attributes();
                bool validStart = false, validEnd = false, validBandwidth = true, validStep = true;
                BandPlanEntry entry;
                entry.start = attributes.value("minFrequency").toDouble(&validStart);
                entry.end = attributes.value("maxFrequency").toDouble(&validEnd);
                entry.mode = attributes.value("mode").toString().trimmed().toUpper();
                entry.bandwidth = attributes.hasAttribute("bandwidth")
                    ? attributes.value("bandwidth").toDouble(&validBandwidth) : defaultBandwidth(entry.mode);
                entry.step = attributes.hasAttribute("step") ? attributes.value("step").toDouble(&validStep) : 1000.0;
                entry.name = xml.readElementText(QXmlStreamReader::ErrorOnUnexpectedElement);
                if (xml.hasError()) break;
                if (!validStart || !validEnd || !validBandwidth || !validStep)
                    return fail(error, uiText("第 %1 条 XML 频段的数值字段无效").arg(result.size() + 1));
                if (!validate(entry, result.size(), error)) return false;
                result.append(std::move(entry));
            } else if (token == QXmlStreamReader::EndElement && xml.name() == QStringLiteral("ArrayOfRangeEntry")) {
                rootClosed = true;
            } else if (token == QXmlStreamReader::Characters && !xml.isWhitespace()) {
                return fail(error, uiText("频段 XML 的记录外包含无效文本"));
            }
        }
        if (xml.hasError() || !rootSeen || !rootClosed)
            return fail(error, uiText("频段 XML 格式无效（第 %1 行）：%2").arg(xml.lineNumber()).arg(xml.errorString()));
        return true;
    }

    QVariantMap label(qsizetype i) const {
            const auto& entry = entries_[i];
            return QVariantMap{{"index", i}, {"start", entry.start}, {"end", entry.end},
                {"startHz", entry.start}, {"endHz", entry.end}, {"name", entry.name},
                {"hasPreset", entry.hasPreset}, {"type", entry.type}, {"mode", entry.mode}, {"bandwidth", entry.bandwidth},
                {"bandwidthHz", entry.bandwidth}, {"step", entry.step}};
    }
    qsizetype firstOverlap(double left) const {
        return std::upper_bound(maxEnd_.cbegin(),maxEnd_.cend(),left)-maxEnd_.cbegin();
    }
    void reindex() {
        maxEnd_.resize(entries_.size());double highest=0;
        for (qsizetype i=0;i<entries_.size();++i) maxEnd_[i]=highest=std::max(highest,entries_[i].end);
    }
    QVector<double> maxEnd_;
    QVector<BandPlanEntry> entries_;
};

} // namespace sdrx
