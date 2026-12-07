#pragma once

#include <QCoreApplication>
#include <QStringList>
#include <utility>

namespace sdrx {
inline QString uiText(const char* source) {
    return QCoreApplication::translate("SDRX", source);
}
// Keep messages shown across language changes in source form. Arguments such as
// station names are user data and are substituted only after translation.
struct UiStatus {
    UiStatus(const char* source, QStringList args = {}) : key(source), arguments(std::move(args)) {}

    QString text() const {
        const auto pattern = uiText(key.constData());
        switch (arguments.size()) {
        case 1: return pattern.arg(arguments[0]);
        case 2: return pattern.arg(arguments[0], arguments[1]);
        case 3: return pattern.arg(arguments[0], arguments[1], arguments[2]);
        default: return pattern;
        }
    }
    bool operator==(const UiStatus&) const = default;
    QByteArray key;
    QStringList arguments;
};
} // namespace sdrx
