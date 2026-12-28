// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QJsonObject>
#include <QLocalServer>
#include <QMap>
#include <memory>

class QLockFile;
class QLocalSocket;
namespace sdrx {
class AppController;
class McpServer final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool listening READ listening NOTIFY changed)
    Q_PROPERTY(QString name READ name NOTIFY changed)
    Q_PROPERTY(int access READ access NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString lastTool READ lastTool NOTIFY changed)
    Q_PROPERTY(QString executable READ executable CONSTANT)
public:
    explicit McpServer(AppController& app);
    ~McpServer() override;
    bool listening() const {return server_.isListening();}
    int access() const {return access_;}
    QString name() const {return name_;}
    QString status() const {return status_;}
    QString lastTool() const {return lastTool_;}
    QString executable() const;
    Q_INVOKABLE bool listen(const QString& name,int access);
    Q_INVOKABLE void close();
    int serveStdio(int access);
    static bool prepareStdio();
    static int bridge(const QString& name);
signals:
    void changed();
    void viewRequested(int page);
private:
    struct Session {QString version;bool initialized=false;};
    QByteArray process(Session& session,const QByteArray& line);
    void accept();
    void receive(QLocalSocket* socket);
    QJsonArray list() const;
    QVariantMap execute(const QString& name,const QJsonObject& args);
    QVariantMap state() const;
    AppController& app_;
    QLocalServer server_;
    std::unique_ptr<QLockFile> lock_;
    QString name_,status_,lastTool_;
    int access_=0;
    QMap<QLocalSocket*,Session> sessions_;
};
} // namespace sdrx
