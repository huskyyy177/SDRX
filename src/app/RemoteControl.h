#pragma once
#include <QString>
#include <memory>
namespace sdrx {
class AppController;
class RemoteControl {
public:
    explicit RemoteControl(AppController& receiver);
    ~RemoteControl();
    bool start(int websocketPort, int grpcPort, QString& error, int rtlPort=0, const QString& rtlBind="127.0.0.1");
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace sdrx
