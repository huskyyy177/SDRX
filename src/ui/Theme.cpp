#include "ui/Theme.h"

#include <QFont>
#include <QFontDatabase>

#include <algorithm>
#include <cmath>

namespace sdrx {
namespace {
const QStringList& systemFontFamilies() {
    static const QStringList families = [] {
        auto list = QFontDatabase::families();
        list.sort(Qt::CaseInsensitive);
        return list;
    }();
    return families;
}
}

QStringList Theme::fontFamilies() const { return systemFontFamilies(); }

QString Theme::installedFontFamily(const QString& requested) {
    if (requested.isEmpty()) return {};
    for (const auto& family : systemFontFamilies()) {
        if (family.compare(requested, Qt::CaseInsensitive) == 0) return family;
    }
    return {};
}

void Theme::setFontFamily(const QString& requested) {
    if (requestedFontFamily_ == requested) return;
    requestedFontFamily_ = requested;
    const QString selected = installedFontFamily(requested);
    if (selectedFontFamily_ == selected) return;
    selectedFontFamily_ = selected;
    fontSans_ = selected.isEmpty() ? automaticFont_ : selected;
    emit fontChanged();
}

namespace {
QColor blend(const QColor& a, const QColor& b, double amount) {
    return QColor::fromRgbF(std::lerp(a.redF(), b.redF(), amount),
                            std::lerp(a.greenF(), b.greenF(), amount),
                            std::lerp(a.blueF(), b.blueF(), amount));
}
double luminance(const QColor& color) {
    const auto linear = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF()) + 0.0722 * linear(color.blueF());
}
double contrast(const QColor& a, const QColor& b) {
    const auto [low, high] = std::minmax({luminance(a), luminance(b)});
    return (high + 0.05) / (low + 0.05);
}
}

QColor Theme::accent() const {
    if (!customAccent_.isValid()) return ink("#62D9C8", "#00675D");
    const QColor against = surfaceAlt();
    const QColor pole = preset_ == 0 ? QColor(Qt::white) : QColor(Qt::black);
    double amount = 0.0;
    QColor color = customAccent_;
    while (contrast(color, against) < 4.5 && amount < 1.0) {
        amount = std::min(1.0, amount + 0.05);
        color = blend(customAccent_, pole, amount);
    }
    return color;
}
QColor Theme::accentSoft() const { return blend(surface(), accent(), preset_ == 0 ? 0.19 : 0.15); }
QColor Theme::textOn(const QColor& color) const {
    return luminance(color) > 0.179 ? QColor(Qt::black) : QColor(Qt::white);
}
void Theme::setAppearance(int preset, const QColor& accent) {
    preset = std::clamp(preset, 0, 1);
    if (preset_ == preset && customAccent_ == accent) return;
    preset_ = preset;
    customAccent_ = accent;
    emit colorsChanged();
}

void Theme::setUiScale(double scale) {
    if (!std::isfinite(scale)) return;
    scale = std::clamp(scale, 1.0, 1.5);
    if (std::abs(scale - uiScale_) < 0.001) return;
    uiScale_ = scale;
    emit scaleChanged();
}

Theme::Theme(QObject* parent) : QObject(parent) {
    const auto& families = systemFontFamilies();

    const QStringList sansCandidates = {
        "Microsoft YaHei UI", "Microsoft YaHei", "Noto Sans CJK SC", "Segoe UI", "Arial"};
    for (const QString& candidate : sansCandidates) {
        if (families.contains(candidate, Qt::CaseInsensitive)) {
            fontSans_ = candidate;
            break;
        }
    }
    if (fontSans_.isEmpty()) {
        fontSans_ = QFontDatabase::systemFont(QFontDatabase::GeneralFont).family();
    }
    automaticFont_ = fontSans_;

    const QStringList monoCandidates = {
        "Cascadia Mono", "Cascadia Code", "JetBrains Mono", "Consolas", "Courier New"};
    for (const QString& candidate : monoCandidates) {
        if (families.contains(candidate, Qt::CaseInsensitive)) {
            fontMono_ = candidate;
            break;
        }
    }
    if (fontMono_.isEmpty()) {
        fontMono_ = QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
    }
}

} // namespace sdrx

