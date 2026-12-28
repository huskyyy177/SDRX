#pragma once
#include <QDateTime>
#include <QPointF>
#include <vector>
#include <QVariantMap>
#include <optional>
namespace libsgp4 { class Tle; }
namespace sdrx::radio {
libsgp4::Tle parseElements(const QString& text);
QPointF subsolarPoint(const QDateTime& utc);
struct PassCommand {
    bool acquire;
    double frequency;
};
// Zero Doppler at the user's nominal downlink, never at the last tuned frequency.
class PassTuning {
public:
    std::optional<PassCommand> update(double nominal, double elevation, double doppler);
private:
    bool above_ = false;
    double previous_ = 0;
};
// Tie points at evenly spaced image coordinates (longitude, latitude in degrees).
struct AptSwath {
    static constexpr int columns = 33;
    int rows = 0;
    std::vector<QPointF> points;
};
QVariantMap matchTleEpoch(const QString& archive, unsigned norad, const QDateTime& utc);
AptSwath aptSwath(const QString& tle, const QDateTime& firstLineUtc, int lines);
QVariantMap terrestrialLook(double siteLat,double siteLon,double targetLat,double targetLon,double heightMetres);
QVariantMap skyPosition(const QString& object,double latitude,double longitude,double raHours,double decDegrees,const QDateTime& utc);
QVariantMap satellitePosition(const QString& tle,double latitude,double longitude,double downlink,const QDateTime& utc,bool forecast);
}
