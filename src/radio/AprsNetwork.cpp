#include "radio/AprsNetwork.h"
#include "radio/Packet.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QRegularExpression>
#include <QUrl>
#include <cmath>

namespace sdrx::radio {
AprsNetwork::AprsNetwork() {
    socket_.setReadBufferSize(65536);
    refresh_.setInterval(300);timeout_.setSingleShot(true);timeout_.setInterval(6000);
    connect(&timeout_,&QTimer::timeout,this,[this]{close();status_="网关连接超时";emit changed();});
    connect(&refresh_,&QTimer::timeout,this,[this]{
        const auto expiry=QDateTime::currentMSecsSinceEpoch()-900000;
        targets_.removeIf([&](const QVariant& item){return item.toMap().value("time").toLongLong()<expiry;});
        emit changed();
    });
    connect(&socket_,&QTcpSocket::connected,this,[this]{
        timeout_.stop();refresh_.start();socket_.write(loginLine_);status_="已连接 · 等待 APRS-IS 登录回报";emit changed();
    });
    connect(&socket_,&QTcpSocket::disconnected,this,[this]{
        refresh_.stop();timeout_.stop();targets_.clear();status_="网关已断开";emit changed();
    });
    connect(&socket_,&QTcpSocket::errorOccurred,this,[this]{timeout_.stop();status_=socket_.errorString();emit changed();});
    connect(&socket_,&QTcpSocket::readyRead,this,&AprsNetwork::receive);
}
void AprsNetwork::open(const QString& server,const QString& user,double lat,double lon,int radius) {
    close();
    const QUrl endpoint("tcp://"+server.trimmed());
    const QString call=user.trimmed().toUpper();
    static const QRegularExpression callsign("^[A-Z0-9]{3,9}(?:-[A-Z0-9]{1,2})?$");
    if (!endpoint.isValid() || endpoint.host().isEmpty() || endpoint.port(14580)<1 || !endpoint.path().isEmpty() || !endpoint.userInfo().isEmpty() || endpoint.hasQuery() || endpoint.hasFragment() || !callsign.match(call).hasMatch() || call.size()>9 || !(std::abs(lat)<=90 && std::abs(lon)<=180) || radius<1 || radius>1000) {
        status_="请检查 APRS-IS 地址、呼号、观测站坐标和半径";emit changed();return;
    }
    loginLine_=QStringLiteral("user %1 pass -1 vers SDRX %2 filter r/%3/%4/%5\r\n")
        .arg(call,QCoreApplication::applicationVersion(),QString::number(lat,'f',4),QString::number(lon,'f',4)).arg(radius).toLatin1();
    status_="正在连接网关";socket_.connectToHost(endpoint.host(),quint16(endpoint.port(14580)));timeout_.start();emit changed();
}
void AprsNetwork::close() {
    timeout_.stop();refresh_.stop();socket_.abort();messages_.clear();targets_.clear();status_.clear();emit changed();
}
void AprsNetwork::receive() {
    int processed=0;
    while (socket_.canReadLine() && processed++<128) {
        const auto line=socket_.readLine(513);
        if (!line.endsWith('\n')) {close();status_="网关报文超过 512 字节";emit changed();return;}
        if (line.startsWith('#')) {
            if (line.startsWith("# logresp")) status_=QString::fromLatin1(line.trimmed());
        } else packet(line.trimmed());
    }
    if (socket_.canReadLine()) QMetaObject::invokeMethod(this,&AprsNetwork::receive,Qt::QueuedConnection);
    else if(socket_.bytesAvailable()>=512) {close();status_="网关报文缺少行结束符";emit changed();}
}
void AprsNetwork::packet(const QByteArray& line) {
    const auto from=line.indexOf('>'), body=line.indexOf(':');
    if (from<1 || from>9 || body<=from+1) return;
    const QString name=QString::fromLatin1(line.first(from));
    const auto via=line.sliced(from+1,body-from-1).split(',');QString gateway;
    for(qsizetype i=1;i+1<via.size();++i) if(via[i].size()==3 && via[i].startsWith("qA")){gateway=QString::fromLatin1(via[i+1]);break;}
    const auto text=QString::fromUtf8(line);messages_.prepend(text);if(messages_.size()>50)messages_.removeLast();
    Message fix;readAprsPosition(fix,std::string_view(line.constData()+body+1,size_t(line.size()-body-1)));
    if (!fix.latitude || !fix.longitude) return;
    const QString uid="aprs-is/"+name;QVariantList trail;
    const auto it=std::find_if(targets_.begin(),targets_.end(),[&](const QVariant& item){return item.toMap().value("uid")==uid;});
    if(it!=targets_.end()) {trail=it->toMap().value("trail").toList();targets_.erase(it);}
    const QVariantMap point{{"lat",*fix.latitude},{"lon",*fix.longitude}};
    if (trail.isEmpty() || trail.back().toMap()!=point) trail.append(point);
    if(trail.size()>48) trail.removeFirst();if(targets_.size()>=256) targets_.removeFirst();
    targets_.append(QVariantMap{{"id",name},{"uid",uid},{"kind","ax25"},{"source",gateway.isEmpty()?QStringLiteral("APRS-IS"):QStringLiteral("IGate ")+gateway},
        {"detail",text},{"lat",*fix.latitude},{"lon",*fix.longitude},{"time",QDateTime::currentMSecsSinceEpoch()},{"trail",trail}});
}
}
