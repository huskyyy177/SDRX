#pragma once

#include "ui/Palette.h"
#include <QColor>
#include <QFile>
#include <rhi/qshader.h>
#include <spdlog/spdlog.h>
#include <cmath>

namespace sdrx {
inline QByteArray paletteBytes(int index, const QColor& low, const QColor& high) {
    auto colors = makeColormap(index);
    if (index == 5 && low.isValid() && high.isValid()) {
        for (int i = 0; i < 256; ++i) {
            const double t = i / 255.0;
            colors[4 * i] = static_cast<std::uint8_t>(std::lround(std::lerp(low.red(), high.red(), t)));
            colors[4 * i + 1] = static_cast<std::uint8_t>(std::lround(std::lerp(low.green(), high.green(), t)));
            colors[4 * i + 2] = static_cast<std::uint8_t>(std::lround(std::lerp(low.blue(), high.blue(), t)));
        }
    }
    return QByteArray(reinterpret_cast<const char*>(colors.data()), static_cast<qsizetype>(colors.size()));
}

inline QShader loadShader(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        spdlog::error("Failed to open shader resource: {}", path.toStdString());
        return {};
    }
    QShader shader = QShader::fromSerialized(file.readAll());
    if (!shader.isValid()) {
        spdlog::error("Invalid shader resource: {}", path.toStdString());
    }
    return shader;
}

} // namespace sdrx
