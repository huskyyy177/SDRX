#pragma once
#include "core/SampleBroadcast.h"
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <map>

namespace sdrx {
// Receive-only rtl_tcp mirror. All viewers share the host's LO and sample rate.
class RtlMirror {
public:
    explicit RtlMirror(SampleBroadcast& source) : source_(source) {
        QObject::connect(&server_,&QTcpServer::newConnection,&server_,[this] {
            while (auto* socket=server_.nextPendingConnection()) {
                auto reader=source_.subscribe();
                if (!reader) { socket->abort(); socket->deleteLater(); continue; }
                clients_.emplace(socket,std::move(reader));
                QByteArray header(12,0); header.replace(0,4,"RTL0"); socket->write(header);
                socket->setReadBufferSize(4096);
                QObject::connect(socket,&QTcpSocket::readyRead,socket,[socket] { socket->readAll(); });
                QObject::connect(socket,&QTcpSocket::disconnected,&server_,[this,socket] {
                    clients_.erase(socket); socket->deleteLater();
                    if (clients_.empty()) pump_.stop();
                });
                pump_.start();
            }
        });
        pump_.setTimerType(Qt::PreciseTimer); pump_.setInterval(5);
        QObject::connect(&pump_,&QTimer::timeout,&server_,[this] { pump(); });
    }
    ~RtlMirror() { for (const auto& [socket,reader] : clients_) QObject::disconnect(socket,nullptr,&server_,nullptr); }
    bool start(const QString& address,int port,QString& error) {
        QHostAddress bind;
        if (!bind.setAddress(address) || port<1 || port>65535) { error="Invalid rtl_tcp mirror address or port"; return false; }
        if (!server_.listen(bind,quint16(port))) { error=server_.errorString(); return false; }
        return true;
    }
private:
    void pump() {
        for (auto i=clients_.begin(); i!=clients_.end();) {
            auto [socket,reader] = std::pair{i->first,i->second.get()}; ++i;
            for (unsigned n=0;n<32;++n) {
                uint64_t lost=0; auto block=reader->read(std::chrono::milliseconds(0),lost);
                if (!block) break;
                if (lost || socket->bytesToWrite()>2*1024*1024) { socket->abort(); break; }
                QByteArray cu8(qsizetype(block->pairs.size()),Qt::Uninitialized);
                std::transform(block->pairs.begin(),block->pairs.end(),cu8.begin(),[](float v) {
                    if (!std::isfinite(v)) return char(128);
                    return char(int(std::clamp(v*127.5f+128.f,0.f,255.f)));
                });
                if (socket->write(cu8)!=cu8.size()) { socket->abort(); break; }
            }
        }
    }
    SampleBroadcast& source_;
    QTcpServer server_;
    QTimer pump_;
    std::map<QTcpSocket*,std::unique_ptr<SampleBroadcast::Reader>> clients_;
};
} // namespace sdrx
