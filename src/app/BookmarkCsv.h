#pragma once
#include "app/UiText.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <cmath>

namespace sdrx::bookmark_csv {
inline const QStringList columns{"name", "frequency", "mode", "bandwidth", "group", "offsetHz", "favorite", "showOnSpectrum"};

inline QByteArray encode(const QJsonArray& entries) {
    QString text = columns.join(',') + "\r\n";
    for (const auto& entry : entries) {
        const auto object = entry.toObject();
        QStringList fields;
        for (const auto& key : columns) {
            const auto value = object.value(key);
            if (value.isDouble()) fields << QString::number(value.toDouble(), 'g', 17);
            else if (value.isBool()) fields << (value.toBool() ? "true" : "false");
            else fields << ('"' + value.toString().replace('"', "\"\"") + '"');
        }
        text += fields.join(',') + "\r\n";
    }
    return text.toUtf8();
}

// Header names identify the fields, so columns may be reordered or omitted.
// Feed typed rows to the same whole-batch validation used for JSON imports.
inline bool decode(const QByteArray& bytes, QJsonArray& entries, QString& error) {
    if (!bytes.isValidUtf8()) { error = "CSV 需要使用 UTF-8 编码"; return false; }
    const auto text = QString::fromUtf8(bytes);
    QStringList header, fields;
    QString field;
    enum { Start, Unquoted, Quoted, AfterQuote } state = Start;
    auto fail = [&](const QString& detail) {
        error = uiText("CSV 第 %1 条记录%2").arg(header.isEmpty() ? 1 : entries.size() + 2).arg(detail);
        return false;
    };
    auto finishRow = [&]() -> bool {
        fields << field;
        field.clear();
        if (header.isEmpty()) {
            for (const auto& column : fields) {
                const auto key = column.trimmed();
                if (!columns.contains(key) || header.contains(key)) return fail(uiText("含有未知或重复的列名"));
                header << key;
            }
            if (!header.contains("name") || !header.contains("frequency")) return fail(uiText("需要 name 和 frequency 列"));
        } else {
            if (fields.size() != header.size() || entries.size() >= 1000) return fail(uiText("列数与表头不符或条目超过 1000"));
            QJsonObject item;
            for (qsizetype i = 0; i < header.size(); ++i) {
                const auto& key = header[i];
                const auto& value = fields[i];
                if (key == "frequency" || key == "bandwidth" || key == "offsetHz") {
                    bool ok = false;
                    const double number = value.trimmed().toDouble(&ok);
                    if (!ok || !std::isfinite(number)) return fail(key + " 需要有效的 Hz 数值");
                    item.insert(key, number);
                } else if (key == "favorite" || key == "showOnSpectrum") {
                    const auto flag = value.trimmed().toLower();
                    if (flag == "true" || flag == "1") item.insert(key, true);
                    else if (flag == "false" || flag == "0") item.insert(key, false);
                    else return fail(key + " 需要 true、false、1 或 0");
                } else item.insert(key, value);
            }
            entries.append(item);
        }
        fields.clear();
        state = Start;
        return true;
    };
    for (qsizetype i = 0; i < text.size(); ++i) {
        const auto c = text[i];
        if (state == Quoted) {
            if (c == '"') state = AfterQuote;
            else field += c;
        } else if (c == '"') {
            if (state == Unquoted) return fail(uiText("含有未转义的引号"));
            if (state == AfterQuote) field += '"';
            state = Quoted;
        } else if (c == ',') {
            if (fields.size() + 1 >= columns.size()) return fail(uiText("列数过多"));
            fields << field;
            field.clear();
            state = Start;
        } else if (c == '\r' || c == '\n') {
            if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
            if (!finishRow()) return false;
        } else {
            if (state == AfterQuote) return fail(uiText("闭引号后应为逗号或换行"));
            field += c;
            state = Unquoted;
        }
    }
    if (state == Quoted) return fail(uiText("含有未闭合的引号"));
    return (fields.isEmpty() && state == Start) || finishRow();
}
} // namespace sdrx::bookmark_csv
