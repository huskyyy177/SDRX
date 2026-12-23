#pragma once

#include <QCoreApplication>
#include <QStringList>
#include <utility>

namespace sdrx {
inline QString uiText(const char* source) {
    return QCoreApplication::translate("SDRX", source);
}
// Driver errors contain a fixed operation, a diagnostic (sometimes supplied
// by the vendor), and optionally the outcome of a verified rollback.
inline QString uiSourceError(const char* source) {
    QByteArray detail(source);
    QString operation, outcome;
    for (const char* key : {"SDR 调谐失败: ", "SDR 增益设置失败: ", "SDR PPM 设置失败: ",
                            "设备增益级设置失败: ", "SDR 自动增益设置失败: ", "SDR 设备打开失败: "}) {
        if (!detail.startsWith(key)) continue;
        operation=uiText(key);
        detail.remove(0,qstrlen(key));
        break;
    }
    if (operation.isEmpty()) return uiText(source);
    for (const char* key : {"，已恢复原设置", "，回滚失败，实际硬件状态未知，已停止接收并关闭设备"}) {
        if (!detail.endsWith(key)) continue;
        outcome=uiText(key);
        detail.chop(qstrlen(key));
        break;
    }
    for (const char* key : {"驱动未返回增益级状态: ", "驱动返回的增益级超出范围: "}) {
        if (detail.startsWith(key))
            return operation + uiText(key) + QString::fromUtf8(detail.sliced(qstrlen(key))) + outcome;
    }
    return operation + uiText(detail.constData()) + outcome;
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
