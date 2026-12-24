#pragma once

#include <QImage>
#include <QPointer>
#include <QQuickPaintedItem>
#include <QVariantMap>
#include <cstdint>
#include <memory>

namespace sdrx {
class Theme;
class AudioAnalyzerModel;
class AudioWaterfall;
class AudioWaterfallRenderer;
namespace audio { struct Line; }

// The common painter draws axes, meters and traces. Where QRhi is available
// a scene graph child supplies the waterfall behind the transparent grid.
class AudioPlot : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(QObject* analyzer READ analyzer WRITE setAnalyzer NOTIFY analyzerChanged)
    Q_PROPERTY(QObject* theme READ theme WRITE setTheme NOTIFY themeChanged)
    Q_PROPERTY(Mode mode READ mode WRITE setMode NOTIFY modeChanged)
    Q_PROPERTY(QVariantMap options READ options WRITE setOptions NOTIFY optionsChanged)
public:
    enum Mode { Spectrum, Waterfall, Scope, Vector, Auxiliary };
    Q_ENUM(Mode)
    explicit AudioPlot(QQuickItem* parent = nullptr);
    QObject* analyzer() const;
    QObject* theme() const;
    Mode mode() const { return mode_; }
    QVariantMap options() const { return options_; }
    bool accelerated() const;
    std::uint64_t uploadedRows() const;
    void setMode(Mode mode);
    void setAnalyzer(QObject* analyzer);
    void setTheme(QObject* theme);
    void setOptions(const QVariantMap& options);
    void paint(QPainter* painter) override;
    Q_INVOKABLE void track(double x, double y);
    Q_INVOKABLE void select(double x, double y);
    Q_INVOKABLE void zoomAt(double x, double factor);
signals:
    void modeChanged();
    void analyzerChanged();
    void themeChanged();
    void optionsChanged();

private:
    friend class AudioWaterfallRenderer;
    friend class AudioWaterfall;
    void geometryChange(const QRectF& rect, const QRectF& previous) override;
    void refreshSurface();
    void refreshPlot();
    AudioWaterfall* surface_ = nullptr;
    QRectF area() const;
    int rows() const;
    int firstRow() const;
    void drawFrequency(QPainter& painter, const QRectF& rect);
    void drawImpulse(QPainter& painter, const QRectF& rect);
    void drawHistory(QPainter& painter, const QRectF& rect);
    void drawScope(QPainter& painter, const QRectF& rect);
    void drawVector(QPainter& painter, const QRectF& rect);
    void drawLag(QPainter& painter, const QRectF& rect);
    void label(QPainter& painter, const QRectF& rect, const QString& text) const;
    double frequency(double x) const;
    QPointer<AudioAnalyzerModel> model_;
    QPointer<Theme> theme_;
    Mode mode_ = Spectrum;
    QVariantMap options_;
    QPointF cursor_{-1,-1};
    QImage raster_;
    std::weak_ptr<const audio::Line> newest_;
    double rasterLow_ = -1, rasterHigh_ = -1;
    int rasterIndex_ = -1, rasterHead_ = 0;
};

} // namespace sdrx
