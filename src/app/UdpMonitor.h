#pragma once
#include "core/SampleBroadcast.h"
#include <QUdpSocket>
#include <array>
#include <algorithm>
#include <cmath>
#include <thread>
namespace sdrx {
class UdpMonitor {
public:
    bool configure(SampleBroadcast& feed,int port) {
        if (port<0 || port>65535) return false;
        worker_={}; errors=skipped=packets=0; queueUs=-1;
        if (!port) return true;
        auto cursor=feed.subscribe(); if (!cursor) return false;
        worker_=std::jthread([this,port,cursor=std::move(cursor)](std::stop_token stop) {
            QUdpSocket socket; std::array<char,960> packet;
            while (!stop.stop_requested()) {
                std::uint64_t gap=0; auto b=cursor->read(std::chrono::milliseconds(25),gap);
                if (!b) continue;
                skipped+=gap;
                queueUs=std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now()-b->publishedAt).count();
                for (size_t i=0;i<b->pairs.size();) {
                    size_t n=0;
                    while (i+1<b->pairs.size() && n<packet.size()) {
                        float x=(b->pairs[i]+b->pairs[i+1])*.5f; i+=2;
                        auto v=std::uint16_t(std::lround((std::isfinite(x)?std::clamp(x,-1.f,1.f):0.f)*32767));
                        packet[n++]=char(v); packet[n++]=char(v>>8);
                    }
                    if (socket.writeDatagram(packet.data(),n,QHostAddress::LocalHost,quint16(port))!=qint64(n)) ++errors; else ++packets;
                }
            }
        }); return true;
    }
    std::atomic_uint64_t packets{0}, skipped{0}, errors{0};
    std::atomic_int64_t queueUs{-1};
private:
    std::jthread worker_;
};
}
