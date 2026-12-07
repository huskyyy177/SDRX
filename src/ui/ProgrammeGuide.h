#pragma once
#include <QFutureWatcher>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

namespace sdrx {
class ProgrammeGuide : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QVariantMap guide READ guide NOTIFY changed)
public:
    explicit ProgrammeGuide(QObject* parent=nullptr);
    bool busy() const { return worker_.isRunning(); }
    QVariantMap guide() const { return guide_; }
    Q_INVOKABLE void inspect(const QUrl& file);
signals:
    void changed();
private:
    QFutureWatcher<QVariantMap> worker_;
    QVariantMap guide_;
};
}
