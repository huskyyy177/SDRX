#pragma once

#include <QColor>
#include <QObject>
#include <QString>
#include <QStringList>

namespace sdrx {

class Theme : public QObject {
    Q_OBJECT
    Q_PROPERTY(QColor bg READ bg NOTIFY colorsChanged)
    Q_PROPERTY(QColor surface READ surface NOTIFY colorsChanged)
    Q_PROPERTY(QColor surfaceAlt READ surfaceAlt NOTIFY colorsChanged)
    Q_PROPERTY(QColor border READ border NOTIFY colorsChanged)
    Q_PROPERTY(QColor text READ text NOTIFY colorsChanged)
    Q_PROPERTY(QColor textMuted READ textMuted NOTIFY colorsChanged)
    Q_PROPERTY(QColor accent READ accent NOTIFY colorsChanged)
    Q_PROPERTY(QColor accentSoft READ accentSoft NOTIFY colorsChanged)
    Q_PROPERTY(QColor blue READ blue NOTIFY colorsChanged)
    Q_PROPERTY(QColor warning READ warning NOTIFY colorsChanged)
    Q_PROPERTY(QColor danger READ danger NOTIFY colorsChanged)
    Q_PROPERTY(QString fontSans READ fontSans NOTIFY fontChanged)
    Q_PROPERTY(QString selectedFontFamily READ selectedFontFamily NOTIFY fontChanged)
    Q_PROPERTY(QStringList fontFamilies READ fontFamilies CONSTANT)
    Q_PROPERTY(QString fontMono READ fontMono CONSTANT)
    Q_PROPERTY(int radius READ radius CONSTANT)
    Q_PROPERTY(int gap READ gap CONSTANT)
    Q_PROPERTY(double uiScale READ uiScale WRITE setUiScale NOTIFY scaleChanged)
    Q_PROPERTY(int bodySize READ bodySize NOTIFY scaleChanged)
    Q_PROPERTY(int smallSize READ smallSize NOTIFY scaleChanged)
    Q_PROPERTY(int headingSize READ headingSize NOTIFY scaleChanged)

public:
    explicit Theme(QObject* parent = nullptr);

    QColor bg() const { return ink("#0B1119", "#E5ECF3"); }
    QColor surface() const { return ink("#141E2B", "#F8FAFD"); }
    QColor surfaceAlt() const { return ink("#1D2B3C", "#E8EFF6"); }
    QColor border() const { return ink("#304155", "#B8C7D7"); }
    QColor text() const { return ink("#E9F0F9", "#182C41"); }
    QColor textMuted() const { return ink("#BCC9D9", "#405770"); }
    QColor accent() const;
    QColor accentSoft() const;
    QColor blue() const { return ink("#80B8F2", "#185B9C"); }
    QColor warning() const { return ink("#EDBC74", "#8D4F05"); }
    QColor danger() const { return ink("#F08488", "#A32039"); }

    QString fontSans() const { return fontSans_; }
    QString selectedFontFamily() const { return selectedFontFamily_; }
    QStringList fontFamilies() const;
    static QString installedFontFamily(const QString& requested);
    QString fontMono() const { return fontMono_; }
    int radius() const { return 8; }
    int gap() const { return 10; }
    double uiScale() const { return uiScale_; }
    int bodySize() const { return qRound(14 * uiScale_); }
    int smallSize() const { return qRound(12 * uiScale_); }
    int headingSize() const { return qRound(16 * uiScale_); }
    void setUiScale(double scale);
    void setAppearance(int preset, const QColor& accent = {});
    Q_INVOKABLE QColor textOn(const QColor& color) const;
    void setFontFamily(const QString& requested);

signals:
    void scaleChanged();
    void colorsChanged();
    void fontChanged();

private:
    QColor ink(const char* dark, const char* light) const {
        return QColor(QString::fromLatin1(preset_ == 0 ? dark : light));
    }
    int preset_ = 0;
    QColor customAccent_;
    QString automaticFont_;
    QString requestedFontFamily_;
    QString selectedFontFamily_;
    QString fontSans_;
    QString fontMono_;
    double uiScale_ = 1.0;
};

} // namespace sdrx

