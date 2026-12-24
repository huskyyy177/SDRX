#include "ui/AudioWaterfall.h"
#include "ui/AudioPlot.h"
#include "ui/PlotResources.h"
#include "ui/Theme.h"
#include "app/AudioAnalyzerModel.h"
#include <QPointer>
#include <QtCore/qfloat16.h>
#include <rhi/qrhi.h>
#include <algorithm>
#include <array>
#include <memory>

namespace sdrx {
namespace {
struct QuadVertex { float x,y,u,v,mode; };
constexpr std::array<QuadVertex,6> quad{{
    {-1,1,0,0,1},{1,1,1,0,1},{1,-1,1,1,1},
    {-1,1,0,0,1},{1,-1,1,1,1},{-1,-1,0,1,1}
}};
struct View {
    float first, span, rows, head;
    float width, height, bottom, range;
    float gap[4];
};
} // namespace

// Keep raw dB rows on the graphics device. Zoom, range and color changes
// require only new uniforms or a 256-entry LUT, never a new FFT or history.
class AudioWaterfallRenderer final : public QQuickRhiItemRenderer {
    using Row = std::shared_ptr<const audio::Line>;
    QPointer<AudioWaterfall> item_;
    std::weak_ptr<const audio::Line> newest_;
    std::vector<Row> incoming_;
    QSize size_;
    View view_{};
    int head_ = 0, first_ = -1;
    bool reset_ = false, paletteDirty_ = true, reported_ = false, failed_ = false;
    QByteArray palette_;
    QShader vertex_, fragment_;
    std::unique_ptr<QRhiBuffer> quad_, uniforms_;
    std::unique_ptr<QRhiTexture> history_, lut_;
    std::unique_ptr<QRhiSampler> sampler_;
    std::unique_ptr<QRhiShaderResourceBindings> bindings_;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline_;
    QRhiRenderPassDescriptor* pass_ = nullptr;

    void initialize(QRhiCommandBuffer*) override {
        if (!vertex_.isValid()) vertex_ = loadShader(":/shaders/panadapter.vert.qsb");
        if (!fragment_.isValid()) fragment_ = loadShader(":/shaders/audio-waterfall.frag.qsb");
    }

    void synchronize(QQuickRhiItem* raw) override {
        auto* surface = static_cast<AudioWaterfall*>(raw);
        item_ = surface;
        const auto& plot = *surface->plot_;
        const auto* model = plot.model_.data();
        if (!model || !plot.theme_ || failed_) return;
        const auto& history = model->history();
        const auto& options = plot.options_;
        const auto size = QSize(int(model->settings().fftSize/2+1),plot.rows());
        const int first = plot.firstRow();
        const int count = std::min(int(history.size())-first,size.height());
        int added = count;
        bool existing = false;
        if (size == size_ && first == first_) {
            if (const auto last = newest_.lock()) {
                for (int i=0; i<count; ++i) {
                    if (history[first+i] == last) {
                        added = i;
                        existing = true;
                        break;
                    }
                }
            } else if (count==0 && !hadRows_) existing = true;
        }
        // Keep only immutable row handles under the scene graph sync barrier.
        // Conversion to half floats occurs after the GUI thread is released.
        if (!existing || !incoming_.empty()) {
            reset_ = true;
            added = count;
        }
        incoming_.assign(history.begin()+first,history.begin()+first+added);
        newest_ = count ? history[first] : Row{};
        hadRows_ = count != 0;
        size_ = size;
        first_ = first;
        const auto binHz = model->sampleRate()/model->settings().fftSize;
        view_.first = float(model->lowHz()/binHz);
        view_.span = float((model->highHz()-model->lowHz())/binHz);
        view_.rows = float(size.height());
        view_.range = std::max(1.f,options.value("range",100).toFloat());
        view_.bottom = options.value("top",0).toFloat()-view_.range;
        const QColor danger = plot.theme_->danger();
        view_.gap[0]=danger.redF(); view_.gap[1]=danger.greenF(); view_.gap[2]=danger.blueF(); view_.gap[3]=1;
        const auto index = options.value("palette").toInt();
        const auto low = options.value("paletteLow").value<QColor>();
        const auto high = options.value("paletteHigh").value<QColor>();
        if (paletteIndex_ != index || low != low_ || high != high_) {
            palette_ = paletteBytes(index,low,high);
            paletteIndex_ = index;
            low_ = low; high_ = high;
            paletteDirty_ = true;
        }
    }

    bool hadRows_ = false;
    int paletteIndex_ = -1;
    QColor low_,high_;

    bool resources() {
        auto* target=renderTarget();
        if (!vertex_.isValid() || !fragment_.isValid() || !rhi()->isTextureFormatSupported(QRhiTexture::R16F) ||
            std::max(size_.width(),size_.height()) > rhi()->resourceLimit(QRhi::TextureSizeMax)) return false;
        if (!quad_) {
            quad_.reset(rhi()->newBuffer(QRhiBuffer::Immutable,QRhiBuffer::VertexBuffer,sizeof(quad)));
            uniforms_.reset(rhi()->newBuffer(QRhiBuffer::Dynamic,QRhiBuffer::UniformBuffer,sizeof(View)));
            sampler_.reset(rhi()->newSampler(QRhiSampler::Nearest,QRhiSampler::Nearest,QRhiSampler::None,
                                            QRhiSampler::ClampToEdge,QRhiSampler::ClampToEdge));
            lut_.reset(rhi()->newTexture(QRhiTexture::RGBA8,{256,1}));
            if (!quad_->create() || !uniforms_->create() || !sampler_->create() || !lut_->create()) return false;
        }
        if (!history_ || history_->pixelSize()!=size_) {
            pipeline_.reset();
            bindings_.reset();
            history_.reset(rhi()->newTexture(QRhiTexture::R16F,size_));
            if (!history_->create()) return false;
            reset_ = true;
        }
        if (pipeline_ && pass_==target->renderPassDescriptor()) return true;
        pipeline_.reset();
        bindings_.reset(rhi()->newShaderResourceBindings());
        using Binding = QRhiShaderResourceBinding;
        bindings_->setBindings({
            Binding::uniformBuffer(0,Binding::FragmentStage,uniforms_.get()),
            Binding::sampledTexture(1,Binding::FragmentStage,history_.get(),sampler_.get()),
            Binding::sampledTexture(2,Binding::FragmentStage,lut_.get(),sampler_.get())
        });
        if (!bindings_->create()) return false;
        QRhiVertexInputLayout layout;
        layout.setBindings({QRhiVertexInputBinding(sizeof(QuadVertex))});
        layout.setAttributes({QRhiVertexInputAttribute(0,0,QRhiVertexInputAttribute::Float2,0),
                              QRhiVertexInputAttribute(0,1,QRhiVertexInputAttribute::Float2,2*sizeof(float)),
                              QRhiVertexInputAttribute(0,2,QRhiVertexInputAttribute::Float,4*sizeof(float))});
        pipeline_.reset(rhi()->newGraphicsPipeline());
        pipeline_->setShaderStages({{QRhiShaderStage::Vertex,vertex_},{QRhiShaderStage::Fragment,fragment_}});
        pipeline_->setVertexInputLayout(layout);
        pipeline_->setShaderResourceBindings(bindings_.get());
        pass_ = target->renderPassDescriptor();
        pipeline_->setRenderPassDescriptor(pass_);
        pipeline_->setSampleCount(target->sampleCount());
        pipeline_->setTopology(QRhiGraphicsPipeline::Triangles);
        pipeline_->setCullMode(QRhiGraphicsPipeline::None);
        return pipeline_->create();
    }

    bool quadDirty_ = true;

    void upload(QRhiResourceUpdateBatch* batch, int row, int height, int source) {
        if (height<=0) return;
        const int bins = size_.width();
        QByteArray data(qsizetype(bins)*height*sizeof(qfloat16),Qt::Uninitialized);
        auto* out = reinterpret_cast<qfloat16*>(data.data());
        for (int i=0; i<height; ++i) {
            if (source+i>=int(incoming_.size())) std::fill_n(out,bins,qfloat16(-300.f));
            else {
                const auto& values = incoming_[source+i]->bins;
                if (int(values.size())!=bins) std::fill_n(out,bins,qfloat16(2048.f));
                else qFloatToFloat16(out,values.data(),bins);
            }
            out+=bins;
        }
        QRhiTextureSubresourceUploadDescription part(data);
        part.setDestinationTopLeft({0,row});
        part.setSourceSize({bins,height});
        part.setDataStride(bins*sizeof(qfloat16));
        batch->uploadTexture(history_.get(),QRhiTextureUploadDescription(QRhiTextureUploadEntry(0,0,part)));
    }

    void report(bool ready) {
        if (reported_ && ready) return;
        reported_ = true;
        if (!item_) return;
        QMetaObject::invokeMethod(item_,[surface=item_,ready] {
            if (!surface) return;
            surface->ready_ = ready;
            surface->plot_->setOpaquePainting(!ready);
            surface->plot_->update();
            if (!ready) surface->setVisible(false);
        },Qt::QueuedConnection);
    }

    void render(QRhiCommandBuffer* cb) override {
        auto* target=renderTarget();
        if (!target || target->pixelSize().isEmpty() || size_.isEmpty() || failed_) return;
        if (!resources()) {
            failed_ = true;
            spdlog::warn("Using the software audio waterfall on this graphics device");
            report(false);
            return;
        }
        auto* batch = rhi()->nextResourceUpdateBatch();
        if (quadDirty_) {
            batch->uploadStaticBuffer(quad_.get(),quad.data());
            quadDirty_ = false;
        }
        if (paletteDirty_) {
            QRhiTextureSubresourceUploadDescription data(palette_);
            data.setSourceSize({256,1});
            batch->uploadTexture(lut_.get(),QRhiTextureUploadDescription(QRhiTextureUploadEntry(0,0,data)));
            paletteDirty_ = false;
        }
        const int count = int(incoming_.size()), height = size_.height();
        if (reset_) {
            head_ = 0;
            upload(batch,0,height,0);
            reset_ = false;
        } else if (count) {
            head_ = (head_ + height - count) % height;
            const auto part = std::min(count,height-head_);
            upload(batch,head_,part,0);
            upload(batch,0,count-part,part);
        }
        incoming_.clear();
        view_.head = float(head_);
        view_.width = float(target->pixelSize().width());
        view_.height = float(target->pixelSize().height());
        batch->updateDynamicBuffer(uniforms_.get(),0,sizeof(View),&view_);
        cb->resourceUpdate(batch);
        cb->beginPass(target,Qt::black,{1.f,0});
        cb->setGraphicsPipeline(pipeline_.get());
        cb->setViewport({0,0,view_.width,view_.height});
        cb->setShaderResources(bindings_.get());
        QRhiCommandBuffer::VertexInput vertices(quad_.get(),0);
        cb->setVertexInput(0,1,&vertices);
        cb->draw(quint32(quad.size()));
        cb->endPass();
        if (item_) item_->uploads_.fetch_add(count,std::memory_order_relaxed);
        report(true);
    }
};

AudioWaterfall::AudioWaterfall(AudioPlot* parent) : QQuickRhiItem(parent), plot_(parent) {
    setZ(-1);
    setSampleCount(1);
    setAlphaBlending(false);
}
QQuickRhiItemRenderer* AudioWaterfall::createRenderer() { return new AudioWaterfallRenderer; }

} // namespace sdrx
