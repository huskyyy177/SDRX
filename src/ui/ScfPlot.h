// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QPainter>
#include <QQuickPaintedItem>
#include <QVariantMap>

namespace sdrx {
// Keep QImage values inside the map. Selecting a layer on a frozen frame
// must repaint without relying on another probeChanged notification.
class ScfPlot : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(QVariantMap surface READ surface WRITE setSurface NOTIFY surfaceChanged)
    Q_PROPERTY(QString layerName READ layerName WRITE setLayerName NOTIFY layerNameChanged)
public:
    explicit ScfPlot(QQuickItem* parent=nullptr):QQuickPaintedItem(parent) {}
    QVariantMap surface() const {return surface_;}
    QString layerName() const {return layer_;}
    void setSurface(const QVariantMap& value) {
        surface_=value;
        update();
        emit surfaceChanged();
    }
    void setLayerName(const QString& name) {
        if (layer_==name) return;
        layer_=name;
        update();
        emit layerNameChanged();
    }
    void paint(QPainter* painter) override {
        const auto image=surface_.value(layer_).value<QImage>();
        if (image.isNull()) return;
        painter->setRenderHint(QPainter::SmoothPixmapTransform,false);
        painter->drawImage(boundingRect(),image);
    }
signals:
    void surfaceChanged();
    void layerNameChanged();
private:
    QVariantMap surface_;
    QString layer_;
};
} // namespace sdrx
