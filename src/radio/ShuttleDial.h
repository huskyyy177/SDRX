#pragma once
#include <QObject>
#include <QTimer>
#include <span>
#include <optional>
#include <cstdint>
#include <memory>

namespace sdrx {
struct JogMovement { int steps; int ring; bool mute; };
class ShuttleReports {
public:
    explicit ShuttleReports(bool express = false) : muteMask_(express ? 0x10 : 0x01) {}
    std::optional<JogMovement> decode(std::span<const std::uint8_t> bytes);
private:
    unsigned muteMask_;
    std::optional<unsigned> previous_;
    unsigned buttons_ = 0;
};
class ShuttleDial final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
public:
    ShuttleDial();
    ~ShuttleDial() override;
    Q_INVOKABLE void open();
    Q_INVOKABLE void close();
    bool active() const { return poll_.isActive(); }
    QString status() const { return status_; }
signals:
    void changed();
    void tuned(int steps);
    void muteToggled();
private:
    void read();
    struct Device;
    std::unique_ptr<Device> device_;
    QTimer poll_, repeat_;
    int ring_ = 0;
    QString status_;
};
}
