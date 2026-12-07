#pragma once
#include <QDateTime>
#include <QFile>
#include <QLockFile>
#include <QRegularExpression>
#include <QStringList>
#include <cmath>
namespace sdrx {
// Record a reviewed contact (or listening report) with UTC and frequency in MHz.
inline QByteArray adifRecord(QString station, QString call, QString band, QString mode, double hz,
                             const QDateTime& when, bool swl) {
    static const QRegularExpression callsign("^(?=.*[A-Z])(?=.*[0-9])[A-Z0-9]+(/[A-Z0-9]+)*$");
    static const QStringList bands=QStringLiteral("2190m 630m 560m 160m 80m 60m 40m 30m 20m 17m 15m 12m 10m 8m 6m 5m 4m 2m 1.25m 70cm 33cm 23cm 13cm 9cm 6cm 3cm 1.25cm 6mm 4mm 2.5mm 2mm 1mm submm").split(' ');
    call=call.trimmed().toUpper(); station=station.trimmed().toUpper(); band=band.trimmed().toLower();
    mode=mode.trimmed().toUpper();
    if (mode=="NFM" || mode=="WFM") mode="FM";
    const bool sideband=mode=="USB" || mode=="LSB";
    if (call.size()<3 || call.size()>32 || station.size()<3 || station.size()>32 || !callsign.match(call).hasMatch() ||
        !callsign.match(station).hasMatch() || !bands.contains(band) || !when.isValid() || !(hz>=1 && hz<1e10) ||
        (!sideband && !QStringList{"FT8","AM","FM","CW","SSB","RTTY","PSK31"}.contains(mode))) return {};
    QByteArray row;
    const auto field=[&](const QByteArray& key,const QString& value) {
        const auto bytes=value.toLatin1(); row+='<'+key+':'+QByteArray::number(bytes.size())+'>'+bytes+' ';
    };
    field("STATION_CALLSIGN",station); field("CALL",call); field("BAND",band);
    field("MODE",sideband ? "SSB" : mode=="PSK31" ? "PSK" : mode);
    if (sideband || mode=="PSK31") field("SUBMODE",mode);
    field("FREQ",QString::number(hz/1e6,'f',6));
    field("QSO_DATE",when.toUTC().toString("yyyyMMdd")); field("TIME_ON",when.toUTC().toString("HHmmss"));
    if (swl) field("SWL","Y");
    return row+"<EOR>\r\n";
}
inline bool appendAdif(const QString& path,const QByteArray& row,QString& error) {
    if (row.isEmpty()) { error=QStringLiteral("请核对呼号、频段、模式、频率和 UTC 时间"); return false; }
    QLockFile lock(path+".lock");
    if (!lock.tryLock()) { error=QStringLiteral("日志正在写入"); return false; }
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite)) { error=file.errorString(); return false; }
    const auto old=file.size();
    const QByteArray data=(old==0 ? QByteArray("SDRX <ADIF_VER:5>3.1.4 <PROGRAMID:4>SDRX <EOH>\r\n") : QByteArray("\r\n"))+row;
    if (!file.seek(old) || file.write(data)!=data.size() || !file.flush()) {
        error=file.errorString(); file.resize(old); return false;
    }
    return true;
}
} // namespace sdrx
