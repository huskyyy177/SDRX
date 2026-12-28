#pragma once
#include <QDateTime>
#include <QVariantMap>
namespace sdrx::geo {
QVariantList elements(const QByteArray& data);
QVariantMap forecast(const QString& orbit,double lat,double lon,double hz,QDateTime start,int days);
QVariantList footprint(double lat,double lon,double altitudeKm);
}
