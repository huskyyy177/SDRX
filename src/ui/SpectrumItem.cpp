#include "ui/SpectrumItem.h"

#include "ui/Palette.h"
#include "core/TuningLimits.h"

#include <QByteArray>
#include <QColor>
#include <QFile>
#include <QPoint>
#include <QSize>
#include <QtCore/qfloat16.h>

#include <rhi/qrhi.h>
#include <rhi/qshader.h>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <memory>
#include <limits>
#include <utility>
#include <vector>

namespace sdrx {
namespace {

constexpr int kWaterfallRows = 1024;
constexpr int kMaxPendingFrames = 12;
constexpr int kVerticesPerFrame = 12;
constexpr float kFloorDb = -200.0f;

struct Vertex {
    float x;
    float y;
    float u;
    float v;
    float mode;
};

struct Uniforms {
    float p0[4]; // spectrumFraction, dbMin, dbMax, spectrumHeightPx
    float p1[4]; // widthPx, fillStyle, peakHoldEnabled, waterfallWriteFraction
    float p2[4]; // theme index, waterfall dB minimum and maximum, reserved
};

std::uint16_t toHalf(float value) {
    const qfloat16 half(value);
    static_assert(sizeof(qfloat16) == sizeof(std::uint16_t));
    std::uint16_t bits = 0;
    std::memcpy(&bits, &half, sizeof(bits));
    return bits;
}

QByteArray halfBytes(const float* values, std::size_t count) {
    QByteArray bytes(static_cast<qsizetype>(count * sizeof(std::uint16_t)), Qt::Uninitialized);
    auto* out = reinterpret_cast<std::uint16_t*>(bytes.data());
    for (std::size_t i = 0; i < count; ++i) {
        out[i] = toHalf(values[i]);
    }
    return bytes;
}

double frameTime(const SpectrumFrame& frame) {
    const auto samples = frame.sampleEnd ? frame.sampleEnd : frame.sequence * frame.fftSize;
    return static_cast<double>(samples) / frame.sampleRate;
}

bool spectrumUpdateDue(double time, double rate, double& nextTime) {
    if (rate == 0.0) return true;
    constexpr double epsilon = 1.0e-9;
    if (time + epsilon < nextTime) return false;
    const double period = 1.0 / rate;
    nextTime += (std::floor((time - nextTime + epsilon) / period) + 1.0) * period;
    return true;
}

QByteArray paletteBytes(int index, const QColor& low, const QColor& high) {
    auto colors = makeColormap(index);
    if (index == 5 && low.isValid() && high.isValid()) {
        for (int i = 0; i < 256; ++i) {
            const double t = i / 255.0;
            colors[4 * i] = static_cast<std::uint8_t>(std::lround(std::lerp(low.red(), high.red(), t)));
            colors[4 * i + 1] = static_cast<std::uint8_t>(std::lround(std::lerp(low.green(), high.green(), t)));
            colors[4 * i + 2] = static_cast<std::uint8_t>(std::lround(std::lerp(low.blue(), high.blue(), t)));
        }
    }
    return QByteArray(reinterpret_cast<const char*>(colors.data()), static_cast<qsizetype>(colors.size()));
}

// A display column represents a frequency interval, not one arbitrarily sampled
// FFT bin. Keep its strongest bin so narrow carriers survive minification.
std::vector<float> projectPeaks(const std::vector<float>& db, int columns, double sampleRate,
                                double zoom, double offsetHz) {
    std::vector<float> output(static_cast<std::size_t>(columns), kFloorDb);
    if (db.empty() || columns <= 0 || !(sampleRate > 0.0)) {
        return output;
    }
    const double count = static_cast<double>(db.size());
    const double first = (0.5 + offsetHz / sampleRate - 0.5 / zoom) * count;
    const double perColumn = count / (zoom * static_cast<double>(columns));
    for (int x = 0; x < columns; ++x) {
        const double left = first + static_cast<double>(x) * perColumn;
        const double right = left + perColumn;
        if (right <= 0.0 || left >= count) {
            continue;
        }
        const auto begin = static_cast<std::size_t>(std::max(0.0, std::floor(left)));
        const auto end = static_cast<std::size_t>(std::min(count, std::ceil(right)));
        float maximum = kFloorDb;
        for (std::size_t i = begin; i < end; ++i) {
            if (std::isfinite(db[i])) {
                maximum = std::max(maximum, db[i]);
            }
        }
        output[static_cast<std::size_t>(x)] = maximum;
    }
    return output;
}

// A UI/render backlog may discard live traces, but a brief carrier in those
// frames must still reach peak hold and the next waterfall time bucket.
void trimFrames(std::deque<std::shared_ptr<const SpectrumFrame>>& frames) {
    const auto limit = !frames.empty() && frames.back()->fftSize >= (1u << 20) ? 2 : kMaxPendingFrames;
    while (frames.size() > static_cast<std::size_t>(limit)) {
        const auto older = std::move(frames.front());
        frames.pop_front();
        const auto& newer = frames.front();
        if (!older || !newer || older->db.size() != newer->db.size()
            || older->fftSize != newer->fftSize || older->sampleRate != newer->sampleRate
            || older->sequence >= newer->sequence) {
            continue;
        }
        auto combined = std::make_shared<SpectrumFrame>(*newer);
        if (combined->maxDb.size() != combined->db.size()) {
            combined->maxDb = combined->instantaneousDb();
        }
        const auto& olderPeaks = older->peakInput();
        for (std::size_t bin = 0; bin < olderPeaks.size(); ++bin) {
            if (std::isfinite(olderPeaks[bin])
                && (!std::isfinite(combined->maxDb[bin]) || olderPeaks[bin] > combined->maxDb[bin])) {
                combined->maxDb[bin] = olderPeaks[bin];
            }
        }
        frames.front() = std::move(combined);
    }
}

void appendVertex(std::vector<Vertex>& vertices, float x, float y, float u, float v, float mode) {
    vertices.push_back(Vertex{x, y, u, v, mode});
}

void appendQuad(std::vector<Vertex>& vertices, float yTop, float yBottom, float uvTop, float uvBottom,
                float mode) {
    appendVertex(vertices, -1.0f, yTop, 0.0f, uvTop, mode);
    appendVertex(vertices, 1.0f, yTop, 1.0f, uvTop, mode);
    appendVertex(vertices, 1.0f, yBottom, 1.0f, uvBottom, mode);
    appendVertex(vertices, -1.0f, yTop, 0.0f, uvTop, mode);
    appendVertex(vertices, 1.0f, yBottom, 1.0f, uvBottom, mode);
    appendVertex(vertices, -1.0f, yBottom, 0.0f, uvBottom, mode);
}

QShader loadShader(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        spdlog::error("Failed to open shader resource: {}", path.toStdString());
        return {};
    }
    QShader shader = QShader::fromSerialized(file.readAll());
    if (!shader.isValid()) {
        spdlog::error("Invalid shader resource: {}", path.toStdString());
    }
    return shader;
}

} // namespace

class PanadapterRenderer final : public QQuickRhiItemRenderer {
protected:
    void initialize(QRhiCommandBuffer* cb) override;
    void synchronize(QQuickRhiItem* item) override;
    void render(QRhiCommandBuffer* cb) override;

private:
    bool ensureStaticResources();
    void ensureTextures(int bins);
    bool ensurePipeline();
    void uploadRows(QRhiResourceUpdateBatch* updates);
    void buildGeometry();
    void resetWaterfall();

    std::unique_ptr<QRhiBuffer> vertexBuffer_;
    std::unique_ptr<QRhiBuffer> uniformBuffer_;
    std::unique_ptr<QRhiSampler> sampler_;
    std::unique_ptr<QRhiTexture> spectrumTexture_;
    std::unique_ptr<QRhiTexture> peakTexture_;
    std::unique_ptr<QRhiTexture> waterfallTexture_;
    std::unique_ptr<QRhiTexture> lutTexture_;
    std::unique_ptr<QRhiTexture> spectrumLutTexture_;
    std::unique_ptr<QRhiShaderResourceBindings> bindings_;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline_;

    QShader vertexShader_;
    QShader fragmentShader_;
    QByteArray initialWaterfall_;
    QByteArray initialSpectrum_;
    QByteArray lutBytes_;
    QByteArray spectrumLutBytes_;

    std::deque<std::shared_ptr<const SpectrumFrame>> incoming_;
    std::vector<Vertex> vertices_;
    std::shared_ptr<const SpectrumFrame> latestFrame_, reviewFrame_;
    std::vector<float> heldPeaks_;
    std::vector<float> waterfallBucket_;
    std::vector<float> waterfallSmoothed_;
    int bins_ = 0;
    int rows_ = 0;
    std::uint32_t writeRow_ = 0;
    bool hasFrame_ = false;
    bool texturesDirty_ = false;
    bool lutDirty_ = true;
    bool resetRequested_ = false;
    bool peakResetRequested_ = false;
    bool spectrumDirty_ = false;
    bool viewChanged_ = false;
    bool peakHold_ = false;
    bool waterfallPaused_ = false;
    double zoom_ = 1.0;
    double viewOffset_ = 0.0;
    double splitFraction_ = 0.45;
    int view_ = 0;
    int theme_ = 0;
    int fillStyle_ = 0;
    int spectrumColormap_ = -1;
    QColor spectrumLow_, spectrumHigh_, waterfallLow_, waterfallHigh_;
    double spectrumRate_ = 0.0;
    double waterfallAttack_ = 0.0;
    double waterfallDecay_ = 0.0;
    double nextSpectrumTime_ = 0.0;
    double waterfallRate_ = 0.0;
    double nextWaterfallTime_ = std::numeric_limits<double>::quiet_NaN();
    std::uint64_t lastSequence_ = 0;
    double frameSampleRate_ = 0.0;
    std::size_t frameFftSize_ = 0;
    int colormap_ = -1;
    double dbMin_ = -120.0;
    double dbMax_ = -10.0;
    double waterfallDbMin_ = -120.0, waterfallDbMax_ = -10.0;
    QRhiRenderPassDescriptor* passDescriptor_ = nullptr;
    int sampleCount_ = 0;
    bool loggedPipelineFailure_ = false;
};

void PanadapterRenderer::initialize(QRhiCommandBuffer* cb) {
    (void)cb;
    ensureStaticResources();
}

bool PanadapterRenderer::ensureStaticResources() {
    if (vertexBuffer_ && uniformBuffer_ && sampler_ && lutTexture_ && spectrumLutTexture_) {
        return true;
    }

    vertexShader_ = loadShader(QStringLiteral(":/shaders/panadapter.vert.qsb"));
    fragmentShader_ = loadShader(QStringLiteral(":/shaders/panadapter.frag.qsb"));
    if (!vertexShader_.isValid() || !fragmentShader_.isValid()) {
        return false;
    }

    vertexBuffer_.reset(rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer,
                                         kVerticesPerFrame * sizeof(Vertex)));
    if (!vertexBuffer_->create()) {
        spdlog::error("Failed to create vertex buffer");
        return false;
    }

    uniformBuffer_.reset(rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(Uniforms)));
    if (!uniformBuffer_->create()) {
        spdlog::error("Failed to create uniform buffer");
        return false;
    }

    sampler_.reset(rhi()->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
                                     QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    if (!sampler_->create()) {
        spdlog::error("Failed to create sampler");
        return false;
    }

    lutTexture_.reset(rhi()->newTexture(QRhiTexture::RGBA8, QSize(256, 1)));
    if (!lutTexture_->create()) {
        spdlog::error("Failed to create colormap texture");
        return false;
    }
    spectrumLutTexture_.reset(rhi()->newTexture(QRhiTexture::RGBA8, QSize(256, 1)));
    if (!spectrumLutTexture_->create()) {
        spectrumLutTexture_.reset();
        return false;
    }
    if (spectrumLutBytes_.isEmpty()) spectrumLutBytes_ = paletteBytes(0, {}, {});
    const std::vector<std::uint8_t> initialMap = makeColormap(0);
    lutBytes_ = QByteArray(reinterpret_cast<const char*>(initialMap.data()),
                           static_cast<qsizetype>(initialMap.size()));
    lutDirty_ = true;

    vertices_.reserve(kVerticesPerFrame);
    return true;
}

void PanadapterRenderer::ensureTextures(int bins) {
    if (bins <= 0 || (bins == bins_ && waterfallTexture_ && peakTexture_)) {
        return;
    }

    bins_ = bins;
    rows_ = kWaterfallRows;
    writeRow_ = 0;
    hasFrame_ = false;

    spectrumTexture_.reset(rhi()->newTexture(QRhiTexture::R16F, QSize(bins_, 1)));
    peakTexture_.reset(rhi()->newTexture(QRhiTexture::R16F, QSize(bins_, 1)));
    waterfallTexture_.reset(rhi()->newTexture(QRhiTexture::R16F, QSize(bins_, rows_)));
    const bool spectrumOk = spectrumTexture_->create();
    const bool peakOk = peakTexture_->create();
    const bool waterfallOk = waterfallTexture_->create();
    if (!spectrumOk || !peakOk || !waterfallOk) {
        spdlog::error("Failed to create spectrum/waterfall textures");
        spectrumTexture_.reset();
        peakTexture_.reset();
        waterfallTexture_.reset();
        bins_ = 0;
        return;
    }

    const std::uint16_t halfFloor = toHalf(kFloorDb);
    initialSpectrum_ = QByteArray(static_cast<qsizetype>(bins_ * 2), Qt::Uninitialized);
    auto* spectrumData = reinterpret_cast<std::uint16_t*>(initialSpectrum_.data());
    std::fill(spectrumData, spectrumData + bins_, halfFloor);

    initialWaterfall_ = QByteArray(static_cast<qsizetype>(bins_) * rows_ * 2, Qt::Uninitialized);
    auto* waterfallData = reinterpret_cast<std::uint16_t*>(initialWaterfall_.data());
    std::fill(waterfallData, waterfallData + static_cast<std::size_t>(bins_) * rows_, halfFloor);

    texturesDirty_ = true;
    spectrumDirty_ = true;
    nextWaterfallTime_ = std::numeric_limits<double>::quiet_NaN();
    waterfallBucket_.clear();
    waterfallSmoothed_.clear();
    nextSpectrumTime_ = 0.0;
    bindings_.reset();
    pipeline_.reset();
    loggedPipelineFailure_ = false;
}

bool PanadapterRenderer::ensurePipeline() {
    QRhiRenderTarget* target = renderTarget();
    if (target == nullptr || spectrumTexture_ == nullptr || waterfallTexture_ == nullptr) {
        return false;
    }

    if (pipeline_ != nullptr && passDescriptor_ == target->renderPassDescriptor()
        && sampleCount_ == target->sampleCount()) {
        return true;
    }

    bindings_.reset(rhi()->newShaderResourceBindings());
    bindings_->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::FragmentStage,
                                                 uniformBuffer_.get()),
        QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage,
                                                  spectrumTexture_.get(), sampler_.get()),
        QRhiShaderResourceBinding::sampledTexture(2, QRhiShaderResourceBinding::FragmentStage,
                                                  waterfallTexture_.get(), sampler_.get()),
        QRhiShaderResourceBinding::sampledTexture(3, QRhiShaderResourceBinding::FragmentStage,
                                                  lutTexture_.get(), sampler_.get()),
        QRhiShaderResourceBinding::sampledTexture(4, QRhiShaderResourceBinding::FragmentStage,
                                                  peakTexture_.get(), sampler_.get()),
        QRhiShaderResourceBinding::sampledTexture(5, QRhiShaderResourceBinding::FragmentStage,
                                                  spectrumLutTexture_.get(), sampler_.get()),
    });
    if (!bindings_->create()) {
        spdlog::error("Failed to create shader resource bindings");
        return false;
    }

    QRhiVertexInputLayout layout;
    layout.setBindings({QRhiVertexInputBinding(sizeof(Vertex))});
    layout.setAttributes({
        QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float2, 0),
        QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float2, 2 * sizeof(float)),
        QRhiVertexInputAttribute(0, 2, QRhiVertexInputAttribute::Float, 4 * sizeof(float)),
    });

    pipeline_.reset(rhi()->newGraphicsPipeline());
    pipeline_->setShaderStages({
        QRhiShaderStage(QRhiShaderStage::Vertex, vertexShader_),
        QRhiShaderStage(QRhiShaderStage::Fragment, fragmentShader_),
    });
    pipeline_->setVertexInputLayout(layout);
    pipeline_->setShaderResourceBindings(bindings_.get());
    pipeline_->setRenderPassDescriptor(target->renderPassDescriptor());
    pipeline_->setSampleCount(target->sampleCount());
    pipeline_->setTopology(QRhiGraphicsPipeline::Triangles);
    pipeline_->setCullMode(QRhiGraphicsPipeline::None);
    pipeline_->setDepthTest(false);
    pipeline_->setDepthWrite(false);
    if (!pipeline_->create()) {
        if (!loggedPipelineFailure_) {
            spdlog::error("Failed to create panadapter pipeline");
            loggedPipelineFailure_ = true;
        }
        pipeline_.reset();
        return false;
    }

    passDescriptor_ = target->renderPassDescriptor();
    sampleCount_ = target->sampleCount();
    loggedPipelineFailure_ = false;
    return true;
}

void PanadapterRenderer::synchronize(QQuickRhiItem* item) {
    auto* spectrum = static_cast<SpectrumItem*>(item);
    dbMin_ = spectrum->dbMin_;
    dbMax_ = spectrum->dbMax_;
    waterfallDbMin_ = spectrum->waterfallDbMin_;
    waterfallDbMax_ = spectrum->waterfallDbMax_;

    if (zoom_ != spectrum->zoom_ || viewOffset_ != spectrum->viewOffset_) {
        zoom_ = spectrum->zoom_;
        viewOffset_ = spectrum->viewOffset_;
        viewChanged_ = true;
        spectrumDirty_ = true;
    }
    splitFraction_ = spectrum->view_ == 1 ? 1.0 : (spectrum->view_ == 2 ? 0.0 : spectrum->splitFraction_);
    fillStyle_ = spectrum->colorTrace_ ? spectrum->fillStyle_ : 0;
    theme_ = spectrum->theme_;
    if (view_ != spectrum->view_) {
        view_ = spectrum->view_;
        nextSpectrumTime_ = 0.0;
        spectrumDirty_ = true;
        nextWaterfallTime_ = std::numeric_limits<double>::quiet_NaN();
        waterfallBucket_.clear();
    }
    if (spectrumRate_ != spectrum->spectrumRate_) {
        spectrumRate_ = spectrum->spectrumRate_;
        nextSpectrumTime_ = 0.0;
    }
    waterfallAttack_ = spectrum->waterfallAttack_;
    waterfallDecay_ = spectrum->waterfallDecay_;
    if (peakHold_ != spectrum->peakHold_) {
        peakHold_ = spectrum->peakHold_;
        if (peakHold_) {
            peakResetRequested_ = true;
        }
        spectrumDirty_ = true;
    }
    if (spectrum->reviewDirty_) {
        const auto index = spectrum->reviewIndex_;
        reviewFrame_ = index > 0 && index < spectrum->reviewDepth() ? spectrum->review_[index] : nullptr;
        spectrum->reviewDirty_ = false;
        spectrumDirty_ = true;
    }
    if (waterfallPaused_ != spectrum->waterfallPaused_) {
        waterfallPaused_ = spectrum->waterfallPaused_;
        nextWaterfallTime_ = std::numeric_limits<double>::quiet_NaN();
        waterfallBucket_.clear();
    }
    if (waterfallRate_ != spectrum->waterfallRate_) {
        waterfallRate_ = spectrum->waterfallRate_;
        viewChanged_ = true;
    }
    if (spectrum->peakResetRequested_) {
        spectrum->peakResetRequested_ = false;
        peakResetRequested_ = true;
        spectrumDirty_ = true;
    }

    if (spectrum->clearRequested_) {
        spectrum->clearRequested_ = false;
        resetRequested_ = true;
        incoming_.clear();
        latestFrame_.reset();
        heldPeaks_.clear();
        lastSequence_ = 0;
    }

    if (spectrum->colormap_ != colormap_ || spectrum->waterfallLow_ != waterfallLow_
        || spectrum->waterfallHigh_ != waterfallHigh_) {
        colormap_ = spectrum->colormap_;
        waterfallLow_ = spectrum->waterfallLow_;
        waterfallHigh_ = spectrum->waterfallHigh_;
        lutBytes_ = paletteBytes(colormap_, waterfallLow_, waterfallHigh_);
        lutDirty_ = true;
    }
    if (spectrum->spectrumColormap_ != spectrumColormap_ || spectrum->spectrumLow_ != spectrumLow_
        || spectrum->spectrumHigh_ != spectrumHigh_) {
        spectrumColormap_ = spectrum->spectrumColormap_;
        spectrumLow_ = spectrum->spectrumLow_;
        spectrumHigh_ = spectrum->spectrumHigh_;
        spectrumLutBytes_ = paletteBytes(spectrumColormap_, spectrumLow_, spectrumHigh_);
        lutDirty_ = true;
    }

    for (auto& frame : spectrum->frames_) {
        if (frame) {
            incoming_.push_back(std::move(frame));
        }
    }
    spectrum->frames_.clear();
    trimFrames(incoming_);
}

void PanadapterRenderer::resetWaterfall() {
    spdlog::debug("Waterfall reset: columns={} last_sequence={} sample_rate={}", bins_, lastSequence_, frameSampleRate_);
    writeRow_ = 0;
    texturesDirty_ = true;
    spectrumDirty_ = true;
    waterfallBucket_.clear();
    waterfallSmoothed_.clear();
    nextSpectrumTime_ = 0.0;
    nextWaterfallTime_ = std::numeric_limits<double>::quiet_NaN();
}

void PanadapterRenderer::uploadRows(QRhiResourceUpdateBatch* updates) {
    if (bins_ <= 0 || waterfallTexture_ == nullptr) {
        return;
    }

    const std::uint32_t rowBytes = static_cast<std::uint32_t>(bins_ * 2);
    auto uploadRow = [&](QRhiTexture* texture, const std::vector<float>& row, int destination) {
        const QByteArray bytes = halfBytes(row.data(), row.size());
        QRhiTextureSubresourceUploadDescription description(bytes, static_cast<quint32>(bytes.size()));
        description.setDestinationTopLeft(QPoint(0, destination));
        description.setSourceSize(QSize(bins_, 1));
        description.setDataStride(rowBytes);
        updates->uploadTexture(texture, QRhiTextureUploadDescription(QRhiTextureUploadEntry(0, 0, description)));
    };

    if (peakResetRequested_) {
        heldPeaks_.clear();
        peakResetRequested_ = false;
    }

    for (const auto& frame : incoming_) {
        if (!frame || frame->db.empty() || !(frame->sampleRate > 0.0)) {
            continue;
        }
        latestFrame_ = frame;
        const auto& framePeaks = frame->peakInput();
        if (!peakHold_) heldPeaks_.clear();
        else if (heldPeaks_.size() != framePeaks.size()) heldPeaks_ = framePeaks;
        else {
            for (std::size_t b = 0; b < heldPeaks_.size(); ++b) {
                if (std::isfinite(framePeaks[b])) heldPeaks_[b] = std::max(heldPeaks_[b], framePeaks[b]);
            }
        }
        const double time = frameTime(*frame);
        if (spectrumUpdateDue(time, spectrumRate_, nextSpectrumTime_)) spectrumDirty_ = true;
        hasFrame_ = true;
        if (waterfallPaused_ || view_ == 1) continue;
        if (!std::isfinite(nextWaterfallTime_)) {
            nextWaterfallTime_ = time;
        }
        const auto projected = projectPeaks(framePeaks, bins_, frame->sampleRate, zoom_, viewOffset_);
        if (waterfallBucket_.size() != projected.size()) {
            waterfallBucket_ = projected;
        } else {
            for (std::size_t x = 0; x < projected.size(); ++x) {
                waterfallBucket_[x] = std::max(waterfallBucket_[x], projected[x]);
            }
        }

        // A manual row rate keeps a fixed time scale. Unlimited mode writes
        // only real incoming frames, without padding the history with copies.
        const double period = waterfallRate_ > 0.0 ? 1.0 / waterfallRate_ : 0.0;
        if (period == 0.0 || time + 1.0e-9 >= nextWaterfallTime_) {
            const auto elapsedRows = period == 0.0 ? std::uint64_t{1}
                : static_cast<std::uint64_t>(std::floor((time - nextWaterfallTime_ + 1.0e-9) / period)) + 1;
            const auto rowsToWrite = std::min<std::uint64_t>(elapsedRows, static_cast<std::uint64_t>(rows_));
            if (writeRow_ < 3) {
                spdlog::debug("Waterfall upload: sequence={} seconds={} rows={} write_row={} peak_db={}",
                              frame->sequence, time, rowsToWrite, writeRow_,
                              *std::max_element(waterfallBucket_.begin(), waterfallBucket_.end()));
            }
            if (elapsedRows > rowsToWrite) {
                writeRow_ = static_cast<std::uint32_t>((writeRow_ + elapsedRows - rowsToWrite)
                                                      % static_cast<std::uint64_t>(rows_));
            }
            if (waterfallSmoothed_.size() != waterfallBucket_.size()) {
                waterfallSmoothed_ = waterfallBucket_;
            } else {
                for (std::size_t x = 0; x < waterfallBucket_.size(); ++x) {
                    const float sample = waterfallBucket_[x];
                    const float retention = static_cast<float>(sample >= waterfallSmoothed_[x] ? waterfallAttack_ : waterfallDecay_);
                    waterfallSmoothed_[x] = std::lerp(sample, waterfallSmoothed_[x], retention);
                }
            }
            for (std::uint64_t r = 0; r < rowsToWrite; ++r) {
                uploadRow(waterfallTexture_.get(), waterfallSmoothed_, static_cast<int>(writeRow_));
                writeRow_ = (writeRow_ + 1u) % static_cast<std::uint32_t>(rows_);
            }
            if (period > 0.0) nextWaterfallTime_ += static_cast<double>(elapsedRows) * period;
            std::fill(waterfallBucket_.begin(), waterfallBucket_.end(), kFloorDb);
        }
    }
    incoming_.clear();

    const auto& trace = reviewFrame_ ? reviewFrame_ : latestFrame_;
    if (view_ != 2 && spectrumDirty_ && trace) {
        const auto live = projectPeaks(trace->db, bins_, trace->sampleRate, zoom_, viewOffset_);
        uploadRow(spectrumTexture_.get(), live, 0);
        if (peakHold_) {
            const auto peaks = projectPeaks(heldPeaks_.empty() ? latestFrame_->peakInput() : heldPeaks_, bins_,
                                            latestFrame_->sampleRate, zoom_, viewOffset_);
            uploadRow(peakTexture_.get(), peaks, 0);
        }
        spectrumDirty_ = false;
        hasFrame_ = true;
    }
}

void PanadapterRenderer::buildGeometry() {
    vertices_.clear();
    const float spectrumTop = 1.0f;
    const float spectrumBottom = 1.0f - 2.0f * static_cast<float>(splitFraction_);
    if (view_ != 2) appendQuad(vertices_, spectrumTop, spectrumBottom, 0.0f, 1.0f, 0.0f);
    if (view_ != 1) appendQuad(vertices_, spectrumBottom, -1.0f, 0.0f, 1.0f, 1.0f);
}

void PanadapterRenderer::render(QRhiCommandBuffer* cb) {
    QRhiRenderTarget* target = renderTarget();
    if (target == nullptr || target->pixelSize().isEmpty()) {
        return;
    }

    if (!ensureStaticResources()) {
        return;
    }

    auto* updates = rhi()->nextResourceUpdateBatch();

    if (resetRequested_) {
        resetWaterfall();
        hasFrame_ = false;
        resetRequested_ = false;
    }

    if (!incoming_.empty()) {
        const auto& first = incoming_.front();
        if (first && (first->sampleRate != frameSampleRate_ || first->fftSize != frameFftSize_
                      || first->sequence <= lastSequence_)) {
            resetWaterfall();
            heldPeaks_.clear();
        }
        const auto& last = incoming_.back();
        if (last) {
            lastSequence_ = last->sequence;
            frameSampleRate_ = last->sampleRate;
            frameFftSize_ = last->fftSize;
        }
    }
    if (viewChanged_) {
        // Reusing old rows after zoom/pan would put them under incorrect RF
        // labels. Live/held spectra are reprojected immediately from full bins.
        resetWaterfall();
        viewChanged_ = false;
    }
    const int textureLimit = std::max(1, rhi()->resourceLimit(QRhi::TextureSizeMax));
    const int columns = std::clamp(target->pixelSize().width(), 1, std::min(textureLimit, 8192));
    ensureTextures(columns);

    if (texturesDirty_ && spectrumTexture_ && peakTexture_ && waterfallTexture_ && bins_ > 0) {
        auto uploadFull = [&](QRhiTexture* texture, const QByteArray& bytes, int width, int height,
                              quint32 stride) {
            QRhiTextureSubresourceUploadDescription description(bytes.constData(),
                                                                static_cast<quint32>(bytes.size()));
            description.setSourceSize(QSize(width, height));
            description.setDataStride(stride);
            updates->uploadTexture(texture,
                                   QRhiTextureUploadDescription(QRhiTextureUploadEntry(0, 0, description)));
        };
        uploadFull(spectrumTexture_.get(), initialSpectrum_, bins_, 1, static_cast<quint32>(bins_ * 2));
        uploadFull(peakTexture_.get(), initialSpectrum_, bins_, 1, static_cast<quint32>(bins_ * 2));
        uploadFull(waterfallTexture_.get(), initialWaterfall_, bins_, rows_, static_cast<quint32>(bins_ * 2));
        texturesDirty_ = false;
    }

    if (lutDirty_ && lutTexture_ && !lutBytes_.isEmpty()) {
        QRhiTextureSubresourceUploadDescription description(lutBytes_.constData(),
                                                            static_cast<quint32>(lutBytes_.size()));
        description.setSourceSize(QSize(256, 1));
        description.setDataStride(256u * 4u);
        updates->uploadTexture(lutTexture_.get(),
                               QRhiTextureUploadDescription(QRhiTextureUploadEntry(0, 0, description)));
        QRhiTextureSubresourceUploadDescription spectrumDescription(spectrumLutBytes_, static_cast<quint32>(spectrumLutBytes_.size()));
        updates->uploadTexture(spectrumLutTexture_.get(),
                               QRhiTextureUploadDescription(QRhiTextureUploadEntry(0, 0, spectrumDescription)));
        lutDirty_ = false;
    }

    uploadRows(updates);

    Uniforms uniforms{};
    uniforms.p0[0] = static_cast<float>(splitFraction_);
    uniforms.p0[1] = static_cast<float>(dbMin_);
    uniforms.p0[2] = static_cast<float>(dbMax_);
    uniforms.p0[3] = static_cast<float>(target->pixelSize().height() * splitFraction_);
    uniforms.p1[0] = static_cast<float>(target->pixelSize().width());
    uniforms.p1[1] = static_cast<float>(fillStyle_);
    uniforms.p2[0] = static_cast<float>(theme_);
    uniforms.p2[1] = static_cast<float>(waterfallDbMin_);
    uniforms.p2[2] = static_cast<float>(waterfallDbMax_);
    uniforms.p1[2] = peakHold_ && !reviewFrame_ ? 1.0f : 0.0f;
    uniforms.p1[3] = rows_ > 0 ? static_cast<float>(writeRow_) / static_cast<float>(rows_) : 0.0f;

    buildGeometry();
    updates->updateDynamicBuffer(vertexBuffer_.get(), 0,
                                 static_cast<quint32>(vertices_.size() * sizeof(Vertex)), vertices_.data());
    updates->updateDynamicBuffer(uniformBuffer_.get(), 0, static_cast<quint32>(sizeof(Uniforms)), &uniforms);
    cb->resourceUpdate(updates);

    const QColor clearColor = theme_ == 2 && view_ != 2 ? QColor("#dfe8f2") : QColor("#040609");

    if (!hasFrame_ || !ensurePipeline()) {
        cb->beginPass(target, clearColor, {1.0f, 0});
        cb->endPass();
        return;
    }

    cb->beginPass(target, clearColor, {1.0f, 0});
    cb->setGraphicsPipeline(pipeline_.get());
    cb->setViewport(QRhiViewport(0.0f, 0.0f, static_cast<float>(target->pixelSize().width()),
                                 static_cast<float>(target->pixelSize().height())));
    cb->setShaderResources(bindings_.get());
    QRhiCommandBuffer::VertexInput vertexInput(vertexBuffer_.get(), 0);
    cb->setVertexInput(0, 1, &vertexInput);
    cb->draw(static_cast<quint32>(vertices_.size()));
    cb->endPass();
}

SpectrumItem::SpectrumItem(QQuickItem* parent) : QQuickRhiItem(parent) {
    setSampleCount(1);
    setMirrorVertically(false);
    setAlphaBlending(false);
}

QQuickRhiItemRenderer* SpectrumItem::createRenderer() {
    return new PanadapterRenderer();
}

void SpectrumItem::pushFrame(std::shared_ptr<const SpectrumFrame> frame) {
    if (!frame) {
        return;
    }
    if (frame->fftSize && frame->sampleRate > 0.0) {
        const auto size = static_cast<int>(frame->fftSize);
        const double time = frameTime(*frame);
        if (size != frameSize_ || time <= lastFrameTime_) {
            nextSpectrumTime_ = 0.0;
            frameSize_ = size;
            waterfallTimingStart_ = -1.0;
            if (waterfallRate_ == 0.0 && waterfallSecondsEstimate_ != 0.0) {
                waterfallSecondsEstimate_ = 0.0;
                emit waterfallSecondsChanged();
            }
        }
        if (!review_.empty() && (review_.front()->centerFrequency != frame->centerFrequency ||
            review_.front()->sampleRate != frame->sampleRate || review_.front()->fftSize != frame->fftSize || time <= lastFrameTime_)) resetReview();
        if (!waterfallPaused_) rememberFrame(frame);
        lastFrameTime_ = time;
        if (waterfallRate_ == 0.0 && view_ != 1 && !waterfallPaused_) observeWaterfallRow(time);
        if (spectrumUpdateDue(time, spectrumRate_, nextSpectrumTime_)) {
            measuredFrame_ = frame;
            hasPeak_ = std::isfinite(frame->peakDb) && frame->peakDb > kFloorDb;
            peakOffset_ = (static_cast<double>(frame->peakBin) / frame->fftSize - 0.5) * frame->sampleRate;
            peakPower_ = frame->peakDb;
            emit peakChanged();
        }
    }
    frames_.push_back(std::move(frame));
    trimFrames(frames_);
    update();
}

double SpectrumItem::waterfallSeconds() const {
    return waterfallRate_ > 0.0 ? kWaterfallRows / waterfallRate_ : waterfallSecondsEstimate_;
}

void SpectrumItem::observeWaterfallRow(double sampleTime) {
    if (waterfallTimingStart_ < 0.0) {
        waterfallTimingStart_ = sampleTime;
        waterfallTimingRows_ = 0;
        return;
    }
    ++waterfallTimingRows_;
    const double elapsed = sampleTime - waterfallTimingStart_;
    // Estimate the time spanned by the row buffer from delivered rows, using
    // the source's sample clock so skipped analyses don't compress the scale.
    if (elapsed < 1.0) return;
    const double estimate = elapsed * kWaterfallRows / waterfallTimingRows_;
    waterfallTimingStart_ = sampleTime;
    waterfallTimingRows_ = 0;
    if (waterfallSecondsEstimate_ == 0.0 || std::abs(estimate - waterfallSecondsEstimate_) > 0.05) {
        waterfallSecondsEstimate_ = estimate;
        emit waterfallSecondsChanged();
    }
}

double SpectrumItem::binPower(double hz) const {
    const auto& f = reviewIndex_ > 0 && reviewIndex_ < reviewDepth() ? review_[reviewIndex_] : measuredFrame_;
    if (f && f->sampleRate>0 && !f->db.empty()) {
        const double bin=((hz-f->centerFrequency)/f->sampleRate+.5)*f->db.size();
        if (bin>=0 && bin<f->db.size()) return f->db[std::min(f->db.size()-1,std::size_t(bin+.5))];
    }
    return std::numeric_limits<double>::quiet_NaN();
}
namespace {
std::size_t frameStorage(const SpectrumFrame& f) {
    return sizeof(f) + (f.db.capacity() + f.rawDb.capacity() + f.maxDb.capacity()) * sizeof(float);
}
}
void SpectrumItem::rememberFrame(const std::shared_ptr<const SpectrumFrame>& frame) {
    const auto bytes = frameStorage(*frame);
    constexpr std::size_t budget = 96u << 20;
    while (!review_.empty() && (review_.size() >= 256 || reviewBytes_ + bytes > budget)) {
        reviewBytes_ -= frameStorage(*review_.back()); review_.pop_back();
    }
    if (bytes <= budget) { review_.push_front(frame); reviewBytes_ += bytes; }
}
void SpectrumItem::resetReview() {
    review_.clear(); reviewBytes_ = 0; reviewIndex_ = 0; reviewDirty_ = true; emit reviewChanged();
}
double SpectrumItem::reviewAge() const {
    return review_.empty() ? 0 : frameTime(*review_.front()) - frameTime(*review_[reviewIndex_]);
}
void SpectrumItem::stepReview(int delta) {
    if (!waterfallPaused_ || review_.empty()) return;
    const int next = std::clamp(reviewIndex_ + std::clamp(delta, -256, 256), 0, reviewDepth() - 1);
    if (next == reviewIndex_) return;
    reviewIndex_ = next; reviewDirty_ = true; emit reviewChanged(); emit peakChanged(); update();
}
void SpectrumItem::clearHistory() {
    resetReview();
    measuredFrame_.reset();
    frames_.clear();
    waterfallTimingStart_ = -1.0;
    if (waterfallSecondsEstimate_ != 0.0) {
        waterfallSecondsEstimate_ = 0.0;
        emit waterfallSecondsChanged();
    }
    frameSize_ = 0;
    hasPeak_ = false;
    lastFrameTime_ = -1.0;
    nextSpectrumTime_ = 0.0;
    emit peakChanged();
    clearRequested_ = true;
    update();
}

void SpectrumItem::setDisplayOptions(int view, int theme, int fillStyle, int spectrumColormap,
                                     const QColor& spectrumLow, const QColor& spectrumHigh,
                                     const QColor& waterfallLow, const QColor& waterfallHigh,
                                     double spectrumRate, double waterfallAttack, double waterfallDecay) {
    if (view_ != view) waterfallTimingStart_ = -1.0;
    view_ = view;
    theme_ = theme;
    fillStyle_ = fillStyle;
    spectrumColormap_ = spectrumColormap;
    spectrumLow_ = spectrumLow;
    spectrumHigh_ = spectrumHigh;
    waterfallLow_ = waterfallLow;
    waterfallHigh_ = waterfallHigh;
    if (spectrumRate_ != spectrumRate) nextSpectrumTime_ = 0.0;
    spectrumRate_ = spectrumRate;
    waterfallAttack_ = waterfallAttack;
    waterfallDecay_ = waterfallDecay;
    update();
}

void SpectrumItem::setDbRange(double minimum, double maximum) {
    if (!std::isfinite(minimum) || !std::isfinite(maximum)) return;
    minimum = std::clamp(minimum, -200.0, 10.0);
    maximum = std::clamp(maximum, minimum + 10.0, 20.0);
    if (minimum == dbMin_ && maximum == dbMax_) return;
    dbMin_ = minimum;
    dbMax_ = maximum;
    emit displayChanged();
    update();
}

void SpectrumItem::setWaterfallRange(double minimum, double maximum) {
    if (waterfallDbMin_ == minimum && waterfallDbMax_ == maximum) return;
    waterfallDbMin_ = minimum;
    waterfallDbMax_ = maximum;
    emit displayChanged();
    update(); // The ring stores dB values, so this also recolors its history.
}

void SpectrumItem::setDbMin(double value) {
    if (std::isfinite(value)) setDbRange(std::min(value, dbMax_ - 10.0), dbMax_);
}

void SpectrumItem::setDbMax(double value) {
    setDbRange(dbMin_, value);
}

void SpectrumItem::setColorTrace(bool value) {
    if (colorTrace_ == value) return;
    colorTrace_ = value;
    emit displayChanged();
    update();
}

void SpectrumItem::setColormap(int value) {
    value = std::clamp(value, 0, 5);
    if (value == colormap_) {
        return;
    }
    colormap_ = value;
    emit displayChanged();
    update();
}

void SpectrumItem::setZoom(double value) {
    if (!std::isfinite(value)) {
        return;
    }
    if (value <= 0.0) return;
    value = std::min(value, kMaxSpectrumZoom);
    if (value == zoom_) {
        return;
    }
    zoom_ = value;
    emit zoomChanged();
    update();
}

void SpectrumItem::setViewOffset(double value) {
    if (!std::isfinite(value) || value == viewOffset_) {
        return;
    }
    viewOffset_ = value;
    emit viewOffsetChanged();
    update();
}

void SpectrumItem::setPeakHold(bool value) {
    if (value == peakHold_) {
        return;
    }
    peakHold_ = value;
    emit peakHoldChanged();
    update();
}

void SpectrumItem::setWaterfallPaused(bool value) {
    if (value == waterfallPaused_) {
        return;
    }
    waterfallPaused_ = value;
    reviewIndex_ = 0; reviewDirty_ = true; emit reviewChanged();
    waterfallTimingStart_ = -1.0;
    emit waterfallPausedChanged();
    update();
}

void SpectrumItem::setWaterfallRate(double value) {
    if (!std::isfinite(value)) {
        return;
    }
    if (value != 0.0) value = std::clamp(value, 1.0, double(kMaxDisplayRefreshRate));
    if (value == waterfallRate_) {
        return;
    }
    waterfallRate_ = value;
    waterfallTimingStart_ = -1.0;
    waterfallSecondsEstimate_ = 0.0;
    emit waterfallRateChanged();
    emit waterfallSecondsChanged();
    update();
}

void SpectrumItem::setSplitFraction(double value) {
    if (!std::isfinite(value)) {
        return;
    }
    value = std::clamp(value, 0.2, 0.8);
    if (value == splitFraction_) {
        return;
    }
    splitFraction_ = value;
    emit splitFractionChanged();
    update();
}

void SpectrumItem::resetPeakHold() {
    peakResetRequested_ = true;
    update();
}

} // namespace sdrx
