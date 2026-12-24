#pragma once

#include <QQuickRhiItem>
#include <atomic>
#include <cstdint>

namespace sdrx {
class AudioPlot;
class AudioWaterfallRenderer;

class AudioWaterfall final : public QQuickRhiItem {
public:
    explicit AudioWaterfall(AudioPlot* parent);
    QQuickRhiItemRenderer* createRenderer() override;
    bool ready() const { return ready_; }
    std::uint64_t uploadedRows() const { return uploads_.load(std::memory_order_relaxed); }
private:
    friend class AudioWaterfallRenderer;
    AudioPlot* plot_;
    bool ready_ = false;
    std::atomic_uint64_t uploads_{0};
};
} // namespace sdrx
