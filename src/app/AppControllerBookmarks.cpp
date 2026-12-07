#include "app/UiText.h"
#include "app/AppController.h"
#include "app/AppControllerUtils.h"
#include "app/BookmarkCsv.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <cmath>
#include <utility>

namespace sdrx {
using controller_detail::qstr;

namespace {
QVariantMap bookmarkFields(const Bookmark& item) {
    return {{"name", qstr(item.name)}, {"frequency", item.frequency}, {"mode", qstr(item.mode)}, {"bandwidth", item.bandwidth},
            {"group", qstr(item.group)}, {"offsetHz", item.offsetHz}, {"favorite", item.favorite},
            {"showOnSpectrum", item.showOnSpectrum}};
}
bool validBookmarkOffset(const Bookmark& item) {
    return std::isfinite(item.offsetHz) && std::abs(item.offsetHz) <= kMaxConverterShiftHz
        && validReceiveFrequency(item.targetFrequency());
}
}

QVariantList AppController::bookmarks() const {
    QVariantList list;
    for (const auto& item : config_.bookmarks) list << bookmarkFields(item);
    return list;
}
void AppController::addBookmark(const QString& name) {
    if (config_.bookmarks.size() >= 1000) { emit errorOccurred(uiText("最多保存 1000 个收藏频率")); return; }
    const QString label = name.trimmed().isEmpty() ? formatFrequency(activeFrequency()) : name.trimmed().left(120);
    config_.bookmarks.push_back({label.toStdString(), activeFrequency(), demodModes().value(activeMode()).toStdString(), activeBandwidth()});
    emit bookmarksChanged(); scheduleSave();
}
bool AppController::renameBookmark(int index, const QString& name) {
    if (index < 0 || index >= static_cast<int>(config_.bookmarks.size())) return false;
    const auto label = name.trimmed();
    if (label.isEmpty() || label.size() > 120 || label.contains(QChar::Null)) {
        emit errorOccurred(uiText("收藏名称须为 1 至 120 个字符"));
        return false;
    }
    config_.bookmarks[static_cast<std::size_t>(index)].name = label.toStdString();
    emit bookmarksChanged();
    scheduleSave();
    return true;
}
bool AppController::saveBookmark(int index, const QString& name, const QString& group, const QString& frequency,
                                 const QString& offsetHz, const QString& mode, const QString& bandwidthHz,
                                 bool favorite, bool showOnSpectrum) {
    if (index < -1 || index >= static_cast<int>(config_.bookmarks.size())) return false;
    if (index == -1 && config_.bookmarks.size() >= 1000) {
        emit errorOccurred(uiText("最多保存 1000 个频率"));
        return false;
    }
    bool offsetOk = false, bandwidthOk = false;
    Bookmark item;
    item.offsetHz = offsetHz.trimmed().toDouble(&offsetOk);
    item.bandwidth = bandwidthHz.trimmed().toDouble(&bandwidthOk);
    const auto label = name.trimmed();
    const auto groupName = group.trimmed();
    if (label.isEmpty() || label.size() > 120 || label.contains(QChar::Null)
        || groupName.size() > 80 || groupName.contains(QChar::Null)
        || !parseFrequency(frequency, &item.frequency) || !offsetOk || !validBookmarkOffset(item)
        || !bandwidthOk || !std::isfinite(item.bandwidth) || item.bandwidth < 100.0
        || item.bandwidth > maximumBandwidth(kMaxSourceSampleRate) || !demodModes().contains(mode)) {
        emit errorOccurred(uiText("频率条目无效。请检查名称、频率、偏移和带宽（Hz）"));
        return false;
    }
    item.name = label.toStdString();
    item.group = groupName.toStdString();
    item.mode = mode.toStdString();
    item.favorite = favorite;
    item.showOnSpectrum = showOnSpectrum;
    if (index == -1) config_.bookmarks.push_back(std::move(item));
    else config_.bookmarks[static_cast<std::size_t>(index)] = std::move(item);
    emit bookmarksChanged();
    scheduleSave();
    return true;
}
void AppController::setBookmarkFavorite(int index, bool favorite) {
    if (index < 0 || index >= static_cast<int>(config_.bookmarks.size())) return;
    config_.bookmarks[static_cast<std::size_t>(index)].favorite = favorite;
    emit bookmarksChanged();
    scheduleSave();
}
void AppController::removeBookmark(int index) {
    if (index < 0 || index >= static_cast<int>(config_.bookmarks.size())) return;
    config_.bookmarks.erase(config_.bookmarks.begin() + index);
    if (config_.scan.mode == 0 && config_.bookmarks.empty()) setScanning(false); emit bookmarksChanged(); scheduleSave();
}
void AppController::recallBookmark(int index) {
    if (index < 0 || index >= static_cast<int>(config_.bookmarks.size())) return;
    if (scanning_) setScanning(false);
    const auto& item = config_.bookmarks[static_cast<std::size_t>(index)];
    applyActivePreset(item.targetFrequency(), item.mode, item.bandwidth);
}
bool AppController::exportBookmarks(const QUrl& url) {
    if (!url.isLocalFile()) return false;
    QJsonArray array;
    for (const auto& item : config_.bookmarks) array.append(QJsonObject::fromVariantMap(bookmarkFields(item)));
    const QByteArray data = url.toLocalFile().endsWith(".csv", Qt::CaseInsensitive) ? bookmark_csv::encode(array)
        : QJsonDocument(QJsonObject{{"format", "SDRX memories"}, {"version", 1}, {"bookmarks", array}}).toJson();
    QSaveFile file(url.toLocalFile());
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) { emit errorOccurred(uiText("收藏导出失败，请检查目标目录")); return false; }
    return true;
}
bool AppController::importBookmarks(const QUrl& url) {
    if (!url.isLocalFile()) return false;
    QFile file(url.toLocalFile());
    if (!file.open(QIODevice::ReadOnly) || file.size() > 4 * 1024 * 1024) { emit errorOccurred(uiText("无法读取收藏文件，或文件大于 4 MB")); return false; }
    const auto bytes = file.readAll();
    QJsonValue payload;
    if (url.toLocalFile().endsWith(".csv", Qt::CaseInsensitive)) {
        QJsonArray entries;
        QString error;
        if (!bookmark_csv::decode(bytes, entries, error)) { emit errorOccurred(error); return false; }
        payload = entries;
    } else {
        QJsonParseError error;
        const auto document = QJsonDocument::fromJson(bytes, &error);
        if (error.error != QJsonParseError::NoError) { emit errorOccurred(uiText("收藏 JSON 格式无效")); return false; }
        payload = document.isArray() ? QJsonValue(document.array()) : document.object().value("bookmarks");
    }
    const bool upstream = payload.isObject();
    const auto named = payload.toObject();
    const auto array = payload.toArray();
    const qsizetype size = upstream ? named.size() : array.size();
    if (size == 0 || size > 1000) {
        emit errorOccurred(uiText("收藏文件须包含 1 至 1000 项")); return false;
    }
    static const QStringList upstreamModes{"NFM", "WFM", "AM", "DSB", "USB", "CW", "LSB", "RAW"};
    std::vector<Bookmark> imported;
    auto it = named.begin();
    for (qsizetype i = 0; i < size; ++i) {
        const auto object = upstream ? it.value().toObject() : array.at(i).toObject();
        const double frequency = object.value("frequency").toDouble(-1);
        const double bandwidth = object.value("bandwidth").toDouble(upstream || object.contains("bandwidth") ? -1 : 12500);
        const auto modeValue = object.value("mode");
        const QString mode = upstream ? upstreamModes.value(modeValue.toInt(-1))
            : modeValue.toString(modeValue.isUndefined() ? QStringLiteral("NFM") : QString{}).toUpper();
        const QString name = upstream ? it.key() : object.value("name").toString(formatFrequency(frequency));
        if (!std::isfinite(frequency) || frequency < 1 || frequency >= 1e10 || !std::isfinite(bandwidth)
            || bandwidth < 100 || bandwidth > maximumBandwidth(kMaxSourceSampleRate) || !demodModes().contains(mode)
            || name.trimmed().isEmpty() || name.contains(QChar::Null)) {
            emit errorOccurred(uiText("第 %1 项收藏无效，已取消导入").arg(i + 1)); return false;
        }
        Bookmark entry{name.trimmed().left(120).toStdString(), frequency, mode.toStdString(), bandwidth};
        entry.group = object.value("group").toString().trimmed().left(80).toStdString();
        entry.offsetHz = object.value("offsetHz").toDouble();
        entry.favorite = object.value("favorite").toBool(true);
        entry.showOnSpectrum = object.value("showOnSpectrum").toBool(true);
        if (!validBookmarkOffset(entry) || entry.group.find('\0') != std::string::npos) {
            emit errorOccurred(uiText("第 %1 项的偏移或分组无效").arg(i + 1));
            return false;
        }
        imported.push_back(std::move(entry));
        if (upstream) ++it;
    }
    if (config_.bookmarks.size() + imported.size() > 1000) { emit errorOccurred(uiText("导入后将超过 1000 个收藏频率")); return false; }
    config_.bookmarks.insert(config_.bookmarks.end(), imported.begin(), imported.end()); emit bookmarksChanged(); scheduleSave(); return true;
}
} // namespace sdrx
