#pragma once

#include <QRegularExpression>
#include <cmath>

#include "core/ReceiverEngine.h"
#include "core/TuningLimits.h"
#include <QString>

#include <algorithm>
#include <filesystem>
#include <string>
#include <utility>

namespace sdrx::controller_detail {

inline bool tryParseSampleRate(const QString& text, double& hz) {
    static const QRegularExpression expression(QStringLiteral(R"(^\s*([+]?(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+))\s*(M|k)?(?:Sa/s|S/s|Hz)?\s*$)"),
                                               QRegularExpression::CaseInsensitiveOption);
    const auto match = expression.match(text);
    if (!match.hasMatch()) return false;
    bool ok = false;
    hz = match.captured(1).toDouble(&ok);
    if (match.captured(2).compare("m", Qt::CaseInsensitive) == 0) hz *= 1e6;
    else if (!match.captured(2).isEmpty()) hz *= 1e3;
    return ok && std::isfinite(hz);
}

inline std::filesystem::path fsPath(const QString& value) {
#ifdef _WIN32
    return std::filesystem::path(value.toStdWString());
#else
    return std::filesystem::path(value.toStdString());
#endif
}
inline QString qstr(const std::string& value) { return QString::fromStdString(value); }
inline AudioRoute audioRoute(const std::string& name) {
    return vfoRoute(vfoId(name));
}

} // namespace sdrx::controller_detail
