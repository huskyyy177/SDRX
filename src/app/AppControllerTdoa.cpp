#include "app/AppController.h"
#include "app/SigMfImport.h"
#include "dsp/TimeLag.h"
#include <array>
#include <cmath>
#include <limits>

namespace sdrx {
namespace {
constexpr double light=299792458., earth=6371000., radians=kPi/180.;
constexpr int window=16384;
struct Station {
    SigMfMetadata meta;
    qint64 startNs=0, offset=0;
    double rate=0,lat=0,lon=0,x=0,y=0,difference=0;
    std::vector<cf32> samples;
};
QVariantMap failure(const char* error) { return {{"error",uiText(error)}}; }
QVariantMap geographicPoint(double x,double y,double lat,double lon) {
    return {{"lat",lat+y/(earth*radians)}, {"lon",std::remainder(lon+x/(earth*radians*std::cos(lat*radians)),360.)}};
}
}
QVariantMap AppController::analyzeTdoa(const QVariantList& inputs,bool commonClock) const {
    if (!commonClock || inputs.size()!=3) return failure("需要三个共用时间基准的站点");
    std::array<Station,3> sites;
    qint64 latest=std::numeric_limits<qint64>::min();
    for (int i=0;i<3;++i) {
        auto& s=sites[i]; const auto input=inputs[i].toMap();
        bool latOk=false,lonOk=false;
        s.lat=input["lat"].toString().toDouble(&latOk); s.lon=input["lon"].toString().toDouble(&lonOk);
        if (!latOk || !lonOk || !(std::abs(s.lat)<80 && std::abs(s.lon)<=180)) return failure("请输入有效站点坐标（纬度在南北纬 80 度之间）");
        const auto path=input["file"].toUrl().toLocalFile(); QString error;
        if (!loadSigMfMetadata(path,s.meta,&error)) return {{"error",error}};
        if (!s.meta.hasCenterFrequency || s.meta.captures.size()!=1 || s.meta.settings.channels!=1) return failure("需要单通道、单段且记录射频中心的 SigMF");
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return failure("无法读取时间戳");
        const auto captures=QJsonDocument::fromJson(file.read(4*1024*1024)).object()["captures"].toArray();
        if (captures.size()!=1) return failure("录制缺少硬件时间戳");
        const auto c=captures.first().toObject();
        bool ok=false; const auto stamp=c["sdrx:device_time_ns"]; const auto text=stamp.toString();
        const qint64 block=text.toLongLong(&ok);
        if (!ok) return failure("录制缺少精确的设备纳秒时间戳");
        const qint64 offset=c.value("sdrx:block_sample_offset").toInteger(0);
        if (offset<0 || offset>std::numeric_limits<int>::max() || (c.contains("sdrx:block_sample_offset") && c["sdrx:block_sample_offset"].toDouble(-1)!=offset)) return failure("采样块偏移无效");
        s.rate=s.meta.settings.sampleRate;
        const qint64 ns=std::llround(offset*(1e9/s.rate));
        if (block>std::numeric_limits<qint64>::max()-ns) return failure("设备时间戳溢出");
        s.startNs=block+ns; latest=std::max(latest,s.startNs);
        if (i && (s.rate!=sites[0].rate || std::abs(s.meta.settings.centerFrequency-sites[0].meta.settings.centerFrequency)>.5)) return failure("各站采样率和射频中心必须相同");
    }
    const auto& origin=sites[0];
    QVariantList lines,delays;
    auto coordinates=[&](double x,double y){return geographicPoint(x,y,origin.lat,origin.lon);};
    for (auto& s:sites) {
        const auto codec=iqFormat(s.meta.settings.format);
        const auto& capture=s.meta.captures[0]; const int stride=2*codec->bytes;
        const quint64 ns=quint64(latest)-quint64(s.startNs);
        const double frames=double(ns)*(s.rate/1e9);
        if (frames+window>double((capture.end-capture.begin)/stride)) return failure("三个录制没有足够长的共同采样窗口");
        s.offset=std::llround(frames);
        QFile file(QString::fromStdU16String(s.meta.dataPath.u16string()));
        if (!file.open(QIODevice::ReadOnly) || !file.seek(qint64(capture.begin)+s.offset*stride)) return failure("无法打开重叠的 I/Q 数据");
        auto bytes=file.read(window*stride); s.samples.resize(window);
        if (bytes.size()!=window*stride || !codec->decode(reinterpret_cast<const std::uint8_t*>(bytes.constData()),stride,window,s.samples.data())) return failure("I/Q 窗口无效或不完整");
        s.x=std::remainder(s.lon-origin.lon,360.)*radians*earth*std::cos(origin.lat*radians);
        s.y=(s.lat-origin.lat)*radians*earth;
    }
    double scale=0;
    for (int i=1;i<3;++i) {
        auto& s=sites[i]; const double baseline=std::hypot(s.x,s.y);
        if (!(baseline>=1 && baseline<=50000)) return failure("局部平面求解需要 1 米至 50 公里的站间基线");
        const int limit=int(std::ceil(baseline/light*s.rate))+3;
        if (limit>window/4) return failure("基线时差超出当前分析窗口");
        const auto lag=correlateIq(origin.samples,s.samples,limit);
        if (!lag) return failure("未找到唯一且显著的相关峰");
        const double epochCorrection=(double(quint64(latest)-quint64(origin.startNs))-double(quint64(latest)-quint64(s.startNs)))*1e-9;
        s.difference=(lag->samples/s.rate+double(s.offset-origin.offset)/s.rate+epochCorrection)*light;
        if (std::abs(s.difference)>=baseline) return failure("测得时差超出了站间传播上限");
        scale=std::max(scale,baseline);
        delays.append(QVariantMap{{"us",s.difference/light*1e6},{"correlation",lag->coherence}});
        const double a=-s.difference/2, b=.5*std::sqrt(baseline*baseline-s.difference*s.difference);
        QVariantList line;
        for (int j=-70;j<=70;++j) {
            const double t=j*.035,along=a*std::cosh(t),cross=b*std::sinh(t);
            line.append(coordinates(s.x*.5+(along*s.x-cross*s.y)/baseline,s.y*.5+(along*s.y+cross*s.x)/baseline));
        }
        lines.append(QVariant(line));
    }
    QVariantList fixes;
    if (std::abs(sites[1].x*sites[2].y-sites[2].x*sites[1].y)<.001*scale*scale) return failure("三个站点近乎共线，无法约束二维位置");
    std::vector<QPointF> solutions;
    // Multiple starting points retain both valid intersections when the geometry is ambiguous.
    for (int ix=-2;ix<=2;++ix) for (int iy=-2;iy<=2;++iy) {
        double x=(ix+.23)*scale, y=(iy+.31)*scale;
        for (int k=0;k<50;++k) {
            double dx[2],dy[2],e[2]; const double base=std::max(.001,std::hypot(x,y));
            for (int i=0;i<2;++i) {
                const auto& s=sites[i+1]; const double d=std::max(.001,std::hypot(x-s.x,y-s.y));
                dx[i]=(x-s.x)/d-x/base; dy[i]=(y-s.y)/d-y/base; e[i]=d-base-s.difference;
            }
            const double det=dx[0]*dy[1]-dy[0]*dx[1];
            if (std::abs(det)<1e-5 || std::hypot(x,y)>std::min(100000.,10*scale)) break;
            if (std::hypot(e[0],e[1])<.05) {
                const QPointF p(x,y);
                if (std::none_of(solutions.begin(),solutions.end(),[&](QPointF q){return std::hypot(q.x()-x,q.y()-y)<2;})) {
                    solutions.push_back(p); fixes.append(coordinates(x,y));
                }
                break;
            }
            x-=(e[0]*dy[1]-dy[0]*e[1])/det; y-=(dx[0]*e[1]-e[0]*dx[1])/det;
        }
    }
    return {{"curves",lines},{"fixes",fixes},{"delays",delays},{"center",coordinates(0,0)},
            {"hz",origin.meta.settings.centerFrequency},{"rate",origin.rate}};
}
}
