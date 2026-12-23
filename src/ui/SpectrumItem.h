#pragma once

#include "dsp/SpectrumEngine.h"
#include "ui/WaterfallTimeline.h"
#include <QVariantMap>

#include <QColor>
#include <QQuickRhiItem>

#include <deque>
#include <memory>

namespace sdrx {

class PanadapterRenderer;

class SpectrumItem : public QQuickRhiItem {
    Q_OBJECT
    Q_PROPERTY(double dbMin READ dbMin WRITE setDbMin NOTIFY displayChanged)
    Q_PROPERTY(double dbMax READ dbMax WRITE setDbMax NOTIFY displayChanged)
    Q_PROPERTY(double waterfallDbMin READ waterfallDbMin NOTIFY displayChanged)
    Q_PROPERTY(double waterfallDbMax READ waterfallDbMax NOTIFY displayChanged)
    Q_PROPERTY(bool colorTrace READ colorTrace WRITE setColorTrace NOTIFY displayChanged)
    Q_PROPERTY(int colormap READ colormap WRITE setColormap NOTIFY displayChanged)
    Q_PROPERTY(double zoom READ zoom WRITE setZoom NOTIFY zoomChanged)
    Q_PROPERTY(double viewOffset READ viewOffset WRITE setViewOffset NOTIFY viewOffsetChanged)
    Q_PROPERTY(bool peakHold READ peakHold WRITE setPeakHold NOTIFY peakHoldChanged)
    Q_PROPERTY(bool waterfallPaused READ waterfallPaused WRITE setWaterfallPaused NOTIFY waterfallPausedChanged)
    Q_PROPERTY(double waterfallRate READ waterfallRate WRITE setWaterfallRate NOTIFY waterfallRateChanged)
    Q_PROPERTY(bool hasPeak READ hasPeak NOTIFY peakChanged)
    Q_PROPERTY(int frameSize READ frameSize NOTIFY peakChanged)
    Q_PROPERTY(double peakOffset READ peakOffset NOTIFY peakChanged)
    Q_PROPERTY(double peakPower READ peakPower NOTIFY peakChanged)
    Q_PROPERTY(double waterfallSeconds READ waterfallSeconds NOTIFY waterfallSecondsChanged)
    Q_PROPERTY(qulonglong rowRevision READ rowRevision NOTIFY rowsChanged)
    Q_PROPERTY(int reviewDepth READ reviewDepth NOTIFY reviewChanged)
    Q_PROPERTY(int reviewIndex READ reviewIndex NOTIFY reviewChanged)
    Q_PROPERTY(double reviewAge READ reviewAge NOTIFY reviewChanged)
    Q_PROPERTY(double splitFraction READ splitFraction WRITE setSplitFraction NOTIFY splitFractionChanged)

public:
    explicit SpectrumItem(QQuickItem* parent = nullptr);
    ~SpectrumItem() override;
    static std::size_t reviewStorageBytes();
    static constexpr std::size_t reviewLimit=256u<<20;

    QQuickRhiItemRenderer* createRenderer() override;
    void pushFrame(std::shared_ptr<const SpectrumFrame> frame);
    void clearHistory();

    double dbMin() const { return dbMin_; }
    double dbMax() const { return dbMax_; }
    double waterfallDbMin() const { return waterfallDbMin_; }
    double waterfallDbMax() const { return waterfallDbMax_; }
    bool colorTrace() const { return colorTrace_; }
    int colormap() const { return colormap_; }
    double zoom() const { return zoom_; }
    double viewOffset() const { return viewOffset_; }
    bool peakHold() const { return peakHold_; }
    bool waterfallPaused() const { return waterfallPaused_; }
    double waterfallRate() const { return waterfallRate_; }
    double waterfallSeconds() const;
    double splitFraction() const { return splitFraction_; }

    int reviewDepth() const { return static_cast<int>(review_.size()); }
    int reviewIndex() const { return reviewIndex_; }
    double reviewAge() const;
    Q_INVOKABLE void stepReview(int delta);
    int frameSize() const { return frameSize_; }
    bool hasPeak() const;
    double peakOffset() const;
    double peakPower() const;
    qulonglong rowRevision() const { return rowRevision_; }
    Q_INVOKABLE QVariantMap waterfallRow(double fraction) const;
    Q_INVOKABLE double rowDelta(double a,double b) const { return history_.delta(a,b); }
    void setDisplayOptions(int view, int theme, int fillStyle, int spectrumColormap,
                           const QColor& spectrumLow, const QColor& spectrumHigh,
                           const QColor& waterfallLow, const QColor& waterfallHigh,
                           double spectrumRate, double waterfallAttack, double waterfallDecay);
    void setDbRange(double minimum, double maximum);
    void setWaterfallRange(double minimum, double maximum);
    void setDbMin(double value);
    void setDbMax(double value);
    void setColormap(int value);
    void setColorTrace(bool value);
    void setZoom(double value);
    void setViewOffset(double value);
    void setPeakHold(bool value);
    void setWaterfallPaused(bool value);
    void setWaterfallRate(double value);
    void setSplitFraction(double value);
    Q_INVOKABLE void resetPeakHold();
    Q_INVOKABLE double binPower(double hz) const;

signals:
    void displayChanged();
    void zoomChanged();
    void viewOffsetChanged();
    void peakHoldChanged();
    void waterfallPausedChanged();
    void waterfallRateChanged();
    void waterfallSecondsChanged();
    void splitFractionChanged();
    void peakChanged();
    void reviewChanged();
    void rowsChanged();
    void rowsCleared();

private:
    friend class PanadapterRenderer;

    void observeWaterfallRow(double sampleTime);
    const std::shared_ptr<const SpectrumFrame>& selectedTrace() const;
    WaterfallHistory history_;
    qulonglong rowRevision_=0, historyGeneration_=0;

    std::deque<std::shared_ptr<const SpectrumFrame>> review_;
    std::size_t reviewBytes_ = 0;
    int reviewIndex_ = 0;
    bool reviewDirty_ = false;
    void rememberFrame(const std::shared_ptr<const SpectrumFrame>& frame);
    void resetReview();
    std::shared_ptr<const SpectrumFrame> measuredFrame_;
    std::deque<std::shared_ptr<const SpectrumFrame>> frames_;
    double dbMin_ = -120.0;
    double dbMax_ = -10.0;
    double waterfallDbMin_ = -120.0, waterfallDbMax_ = -10.0;
    int colormap_ = 0;
    bool colorTrace_ = false;
    double zoom_ = 1.0;
    double viewOffset_ = 0.0;
    bool peakHold_ = false;
    bool waterfallPaused_ = false;
    double waterfallRate_ = 0.0;
    double waterfallSecondsEstimate_ = 0.0;
    double waterfallTimingStart_ = -1.0;
    unsigned waterfallTimingRows_ = 0;
    double splitFraction_ = 0.45;
    int view_ = 0;
    int theme_ = 0;
    int fillStyle_ = 1;
    int spectrumColormap_ = 0;
    QColor spectrumLow_, spectrumHigh_, waterfallLow_, waterfallHigh_;
    double spectrumRate_ = 0.0;
    double waterfallAttack_ = 0.0;
    double waterfallDecay_ = 0.0;
    int frameSize_ = 0;
    double nextSpectrumTime_ = 0.0;
    double lastFrameTime_ = -1.0;
    bool clearRequested_ = false;
    bool peakResetRequested_ = false;
};

} // namespace sdrx
