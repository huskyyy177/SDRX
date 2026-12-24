#include "ui/AudioPlot.h"
#include "app/AudioAnalyzerModel.h"
#include "app/UiText.h"
#include "ui/AudioWaterfall.h"
#include "ui/PlotResources.h"
#include "ui/Theme.h"

#include <QPainter>
#include <QPainterPath>
#include <QQuickWindow>
#include <algorithm>
#include <array>
#include <cmath>
#include <tuple>

namespace sdrx {
namespace {
using audio::Trace;

QColor alpha(QColor color, double opacity) {
    color.setAlphaF(float(opacity));
    return color;
}

QString number(double value, int decimals = 1) {
    return std::isfinite(value) && value > -250 ? QString::number(value,'f',decimals) : QStringLiteral("—");
}

QString frequencyText(double hz) {
    if (hz < 1000.) return number(hz,0);
    const int decimals = std::abs(std::remainder(hz, 1000.)) < .01 ? 0 :
                         std::abs(std::remainder(hz, 100.)) < .01 ? 1 : 2;
    return number(hz/1000.,decimals) + "k";
}

double interval(double span, double divisions) {
    const auto step = span/std::max(1., divisions);
    const auto base = std::pow(10., std::floor(std::log10(step)));
    for (double multiple : {1., 2., 2.5, 5., 10.})
        if (multiple*base >= step) return multiple*base;
    return base*10.;
}

void axes(QPainter& painter, const Theme& theme, const QRectF& rect,
          double left, double right, double top, double bottom, bool hz, bool overlay = false) {
    const double scale = theme.uiScale();
    const auto grid = overlay ? QColor(225,238,255,42) : alpha(theme.border(), .72);
    const auto muted = theme.textMuted();
    const double step = interval(right-left, rect.width()/(60*scale));
    const auto ticks = int(std::ceil((right-left)/step))+1;
    const auto first = std::ceil(left/step)*step;
    for (int i = 0; i < ticks; ++i) {
        const double value = first + i*step;
        if (value > right+.00001) break;
        const double x = rect.left() + rect.width()*(value-left)/(right-left);
        painter.setPen(grid);
        painter.drawLine(QPointF(x,rect.top()), QPointF(x,rect.bottom()));
        const auto text = hz ? (step < 100 ? number(value,0) : frequencyText(value)) :
            number(value, step < .1 ? 2 : (step != std::floor(step) ? 1 : 0));
        const auto w = painter.fontMetrics().horizontalAdvance(text)+4;
        painter.setPen(muted);
        painter.drawText(QRectF(std::min(x-w*.5,rect.right()+6-w),rect.bottom()+2,w,18*scale),
                         Qt::AlignCenter, text);
    }
    const auto dy = interval(std::abs(bottom-top), rect.height()/(32*scale));
    const double min = std::min(top,bottom), max = std::max(top,bottom);
    for (double value = std::ceil(min/dy)*dy; value <= max+dy*.0001; value += dy) {
        const double y = rect.top()+rect.height()*(value-top)/(bottom-top);
        painter.setPen(grid);
        painter.drawLine(QPointF(rect.left(),y), QPointF(rect.right(),y));
        painter.setPen(muted);
        painter.drawText(QRectF(0, y-10*scale, rect.left()-6,20*scale), Qt::AlignRight|Qt::AlignVCenter,
                         number(std::abs(value) < dy*.001 ? 0. : value, dy < .1 ? 2 : (dy != std::floor(dy) ? 1 : 0)));
    }
}

// Map an exact bin interval onto screen columns. Preserve narrow peaks and
// leave real gaps in the path wherever the transfer estimate is invalid.
template<class Read>
void curve(QPainter& p, const QRectF& rect, double first, double last, double top, double bottom,
           QColor stroke, Read read, bool fill = false, double width = 1.4, bool wrapPhase = false) {
    if (last <= first || bottom == top) return;
    const int columns = std::max(1, std::min(int(rect.width()), int(std::ceil(last-first))));
    QPainterPath path;
    bool penDown = false;
    double previous = 0;
    for (int i = 0; i <= columns; ++i) {
        const auto step = (last-first)/columns;
        const auto a = std::max(int(std::ceil(first)), int(std::ceil(first+(i-.5)*step)));
        const auto b = std::min(int(std::floor(last)), int(std::ceil(first+(i+.5)*step))-1);
        double value = -INFINITY;
        for (int k=a; k<=b; ++k) value = std::max(value, double(read(k)));
        if (!std::isfinite(value)) { penDown = false; continue; }
        const double x = rect.left()+rect.width()*i/columns;
        const double y = rect.top()+rect.height()*std::clamp((value-top)/(bottom-top), -.2, 1.2);
        if (!penDown || (wrapPhase && std::abs(previous-value)>180.)) path.moveTo(x,y);
        else path.lineTo(x,y);
        previous = value;
        penDown = true;
    }
    p.save();
    p.setClipRect(rect);
    if (fill && !path.isEmpty()) {
        auto body = path;
        body.lineTo(rect.bottomRight());
        body.lineTo(rect.bottomLeft());
        body.closeSubpath();
        QLinearGradient gradient(rect.topLeft(),rect.bottomLeft());
        gradient.setColorAt(0.,alpha(stroke,.38));
        gradient.setColorAt(1.,alpha(stroke,.015));
        p.fillPath(body,gradient);
    }
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(stroke,width,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    p.drawPath(path);
    p.restore();
}
template<class Read>
QPainterPath envelope(const QRectF& rect, std::size_t count, std::size_t span, double scale, Read read) {
    QPainterPath path;
    const auto xstep = rect.width()/double(span);
    const auto y = [&](double value) { return rect.center().y()-rect.height()*.5*value/scale; };
    path.moveTo(rect.left(), y(read(0)));
    for (std::size_t k = 0; k < count;) {
        const auto column = int(k*xstep);
        auto min = k, max = k;
        while (++k < count && int(k*xstep) == column) {
            if (read(k) < read(min)) min = k;
            if (read(k) > read(max)) max = k;
        }
        if (min > max) std::swap(min,max);
        path.lineTo(rect.left()+min*xstep, y(read(min)));
        if (min != max) path.lineTo(rect.left()+max*xstep, y(read(max)));
    }
    return path;
}
} // namespace

AudioPlot::AudioPlot(QQuickItem* parent) : QQuickPaintedItem(parent) {
    setOpaquePainting(true);
    connect(this,&QQuickItem::windowChanged,this,[this] { refreshSurface(); });
    connect(this,&QQuickItem::visibleChanged,this,[this] { if (isVisible()) refreshPlot(); });
}

bool AudioPlot::accelerated() const { return surface_ && surface_->ready(); }
std::uint64_t AudioPlot::uploadedRows() const { return surface_ ? surface_->uploadedRows() : 0; }

void AudioPlot::geometryChange(const QRectF& rect, const QRectF& previous) {
    QQuickPaintedItem::geometryChange(rect,previous);
    refreshSurface();
}

void AudioPlot::refreshSurface() {
    if (mode_ != Waterfall || !window() || !model_ || !model_->active()) {
        raster_ = {};
        if (surface_) {
            delete surface_;
            surface_ = nullptr;
            setOpaquePainting(true);
        }
        return;
    }
    if (!surface_) {
        const auto api = window()->rendererInterface()->graphicsApi();
        if (api == QSGRendererInterface::Software || api == QSGRendererInterface::Unknown
            || api == QSGRendererInterface::Null) return;
        surface_ = new AudioWaterfall(this);
    }
    const auto rect = area();
    surface_->setPosition(rect.topLeft());
    surface_->setSize(rect.size().expandedTo(QSizeF(0,0)));
    refreshPlot();
}

void AudioPlot::refreshPlot() {
    if (!isVisible()) return;
    if (surface_) surface_->update();
    update();
}

QObject* AudioPlot::analyzer() const { return model_; }
QObject* AudioPlot::theme() const { return theme_; }

void AudioPlot::setAnalyzer(QObject* value) {
    if (model_ == value) return;
    if (model_) disconnect(model_, nullptr, this, nullptr);
    model_ = qobject_cast<AudioAnalyzerModel*>(value);
    if (model_) {
        connect(model_, &AudioAnalyzerModel::frameChanged, this, &AudioPlot::refreshPlot);
        connect(model_, &AudioAnalyzerModel::viewChanged, this, &AudioPlot::refreshPlot);
        connect(model_, &AudioAnalyzerModel::stateChanged, this, &AudioPlot::refreshSurface);
    }
    raster_ = {};
    emit analyzerChanged();
    refreshSurface();
    refreshPlot();
}

void AudioPlot::setTheme(QObject* value) {
    if (theme_ == value) return;
    if (theme_) disconnect(theme_, nullptr, this, nullptr);
    theme_ = qobject_cast<Theme*>(value);
    if (theme_) {
        connect(theme_, &Theme::colorsChanged, this, [this] { raster_ = {}; refreshPlot(); });
        connect(theme_, &Theme::scaleChanged, this, [this] { refreshSurface(); update(); });
        connect(theme_, &Theme::fontChanged, this, [this] { update(); });
    }
    emit themeChanged();
    refreshSurface();
    refreshPlot();
}

void AudioPlot::setMode(Mode mode) {
    if (mode_ == mode) return;
    mode_ = mode;
    emit modeChanged();
    refreshSurface();
    refreshPlot();
}

void AudioPlot::setOptions(const QVariantMap& options) {
    if (options == options_) return;
    if (options.value("top") != options_.value("top") || options.value("range") != options_.value("range")
        || options.value("palette") != options_.value("palette")
        || options.value("paletteLow") != options_.value("paletteLow")
        || options.value("paletteHigh") != options_.value("paletteHigh")) raster_ = {};
    options_ = options;
    emit optionsChanged();
    refreshPlot();
}

QRectF AudioPlot::area() const {
    const double scale = theme_ ? theme_->uiScale() : 1.;
    return boundingRect().adjusted(44*scale, 11*scale, -14*scale, -23*scale);
}

int AudioPlot::rows() const {
    return std::max(2, int(std::round(options_.value("seconds", 8).toDouble()/model_->rowSeconds())));
}

int AudioPlot::firstRow() const {
    // Keep the selected row in context, including at the oldest edge.
    return std::clamp(model_->historyIndex()-rows()/2, 0, std::max(0,model_->historyCount()-rows()));
}

double AudioPlot::frequency(double x) const {
    const auto rect = area();
    return model_->lowHz() + std::clamp((x-rect.left())/std::max(1.,rect.width()),0.,1.)*(model_->highHz()-model_->lowHz());
}

void AudioPlot::track(double x, double y) {
    cursor_ = QPointF(x,y);
    update();
}

void AudioPlot::select(double x, double y) {
    if (!model_ || !area().contains(x,y)) return;
    if (mode_ == Waterfall) {
        const auto row = int((y-area().top())*rows()/area().height()) + firstRow();
        if (row >= model_->historyCount()) return;
        model_->setHistoryIndex(row);
    }
    if (mode_ == Spectrum || mode_ == Waterfall || (mode_ == Auxiliary && model_->settings().trace == Trace::Transfer && options_.value("response").toInt() != 4))
        model_->pin(frequency(x));
}

void AudioPlot::zoomAt(double x, double factor) {
    if (!model_ || mode_ == Scope || mode_ == Vector ||
        (mode_ == Auxiliary && (model_->settings().trace != Trace::Transfer || options_.value("response").toInt() == 4))) return;
    model_->zoom((x-area().left())/std::max(1.,area().width()),factor);
}

void AudioPlot::paint(QPainter* painter) {
    if (!accelerated()) painter->fillRect(boundingRect(), theme_ ? theme_->bg() : QColor(Qt::black));
    if (!theme_ || !model_) return;
    const auto rect = area();
    if (rect.width() < 32 || rect.height() < 16) return;
    QFont font(theme_->fontMono());
    font.setPixelSize(std::max(10,theme_->smallSize()-1));
    painter->setFont(font);
    if (mode_ == Scope) drawScope(*painter,rect);
    else if (mode_ == Vector) drawVector(*painter,rect);
    else if (mode_ == Auxiliary && model_->settings().trace != Trace::Transfer) drawLag(*painter,rect);
    else if (mode_ == Auxiliary && options_.value("response").toInt() == 4) drawImpulse(*painter,rect);
    else drawFrequency(*painter,rect);
}

void AudioPlot::label(QPainter& p, const QRectF& rect, const QString& text) const {
    if (text.isEmpty()) return;
    const auto width = std::min(rect.width(),14.+p.fontMetrics().horizontalAdvance(text));
    const auto height = p.fontMetrics().height()+8.;
    const double left = cursor_.x()+width+12 < rect.right() ? cursor_.x()+10 :
        std::max(rect.left(),cursor_.x()-width-10);
    const double top = std::max(rect.top(),std::min(cursor_.y()-height-8,rect.bottom()-height));
    const QRectF box(left,top,width,height);
    p.setPen(alpha(theme_->accent(),.7));
    p.setBrush(alpha(theme_->surface(),.97));
    p.drawRoundedRect(box,4,4);
    p.setBrush(Qt::NoBrush);
    p.setPen(theme_->text());
    p.drawText(box, Qt::AlignCenter, p.fontMetrics().elidedText(text,Qt::ElideRight,int(width-8)));
}

void AudioPlot::drawFrequency(QPainter& p, const QRectF& rect) {
    const bool transfer = mode_ == Auxiliary;
    const bool water = mode_ == Waterfall;
    const auto response = options_.value("response").toInt();
    const bool phase = transfer && response == 1, coherence = transfer && response == 2;
    const auto low = model_->lowHz(), high = model_->highHz();
    const bool delay = transfer && response == 3;
    double top = transfer ? (phase ? 180. : coherence ? 1. : 24.) : options_.value("top",0).toDouble();
    double bottom = transfer ? (phase ? -180. : coherence ? 0. : -72.) : top-options_.value("range",100).toDouble();
    const auto f = model_->frame();
    const double binHz = model_->sampleRate()/model_->settings().fftSize;
    if (delay) {
        top = .01;
        bottom = -.01;
        if (f) {
            for (std::size_t i = std::size_t(low/binHz); i < f->groupDelayMs.size() && i*binHz <= high; ++i) {
                const double value = f->groupDelayMs[i];
                if (!std::isfinite(value)) continue;
                top = std::max(top,value*1.1);
                bottom = std::min(bottom,value*1.1);
            }
        }
    }
    if (water && !accelerated()) drawHistory(p,rect);
    const double age = water && firstRow() ? double(model_->history().front()->end-
        model_->history()[firstRow()]->end)/model_->sampleRate() : 0.;
    axes(p, *theme_, rect, low, high, water ? -age : top,
         water ? -age-model_->rowSeconds()*rows() : bottom, true, water);
    if (!f && !water) return;
    const bool review = model_->reviewing();
    if (water && review) {
        const auto y = rect.top() + rect.height()*(model_->historyIndex()-firstRow()+.5)/rows();
        p.setPen(QPen(theme_->warning(),1.4));
        p.drawLine(QPointF(rect.left(),y), QPointF(rect.right(),y));
    }
    if (!water && f) {
        const auto trace = [&](const std::vector<float>& values, QColor color, bool fill, double width) {
            if (values.empty()) return;
            curve(p, rect, low/binHz, std::min(double(values.size()-1), high/binHz), top, bottom, color,
                  [&](int i){ return values[i]; }, fill, width, phase);
        };
        if (transfer) {
            if (coherence) {
                const double y=rect.top()+.4*rect.height();
                p.setPen(QPen(theme_->warning(),1,Qt::DashLine));
                p.drawLine(QPointF(rect.left(),y),QPointF(rect.right(),y));
            }
            trace(phase ? f->phaseDeg : coherence ? f->coherence : delay ? f->groupDelayMs : f->auxiliary,theme_->accent(),false,1.8);
        } else {
            if (!review && options_.value("hold").toBool()) trace(f->hold,theme_->warning(),false,1.);
            trace(model_->referenceSpectrum(),theme_->blue(),false,1.3);
            trace(model_->spectrum(),theme_->accent(),true,1.6);
        }
    }
    int index = 0;
    for (const auto& entry : model_->markers()) {
        const double hz = entry.toMap().value("hz").toDouble();
        const auto color = index++ == 0 ? theme_->warning() : theme_->blue();
        if (hz < low || hz > high) continue;
        const auto x = rect.left()+rect.width()*(hz-low)/(high-low);
        p.setPen(QPen(color,1,Qt::DashLine));
        p.drawLine(QPointF(x,rect.top()), QPointF(x,rect.bottom()));
        const auto tagWidth = std::min(rect.width(),26*theme_->uiScale());
        const QRectF tag(std::clamp(x-tagWidth/2,rect.left(),std::max(rect.left(),rect.right()-tagWidth)),
                         rect.top(),tagWidth,17*theme_->uiScale());
        p.fillRect(tag,color);
        p.setPen(theme_->textOn(color));
        p.drawText(tag,Qt::AlignCenter,QString("M%1").arg(index));
    }
    if (!rect.contains(cursor_)) return;
    p.setPen(alpha(water ? QColor(Qt::white) : theme_->text(),.65));
    p.drawLine(QPointF(cursor_.x(),rect.top()), QPointF(cursor_.x(),rect.bottom()));
    p.drawLine(QPointF(rect.left(),cursor_.y()), QPointF(rect.right(),cursor_.y()));
    const auto k = std::size_t(std::lround(frequency(cursor_.x())/binHz));
    QString info = number(k*binHz,2)+" Hz";
    const std::vector<float>* bins = &model_->spectrum();
    if (water) {
        const auto row = int((cursor_.y()-rect.top())*rows()/rect.height()) + firstRow();
        if (row >= model_->historyCount()) return;
        const auto& line = *model_->history()[row];
        bins = &line.bins;
        const double seconds = double(model_->history().front()->end-line.end)/model_->sampleRate();
        info = "−"+number(seconds,3)+" s  ·  "+info;
    } else if (transfer) bins = &f->auxiliary;
    if (k < bins->size()) info += "  ·  "+number((*bins)[k])+(transfer ? " dB" :
        (model_->settings().density ? " dBFS/Hz" : " dBFS"));
    if (transfer && k < f->coherence.size())
        info += "  ·  "+number(f->phaseDeg[k],1)+"°  ·  γ² "+number(f->coherence[k],2);
    if (delay && k < f->groupDelayMs.size())
        info += "  ·  "+number(f->groupDelayMs[k],4)+" ms";
    label(p,rect,info);
}

void AudioPlot::drawImpulse(QPainter& p, const QRectF& rect) {
    const auto f = model_->frame();
    const auto n = model_->settings().fftSize;
    const auto step = 1000./model_->sampleRate();
    double extent = .001;
    if (f) for (float value : f->impulse) extent = std::max(extent,1.1*std::abs(value));
    axes(p,*theme_,rect,-double(n/2)*step,(n/2-1)*step,extent,-extent,false);
    if (!f || f->impulse.size() != n) return;
    p.save();
    p.setClipRect(rect);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(theme_->accent(),1.4));
    p.drawPath(envelope(rect,n,n-1,extent,[&](std::size_t k) { return f->impulse[k]; }));
    p.restore();
    if (!rect.contains(cursor_)) return;
    const auto k = std::size_t(std::lround((cursor_.x()-rect.left())*(n-1)/rect.width()));
    if (k >= n) return;
    p.setPen(alpha(theme_->text(),.7));
    p.drawLine(QPointF(cursor_.x(),rect.top()),QPointF(cursor_.x(),rect.bottom()));
    label(p,rect,number((double(k)-n/2)*step,4)+" ms  ·  h "+number(f->impulse[k],6));
}

void AudioPlot::drawHistory(QPainter& p, const QRectF& rect) {
    const auto& history = model_->history();
    if (history.empty()) return;
    const auto w = std::clamp(int(rect.width()), 1, 3072);
    const auto h = rows();
    const int first = firstRow();
    const double low = model_->lowHz(), high = model_->highHz();
    const auto palette = paletteBytes(options_.value("palette").toInt(), options_.value("paletteLow").value<QColor>(),
                                      options_.value("paletteHigh").value<QColor>());
    std::array<QRgb, 256> colors;
    for (unsigned i = 0; i < colors.size(); ++i)
        colors[i] = qRgb(uchar(palette[4*i]),uchar(palette[4*i+1]),uchar(palette[4*i+2]));
    int fresh = h;
    if (raster_.size() == QSize(w,h) && rasterLow_ == low && rasterHigh_ == high && first == rasterIndex_) {
        if (const auto previous = newest_.lock()) {
            for (int i = first; i < std::min(int(history.size()),first+h); ++i)
                if (history[i] == previous) { fresh = i-first; break; }
        }
        // Rotate the write head. Even at 45 s / 3072 pixels a new row never
        // requires a full-image memory move.
        rasterHead_ = (rasterHead_ + h - fresh) % h;
    } else {
        raster_ = QImage(w,h,QImage::Format_RGB32);
        rasterHead_ = 0;
        rasterLow_ = low;
        rasterHigh_ = high;
        rasterIndex_ = first;
    }
    newest_ = history[first];
    const auto top = options_.value("top", 0).toDouble();
    const auto range = std::max(1.,options_.value("range",100).toDouble());
    const auto binHz = model_->sampleRate()/model_->settings().fftSize;
    for (int y = 0; y < fresh; ++y) {
        auto* line = reinterpret_cast<QRgb*>(raster_.scanLine((rasterHead_+y)%h));
        if (first+y >= int(history.size())) {
            std::fill_n(line,w,colors[0]);
            continue;
        }
        const auto& row = *history[first+y];
        if (row.bins.empty()) {
            std::fill_n(line,w,theme_->danger().rgb());
            continue;
        }
        for (int x = 0; x < w; ++x) {
            const auto begin = int(std::lround((low+(high-low)*x/w)/binHz));
            const auto end = int(std::lround((low+(high-low)*(x+1)/w)/binHz));
            float peak = row.bins[begin];
            for (int k = begin+1; k < end; ++k) peak = std::max(peak,row.bins[k]);
            line[x] = colors[std::clamp(int((peak-top+range)*255/range),0,255)];
        }
    }
    const auto split = rect.height()*(h-rasterHead_)/h;
    p.drawImage(QRectF(rect.left(),rect.top(),rect.width(),split),raster_,QRectF(0,rasterHead_,w,h-rasterHead_));
    if (rasterHead_)
        p.drawImage(QRectF(rect.left(),rect.top()+split,rect.width(),rect.height()-split),raster_,QRectF(0,0,w,rasterHead_));
}

void AudioPlot::drawScope(QPainter& p, const QRectF& rect) {
    const auto f = model_->frame();
    const auto ms = std::clamp(options_.value("scopeMs",10).toDouble(), .5, 100.);
    const auto scale = std::clamp(options_.value("fullScale",1.).toDouble(), .01, 4.);
    const auto threshold = options_.value("level",0).toFloat();
    const auto edge = audio::Edge(options_.value("edge").toInt());
    const auto source = audio::Component(options_.value("trigger").toInt());
    const auto frames = std::size_t(std::lround(model_->sampleRate()*ms/1000.));
    const auto view = f ? audio::scopeWindow(f->waveform,frames,edge,source,threshold) : audio::Scope{};
    const double startMs = -double(view.preTrigger)*1000./model_->sampleRate();
    axes(p,*theme_,rect,startMs,startMs+ms,scale,-scale,false);
    if (!f || view.count < 2) return;
    const auto color = theme_->warning();
    if (edge != audio::Edge::Free) {
        const auto y = rect.center().y() - rect.height()*.5*threshold/scale;
        p.setPen(QPen(alpha(color,.85),1,Qt::DashLine));
        if (y >= rect.top() && y <= rect.bottom()) p.drawLine(QPointF(rect.left(),y),QPointF(rect.right(),y));
        if (view.triggered) {
            const auto x = rect.left()+rect.width()*view.preTrigger/frames;
            p.drawLine(QPointF(x,rect.top()),QPointF(x,rect.bottom()));
        }
        p.setPen(view.triggered ? theme_->accent() : color);
        p.drawText(rect.adjusted(0,3,-6,0),Qt::AlignRight|Qt::AlignTop,
                   view.triggered ? uiText("已触发") : uiText("等待触发"));
    }
    const auto samples = std::span(f->waveform).subspan(view.first,view.count);
    p.save();
    p.setClipRect(rect);
    // Keep both extrema per column. A brief negative excursion must not
    // disappear when a long timebase is displayed on a narrow panel.
    for (int ch = 1; ch >= 0; --ch) {
        const auto read = [&](std::size_t i) { return ch ? samples[i].right : samples[i].left; };
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(ch ? theme_->blue() : theme_->accent(),1.4));
        p.drawPath(envelope(rect, samples.size(), frames, scale, read));
    }
    p.restore();
    if (!rect.contains(cursor_)) return;
    const auto k = std::size_t(std::lround((cursor_.x()-rect.left())*frames/rect.width()));
    if (k >= samples.size()) return;
    p.setPen(alpha(theme_->text(),.7));
    p.drawLine(QPointF(cursor_.x(),rect.top()),QPointF(cursor_.x(),rect.bottom()));
    label(p,rect, number(startMs+1000.*k/model_->sampleRate(),3)+" ms   L "+number(samples[k].left,4)
        +"   R "+number(samples[k].right,4));
}

void AudioPlot::drawVector(QPainter& p, const QRectF&) {
    p.setRenderHint(QPainter::Antialiasing);
    const auto center = boundingRect().center();
    const auto r = std::max(1.,std::min(width(),height())*.5-17.);
    p.setPen(theme_->border());
    for (double fraction : {.25, .5, .75, 1.}) p.drawEllipse(center, r*fraction, r*fraction);
    for (int i = 0; i < 4; ++i) {
        const QPointF axis(r*std::cos(i*kPi/4),r*std::sin(i*kPi/4));
        p.drawLine(center-axis, center+axis);
    }
    p.setPen(theme_->textMuted());
    for (const auto& [text, x, y] : std::array<std::tuple<QString,double,double>,4>{{
        {"M",0,-1.}, {"S",1.,0.}, {"L",-.707,-.707}, {"R",.707,-.707}}}) {
        p.drawText(QRectF(center.x()+x*(r+9)-8,center.y()+y*(r+9)-8,16,16),Qt::AlignCenter,text);
    }
    const auto f = model_->frame();
    if (!f || f->waveform.empty()) return;
    const auto samples = std::span(f->waveform).last(std::min(std::size_t(model_->sampleRate()*.05),f->waveform.size()));
    const auto gain = r*.5 / std::max(.01, options_.value("fullScale",1.).toDouble());
    p.setClipRect(boundingRect().adjusted(3,3,-3,-3));
    QPainterPath trace;
    for (const auto& v : samples) {
        const auto point = center + QPointF((v.right-v.left)*gain,-(v.left+v.right)*gain);
        if (&v == samples.data()) trace.moveTo(point);
        else trace.lineTo(point);
    }
    p.setPen(QPen(alpha(theme_->accent(),.75),1.15));
    p.drawPath(trace);
}

void AudioPlot::drawLag(QPainter& p, const QRectF& rect) {
    const auto f = model_->frame();
    const bool acf = model_->settings().trace == Trace::Autocorrelation;
    const auto length = acf ? model_->settings().fftSize : model_->settings().fftSize/2;
    const auto last = std::min(length-1, std::size_t(model_->sampleRate()*.05));
    const double ms = last*1000./model_->sampleRate();
    double span = acf ? 1. : .02;
    if (f && !acf && !f->auxiliary.empty()) {
        for (std::size_t k=1; k<=last; ++k)
            span = std::max(span, std::abs(double(f->auxiliary[k]))*1.1);
    }
    axes(p,*theme_,rect,0,ms,span,-span,false);
    if (!f || f->auxiliary.empty()) return;
    curve(p,rect,0,double(last),span,-span,theme_->accent(),[&](int i) {
        return !acf && i == 0 ? 0.f : f->auxiliary[i];
    });
    if (!rect.contains(cursor_)) return;
    const auto k = std::size_t(std::lround((cursor_.x()-rect.left())*last/rect.width()));
    p.setPen(alpha(theme_->text(),.7));
    p.drawLine(QPointF(cursor_.x(),rect.top()),QPointF(cursor_.x(),rect.bottom()));
    label(p,rect,number(1000.*k/model_->sampleRate(),3)+" ms  ·  "+number(f->auxiliary[k],4)+
        (k ? "  ·  "+number(model_->sampleRate()/k,2)+" Hz" : ""));
}

} // namespace sdrx
