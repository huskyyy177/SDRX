#pragma once
#include "app/UiText.h"

#include "core/SampleSource.h"
#include <QDir>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QString>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace sdrx {

struct SigMfMetadata {
    std::filesystem::path dataPath;
    RawIqSettings settings;
    bool hasCenterFrequency = false;
    struct Capture {
        std::uint64_t start = 0, header = 0, begin = 0, end = 0;
        std::optional<double> frequency;
        QString datetime;
        std::optional<RecordedRfAnchor> legacyAnchor;
        std::optional<std::int64_t> utcNs;
    };
    std::vector<Capture> captures;
    RecordingTimeline timeline;
    bool continuous = true;
    std::uint64_t fileBytes = 0;
    bool select(int index, unsigned channel) {
        if (channel >= settings.channels || index < -1 || index >= static_cast<int>(captures.size())) return false;
        if (index < 0 && !continuous) index = 0;
        if (!captures.empty()) {
            const auto& capture = captures[index >= 0 ? index : 0];
            settings.dataOffsetBytes = capture.begin;
            settings.trailingBytes = fileBytes - (index >= 0 ? capture.end : captures.back().end);
            hasCenterFrequency = capture.frequency.has_value();
            settings.centerFrequency = capture.frequency.value_or(0.0);
            settings.legacyAnchor=capture.legacyAnchor;
            settings.captureUtcNs=capture.utcNs;
            if (!settings.captureUtcNs && continuous) {
                for (const auto& stamped:captures) if (stamped.utcNs) {
                    const double delta=(double(capture.start)-double(stamped.start))*1.e9/settings.sampleRate;
                    if (std::abs(delta)<9.22e18 && std::abs(double(*stamped.utcNs)+delta)<9.22e18)
                        settings.captureUtcNs=*stamped.utcNs+std::llround(delta);
                    break;
                }
            }
        }
        settings.timeline.clear();
        const auto start=index<0 ? 0 : captures[std::size_t(index)].start-sampleOffset;
        const auto end=index<0 || std::size_t(index+1)>=captures.size()
            ? std::numeric_limits<std::uint64_t>::max() : captures[std::size_t(index+1)].start-sampleOffset;
        // A selected capture can begin in the middle of a continuous RF
        // state. Rebase that state without duplicating its original gap.
        if (continuous && start && !settings.legacyAnchor) {
            const auto next=std::lower_bound(timeline.begin(),timeline.end(),start,
                [](const RecordingEvent& e,std::uint64_t n){return e.offset<n;});
            if (next!=timeline.begin() && (next==timeline.end() || next->offset!=start)) {
                const auto& previous=*std::prev(next);
                const auto distance=start-previous.offset;
                settings.timeline.push_back({0,previous.sessionFrame+distance,advanceRf(previous.rf,distance,settings.sampleRate)});
            }
        }
        for (auto event:timeline) if (event.offset>=start && event.offset<end) {
            event.offset-=start; settings.timeline.push_back(std::move(event));
        }
        settings.channel = channel;
        return true;
    }
    // SigMF absolute sample numbering is not a physical byte offset.
    std::uint64_t sampleOffset = 0;
};

// Validate the complete layout before exposing either a contiguous recording or
// an individual capture. Sample indices count multichannel frames, not bytes.
inline bool loadSigMfMetadata(const QString& metadataPath, SigMfMetadata& result, QString* error = nullptr) {
    if (error) error->clear();
    const auto fail = [error](const QString& message) { if (error) *error = message; return false; };
    QFile metadata(metadataPath);
    if (!metadata.open(QIODevice::ReadOnly)) return fail(uiText("无法打开 SigMF 元数据文件"));
    constexpr qint64 maxMetadataBytes = 4 * 1024 * 1024;
    if (metadata.size() <= 0 || metadata.size() > maxMetadataBytes)
        return fail(uiText("SigMF 元数据必须非空且不超过 4 MiB"));
    const auto bytes = metadata.read(maxMetadataBytes + 1);
    if (bytes.size() != metadata.size() || bytes.size() > maxMetadataBytes)
        return fail(uiText("SigMF 元数据读取不完整或在读取期间变更"));
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(uiText("SigMF JSON 无效：%1").arg(parseError.errorString()));
    const auto root = document.object();
    if (!root.value("global").isObject() || !root.value("captures").isArray()
        || (root.contains("annotations") && !root.value("annotations").isArray()))
        return fail(uiText("SigMF 需要 global 对象和 captures 数组"));
    const auto global = root.value("global").toObject();
    const auto version = global.value("core:version");
    static const QRegularExpression supportedVersion(QStringLiteral("^1\\.[0-9]+\\.[0-9]+(?:[-+][0-9A-Za-z.-]+)?$"));
    if (!version.isString() || !supportedVersion.match(version.toString()).hasMatch())
        return fail(uiText("仅支持 SigMF 1.x 元数据；缺少或不支持 core:version"));
    const auto uintValue = [](const QJsonValue& value, std::uint64_t& out) {
        if (!value.isDouble()) return false;
        const auto integer = value.toInteger(-1);
        if (integer < 0 || value.toDouble() != static_cast<double>(integer)) return false;
        out = static_cast<std::uint64_t>(integer); return true;
    };
    SigMfMetadata parsed;
    parsed.settings.centerFrequency = 0.0;
    const auto format = global.value("core:datatype").toString();
    const auto* codec = iqFormat(format.toStdString());
    if (!codec) return fail(uiText("不支持此 SigMF 复数样本格式：%1").arg(format));
    parsed.settings.format = format.toStdString();
    const auto rate = global.value("core:sample_rate");
    if (!rate.isDouble() || !std::isfinite(rate.toDouble()) || rate.toDouble() < 1000.0 || rate.toDouble() > 100.0e6)
        return fail(uiText("SigMF core:sample_rate 必须在 1 kSa/s 至 100 MSa/s 范围内"));
    parsed.settings.sampleRate = rate.toDouble();
    if (global.contains("core:num_channels")) {
        std::uint64_t channels = 0;
        if (!uintValue(global.value("core:num_channels"), channels) || channels < 1 || channels > 64)
            return fail(uiText("SigMF 复数通道数必须介于 1 和 64"));
        parsed.settings.channels = static_cast<unsigned>(channels);
    }
    const unsigned bytesPerFrame = codec->bytes * 2 * parsed.settings.channels;
    if (global.contains("core:offset") && !uintValue(global.value("core:offset"), parsed.sampleOffset))
        return fail(uiText("SigMF core:offset 必须为非负整数"));
    if (global.contains("core:trailing_bytes")
        && !uintValue(global.value("core:trailing_bytes"), parsed.settings.trailingBytes))
        return fail(uiText("SigMF core:trailing_bytes 必须为非负整数"));
    if (global.contains("core:metadata_only") && !global.value("core:metadata_only").isBool())
        return fail(uiText("SigMF core:metadata_only 必须为布尔值"));
    if (global.contains("core:extensions")) {
        if (!global.value("core:extensions").isArray()) return fail(uiText("SigMF extensions 格式无效"));
        for (const auto value : global.value("core:extensions").toArray()) {
            if (!value.isObject()) return fail(uiText("SigMF extension 项必须为对象"));
            const auto extension = value.toObject();
            if (!extension.value("name").isString() || !extension.value("version").isString()
                || !extension.value("optional").isBool()) return fail(uiText("SigMF extension 声明不完整"));
            if (!extension.value("optional").toBool())
                return fail(uiText("无法导入要求扩展 %1 的 SigMF 文件").arg(extension.value("name").toString()));
        }
    }

    const QFileInfo metadataInfo(metadataPath);
    QString datasetName;
    if (global.contains("core:dataset")) {
        if (!global.value("core:dataset").isString()) return fail(uiText("SigMF core:dataset 必须为文件名"));
        datasetName = global.value("core:dataset").toString();
        static const QRegularExpression forbiddenName(QStringLiteral("[\\x00-\\x1f/\\\\:*?\"<>|]"));
        if (datasetName.isEmpty() || datasetName == "." || datasetName == ".."
            || forbiddenName.match(datasetName).hasMatch() || datasetName.endsWith(' ') || datasetName.endsWith('.'))
            return fail(uiText("SigMF 数据集必须是元数据同目录中的文件名"));
    } else {
        const QString suffix = QStringLiteral(".sigmf-meta");
        if (!metadataInfo.fileName().endsWith(suffix, Qt::CaseInsensitive))
            return fail(uiText("SigMF 元数据文件名需要 .sigmf-meta 后缀"));
        datasetName = metadataInfo.fileName().chopped(suffix.size()) + QStringLiteral(".sigmf-data");
    }
    const QFileInfo datasetInfo(metadataInfo.absoluteDir().filePath(datasetName));
    if (!datasetInfo.exists() || !datasetInfo.isFile()) {
        if (global.value("core:metadata_only").toBool())
            return fail(uiText("该 SigMF 仅含元数据，未提供 I/Q 样本"));
        return fail(uiText("找不到 SigMF 数据文件：%1").arg(datasetName));
    }
    if (datasetInfo.canonicalPath() != metadataInfo.canonicalPath())
        return fail(uiText("SigMF 数据文件必须位于元数据的同一目录"));

    const auto captures = root.value("captures").toArray();
    std::uint64_t previousStart = 0;
    qint64 initialGlobalDelta = 0;
    bool haveTimestamp = false;
    qint64 timestampSeconds = 0;
    double timestampFraction = 0.0;
    std::uint64_t timestampStart = 0;
    bool first = true;
    for (const auto value : captures) {
        if (!value.isObject()) return fail(uiText("SigMF capture 项必须为对象"));
        const auto capture = value.toObject();
        std::uint64_t start = 0, headerBytes = 0, globalIndex = 0;
        if (!uintValue(capture.value("core:sample_start"), start) || start < parsed.sampleOffset)
            return fail(uiText("SigMF capture 起点无效或小于 core:offset"));
        if ((first && start != parsed.sampleOffset) || (!first && start <= previousStart))
            return fail(uiText("SigMF capture 必须从首个样本开始并按起点递增"));
        if (capture.contains("core:sample_rate"))
            return fail(uiText("不支持 capture 内改变采样率的 SigMF 文件"));
        if (capture.contains("core:header_bytes") && !uintValue(capture.value("core:header_bytes"), headerBytes))
            return fail(uiText("SigMF capture header_bytes 无效"));
        if (!first && headerBytes != 0)
            parsed.continuous = false;
        if (first) parsed.settings.dataOffsetBytes = headerBytes;
        globalIndex = start;
        if (capture.contains("core:global_index") && !uintValue(capture.value("core:global_index"), globalIndex))
            return fail(uiText("SigMF capture global_index 无效"));
        const auto delta = static_cast<qint64>(globalIndex) - static_cast<qint64>(start);
        if (first) initialGlobalDelta = delta;
        else if (delta != initialGlobalDelta)
            parsed.continuous = false;
        std::optional<std::int64_t> utcNs;
        if (capture.contains("core:datetime")) {
            static const QRegularExpression timestampPattern(
                QStringLiteral("^(\\d{4}-\\d{2}-\\d{2}T\\d{2}:\\d{2}:\\d{2})(?:\\.(\\d+))?Z$"));
            const auto datetime = capture.value("core:datetime");
            const auto match = timestampPattern.match(datetime.toString());
            if (!datetime.isString() || !match.hasMatch())
                return fail(uiText("SigMF datetime 必须是有效的 UTC 时间戳"));
            const auto seconds = QDateTime::fromString(match.captured(1) + 'Z', Qt::ISODate);
            if (!seconds.isValid()) return fail(uiText("SigMF datetime 日期或时间无效"));
            if (std::abs(seconds.toSecsSinceEpoch())<=9223372035LL) {
                utcNs=seconds.toSecsSinceEpoch()*1000000000LL+match.captured(2).left(9).leftJustified(9,'0').toLongLong();
            }
            const double fraction = match.captured(2).isEmpty() ? 0.0 : (QStringLiteral("0.") + match.captured(2)).toDouble();
            if (haveTimestamp) {
                // Subtract integer seconds before converting, retaining sub-ms
                // precision even for timestamps many decades from the epoch.
                const double actual = static_cast<double>(seconds.toSecsSinceEpoch() - timestampSeconds)
                    + fraction - timestampFraction;
                const double expected = static_cast<double>(start - timestampStart) / parsed.settings.sampleRate;
                // Permit timestamp rounding up to 1 ms; larger gaps are unsupported.
                if (std::abs(actual - expected) > std::max(0.001, 1.0 / parsed.settings.sampleRate) + 1e-9)
                    parsed.continuous = false;
            } else {
                haveTimestamp = true; timestampSeconds = seconds.toSecsSinceEpoch();
                timestampFraction = fraction; timestampStart = start;
            }
        }
        const bool hasFrequency = capture.contains("core:frequency");
        double frequency = 0.0;
        if (hasFrequency) {
            const auto field = capture.value("core:frequency");
            frequency = field.toDouble();
            if (!field.isDouble() || !std::isfinite(frequency) || frequency < 0.0 || frequency > 100.0e9)
                return fail(uiText("SigMF capture 中心频率无效"));
        }
        if (first) {
            parsed.hasCenterFrequency = hasFrequency;
            parsed.settings.centerFrequency = frequency;
        } else if (hasFrequency != parsed.hasCenterFrequency || frequency != parsed.settings.centerFrequency)
            parsed.continuous = false;
        parsed.captures.push_back({start, headerBytes, 0, 0, hasFrequency ? std::optional<double>(frequency) : std::nullopt, capture.value("core:datetime").toString()});
        parsed.captures.back().utcNs=utcNs;
        if (capture.contains("sdrx:device_time_ns")) {
            bool valid=false;
            RecordedRfAnchor anchor;
            anchor.deviceTimeNs=capture.value("sdrx:device_time_ns").toString().toLongLong(&valid);
            if (valid && (!capture.contains("sdrx:block_sample_offset") ||
                     uintValue(capture.value("sdrx:block_sample_offset"),anchor.blockOffset)))
                parsed.captures.back().legacyAnchor=anchor;
        }
        previousStart = start; first = false;
    }
    const auto fileSize = static_cast<std::uint64_t>(datasetInfo.size());
    if (parsed.settings.trailingBytes > fileSize) return fail(uiText("SigMF 尾部长度超出数据范围"));
    const auto limit = fileSize - parsed.settings.trailingBytes;
    if (parsed.captures.empty()) parsed.captures.push_back({parsed.sampleOffset});
    std::uint64_t cursor = 0;
    for (std::size_t i = 0; i < parsed.captures.size(); ++i) {
        auto& capture = parsed.captures[i];
        if (capture.header > limit - cursor) return fail(uiText("SigMF 头部长度超出数据范围"));
        capture.begin = cursor + capture.header;
        const auto available = limit - capture.begin;
        if (i + 1 == parsed.captures.size()) {
            if (!available || available % bytesPerFrame) return fail(uiText("SigMF 数据为空或包含不完整的 I/Q 样本"));
            capture.end = limit;
        } else {
            const auto frames = parsed.captures[i + 1].start - capture.start;
            if (frames > available / bytesPerFrame) return fail(uiText("SigMF capture 起点超出数据文件样本范围"));
            capture.end = capture.begin + frames * bytesPerFrame;
        }
        cursor = capture.end;
    }
    const auto& last=parsed.captures.back();
    const auto frames=last.start-parsed.sampleOffset+(last.end-last.begin)/bytesPerFrame;
    const auto eventBytes=QJsonDocument(root["annotations"].toArray()).toJson(QJsonDocument::Compact);
    if (!decodeTimeline(std::string_view(eventBytes.constData(),std::size_t(eventBytes.size())),parsed.timeline,parsed.sampleOffset,frames))
        return fail(uiText("SigMF 的 SDRX 事件时间线无效"));
    parsed.fileBytes = fileSize;
    if (!parsed.select(-1, 0)) return fail(uiText("SigMF capture 无效"));
#ifdef _WIN32
    parsed.dataPath = std::filesystem::path(datasetInfo.absoluteFilePath().toStdWString());
#else
    parsed.dataPath = std::filesystem::path(datasetInfo.absoluteFilePath().toStdString());
#endif
    result = std::move(parsed); return true;
}

} // namespace sdrx
