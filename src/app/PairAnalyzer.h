// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/PairSpectrum.h"
#include <QObject>
#include <QUrl>
#include <QVariantMap>
#include <memory>

namespace sdrx {

class PairAnalyzer : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QVariantMap result READ result NOTIFY changed)
public:
    explicit PairAnalyzer(QObject* parent=nullptr) : QObject(parent) {}
    bool busy() const {return busy_;}
    QString error() const {return error_;}
    QVariantMap result() const {return result_;}
    Q_INVOKABLE void load(const QUrl& signal,const QUrl& calibration);
    Q_INVOKABLE void steer(double baselineMm,double degrees);
    Q_INVOKABLE QVariantMap at(int index) const;
    Q_INVOKABLE bool exportCsv(const QUrl& path) const;
signals:
    void changed();
private:
    std::shared_ptr<const PairSpectrum> data_;
    bool busy_=false;
    QString error_;
    QVariantMap result_;
    double meters_=.5, angle_=0;
};
} // namespace sdrx
