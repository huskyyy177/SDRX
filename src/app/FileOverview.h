#pragma once
#include "core/SampleSource.h"
#include "dsp/Fft.h"
#include <QBuffer>
#include <QImage>
#include <memory>
#include <array>
namespace sdrx {
inline QString fileOverview(ISampleSource& source,const std::atomic_bool& cancelled) {
    constexpr int n=256,w=512,h=80,probes=4;
    const double r=source.info().sampleRate,duration=source.durationSeconds();
    if (!(r>0 && duration>0)) return {};
    QImage image(w,h,QImage::Format_RGB32); Fft fft(n); std::array<cf32,n> data; std::array<float,n> win;
    for (int i=0;i<n;++i) win[i]=float(.5-.5*std::cos(kTwoPi*i/n));
    for (int x=0;x<w && !cancelled;++x) {
        std::array<float,h> peak{};
        for (int p=0;p<probes;++p) {
            const auto pos=std::max(0.,(x+(p+.5)/probes)*duration/w-n/(2*r));
            if (!source.seek(pos)) return {};
            data.fill({}); const auto count=source.read(data.data(),n); if (count<=0) continue;
            for (int i=0;i<n;++i) data[i]*=win[i]; fft.forward(data.data());
            for (int i=0;i<n;++i) { auto& power=peak[(n-1-i)*h/n]; power=std::max(power,std::norm(data[(i+n/2)%n])/(n*n*.25f)); }
        }
        for (int y=0;y<h;++y) { float v=std::clamp((10*std::log10(peak[y]+1e-14f)+98)/88.f,0.f,1.f);
            image.setPixel(x,y,qRgb(int(245*v*v),int(215*v),int(32+125*v*(2-v)))); }
    }
    if (cancelled) return {};
    QByteArray bytes; QBuffer buffer(&bytes); buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer,"PNG")) return {};
    return "data:image/png;base64,"+QString::fromLatin1(bytes.toBase64());
}
}
