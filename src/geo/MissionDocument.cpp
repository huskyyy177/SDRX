// SPDX-License-Identifier: GPL-3.0-or-later
#include "geo/MissionDocument.h"
#include <QDateTime>
#include <QFileInfo>
#include <QUrl>
#include <cmath>

namespace sdrx::geo {
QByteArray missionDocument(const QVariantMap& job,bool english) {
    const auto tr=[english](const char* zh,const char* en){return QString::fromUtf8(english ? en : zh);};
    const auto escape=[](const QVariant& v){return v.toString().toHtmlEscaped();};
    const auto number=[](const QVariant& v,int precision,const QString& suffix,double scale=1.) {
        bool ok=false;
        const double n=v.toDouble(&ok)*scale;
        return ok && std::isfinite(n) ? QString::number(n,'f',precision)+suffix : QString("—");
    };
    const auto percent=[&](const QVariant& v){return number(v,1,"%",100);};
    const auto analysis=job["analysis"].toMap(),decode=job["decode"].toMap();
    QString doc="<!doctype html><html lang=\""+tr("zh-CN","en")+"\">"
        "<meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; img-src 'self'; style-src 'unsafe-inline'\">"
        "<title>SDRX · "+escape(job["name"])+"</title>";
    doc+=R"(<style>
*{box-sizing:border-box}body{margin:3rem auto;padding:0 5%;max-width:1000px;color:#142535;background:#fff;
font:15px/1.65 "Segoe UI","Microsoft YaHei",sans-serif;overflow-wrap:anywhere}
header{padding-bottom:1rem;border-bottom:3px solid #047767}strong,a{color:#026b63}
header strong{letter-spacing:.14em;font-size:.8rem}h1{line-height:1.3;margin:.45rem 0;font-size:2rem}
h2{margin:1.6rem 0 .5rem;font-size:1.15rem;break-after:avoid}
dl{margin:0;display:grid;grid-template-columns:repeat(auto-fit,minmax(195px,1fr));gap:.55rem}
dl div{background:#eef5f6;padding:.7rem .9rem}dt,footer,p{color:#4e6272;font-size:.9rem}dd{margin:0;font-weight:600}
dl div,tr,pre{break-inside:avoid}table{width:100%;border-collapse:collapse}th,td{border-bottom:1px solid #d4e2e4;
padding:.4rem .65rem;text-align:left}pre{padding:1rem;background:#f3f6f9;white-space:pre-wrap}img{width:100%;max-height:64vh;object-fit:contain}
footer{margin-top:2rem;border-top:1px solid #d4e2e4;padding-top:.8rem}ul{padding-left:1.2rem}li{margin:.15rem 0}
@media print{body{font-size:10pt;margin:0;padding:0}a{color:inherit;text-decoration:none}dl div{border:1px solid #c3d5d9}}
</style><body><header><strong>SDRX &nbsp; / &nbsp; RADIO MISSION CENTER</strong>)";
    doc+="<h1>"+escape(job["name"])+"</h1>"+escape(job["windowStartUtc"])+" &nbsp; → &nbsp; "+escape(job["windowEndUtc"])+"</header>";
    auto title=[&](const QString& t){doc+="<h2>"+t+"</h2>";};
    auto field=[&](const QString& name,const QString& value) {
        if (value.isEmpty()) return;
        doc+="<div><dt>"+name+"</dt><dd>"+value.toHtmlEscaped()+"</dd></div>";
    };
    title(tr("接收窗口","Reception window"));
    doc+="<dl>";
    field(tr("任务状态","Status"),job["state"].toString());
    field(tr("目标频率","Frequency"),number(job["hz"],6," MHz",.000001));
    field(tr("信号源","Source"),job["source"].toString());
    if (job["vfo"].toInt()>=0 && job.contains("started")) field("VFO",QString(QChar('A'+job["vfo"].toInt())));
    field(tr("接收模式","Mode"),job.value("actualMode",job["mode"]).toString());
    if (job.contains("iq")) {
        field(tr("采样率","Sample rate"),number(job["sampleRate"],0," Sa/s"));
        field(tr("实际录制","Captured duration"),number(job["recordedSeconds"],3," s"));
        field(tr("窗口开始至录制","Start delay"),number(job["startDelayMs"],0," ms"));
        field(tr("原始 IQ","Raw IQ"),number(job["iqBytes"],2," MiB",1./1048576));
        field(tr("已知丢样","Known sample loss"),number(job["droppedSamples"],0,{}));
        field(tr("写入丢帧","Writer drops"),number(job["writerDrops"],0,{}));
        field(tr("信号源溢出","Input overflows"),number(job["sourceOverflows"],0,{}));
        if (job.contains("unknownGaps"))
            field(tr("长度未知的 IQ 中断","IQ gaps of unknown length"),number(job["unknownGaps"],0,{}));
        if (job.contains("lastIqAgeMs"))
            field(tr("结束时距最后一块 IQ","Time since last IQ at close"),number(job["lastIqAgeMs"],1," ms"));
    }
    if (job.contains("lat")) field(tr("观测站","Observer"),number(job["lat"],5,"° / ")+number(job["lon"],5,"°"));
    if (job.contains("targetLat")) field(tr("目标坐标","Target"),number(job["targetLat"],5,"° / ")+number(job["targetLon"],5,"°"));
    if (job.contains("targetId")) field(tr("目标标识","Target ID"),job["targetId"].toString());
    if (job.contains("spectrumEvent")) {
        const auto event=job["spectrumEvent"].toMap();
        field(tr("CFAR 首次发现","CFAR first seen"),event["utc"].toString()+" UTC");
        field(tr("事件峰值频率","Original peak"),number(event["frequency"],1," Hz"));
        field(tr("事件信噪比","Original SNR"),number(event["snr"],1," dB"));
        field(tr("命中窗口","Detection windows"),number(event["hits"],0,{}));
    }
    const auto look=job["look"].toMap();
    if (look.contains("az")) field(tr("目标方位角 / 仰角","Target azimuth / elevation"),
                                number(look["az"],1,"° / ")+number(look["el"],1,"°"));
    if (job.contains("minDopplerHz")) field(tr("多普勒范围","Doppler range"),number(job["minDopplerHz"],1," … ")+number(job["maxDopplerHz"],1," Hz"));
    doc+="</dl><p>"+escape(job["result"])+" &nbsp; "+escape(job["band"])+"</p>";
    for (auto it=job.begin();it!=job.end();++it)
        if (it.key().endsWith("Error")) doc+="<p><b>"+it.key().toHtmlEscaped()+"</b> &nbsp; "+escape(it.value())+"</p>";
    if (!analysis.isEmpty()) {
        title(tr("信号识别与同步","Identification and synchronization"));
        if (analysis.contains("error")) doc+="<p>"+escape(analysis["error"])+"</p>";
        else {
            doc+="<dl>";
            field(tr("调制","Modulation"),analysis["modulation"].toString());
            field(tr("特征评分","Feature score"),percent(analysis["classificationScore"]));
            field(tr("同步方法","Synchronization"),analysis["synchronization"].toString());
            field(tr("符号率","Symbol rate"),number(analysis["symbolRate"],2," Bd"));
            field(tr("载波偏移","Carrier offset"),number(analysis["offsetHz"],2," Hz"));
            field(tr("99% 占用带宽","99% occupied bandwidth"),number(analysis["occupiedHz"],1," Hz"));
            field(tr("采样时间","Sample time"),analysis["utcEstimated"].toBool() ? tr("估算 UTC","Estimated UTC") :
                  analysis.contains("windowUtcMs") ? tr("输入时间戳","Input timestamp") : tr("无 UTC","No UTC"));
            if (analysis.contains("windowUtcMs"))
                field(tr("样本窗口起点","First sample in window"),
                      QDateTime::fromMSecsSinceEpoch(analysis["windowUtcMs"].toLongLong()).toUTC().toString(Qt::ISODateWithMs));
            if (analysis.contains("evmPercent")) field("EVM",number(analysis["evmPercent"],2,"%"));
            if (analysis.contains("frequencyErrorHz")) field(tr("鉴频误差","Discriminator error"),number(analysis["frequencyErrorHz"],2," Hz"));
            if (analysis.contains("subcarrierHz")) field(tr("子载波间距","Subcarrier spacing"),number(analysis["subcarrierHz"],2," Hz"));
            doc+="</dl>";
        }
        const auto rows=analysis["candidates"].toList();
        const auto observations=job["observationsLog"].toList();
        if (observations.size()>1) {
            title(tr("识别过程","Identification history"));
            doc+="<table><tr><th>"+tr("分析时间 UTC","Analysis UTC")+"</th><th>"+tr("本轮新样本","New samples")+
                 "</th><th>"+tr("调制","Modulation")+"</th><th>"+tr("判断","Decision")+"</th><th>"+
                 tr("解码器","Decoder")+"</th></tr>";
            for (const auto& item:observations) {
                const auto obs=item.toMap();
                const auto at=QDateTime::fromMSecsSinceEpoch(obs["time"].toLongLong()).toUTC().toString(Qt::ISODateWithMs);
                const auto fresh=obs.contains("inputSamples") ?
                    QString::number(obs["inputSamples"].toLongLong()-obs["overlapSamples"].toLongLong()) : QString("—");
                doc+="<tr><td>"+at+"</td><td>"+fresh+"</td><td>"+escape(obs.value("modulation","—"))+"</td><td>"+
                    escape(obs.value("decision",obs["error"]))+"</td><td>"+escape(obs.value("decoder","—"))+"</td></tr>";
            }
            doc+="</table>";
        }
        if (!rows.isEmpty()) {
            title(tr("协议候选","Candidate protocols"));
            doc+="<table><tr><th>"+tr("模块","Decoder")+"</th><th>"+tr("评分","Score")+"</th><th>"+
                 tr("依据","Features")+"</th><th>"+tr("试解","Trial")+"</th></tr>";
            for (const auto& item:rows) {
                const auto row=item.toMap();
                const auto trial=row["trial"].toMap();
                doc+="<tr><td>"+escape(row["label"])+"</td><td>"+percent(row["score"])+"</td><td>"+
                    row["reasons"].toStringList().join(" · ").toHtmlEscaped()+"</td><td>"+
                    escape(trial.value("state","—"))+"</td></tr>";
            }
            doc+="</table>";
            const auto preview=analysis["decode"].toMap();
            if (preview["validated"].toBool()) {
                doc+="<p>"+tr("快照试解通过协议检查的帧数","Protocol-checked snapshot frames")+" · "+
                     escape(preview["frames"])+"</p><pre>"+escape(preview["text"])+"</pre>";
            }
        }
    }
    title(tr("持续解码结果","Streaming decoder evidence"));
    doc+="<dl>";
    field(tr("实际挂载","Mounted decoder"),job.value("mounted","—").toString());
    field(tr("输出证据","Evidence"),decode["state"].toString());
    field(tr("输出次数","Outputs"),number(decode["frames"],0,{}));
    field(tr("证据评分","Evidence score"),percent(decode["score"]));
    if (decode.contains("rejected")) field(tr("拒帧","Rejected frames"),number(decode["rejected"],0,{}));
    if (job.contains("snapshotPackets")) field(tr("快照报文","Snapshot messages"),number(job["snapshotPackets"],0,{}));
    if (job.contains("packets")) field(tr("持续接收报文","Streaming messages"),number(job["packets"],0,{}));
    if (job.contains("missedPackets")) field(tr("缓冲区未保留的报文","Messages omitted by buffer limits"),number(job["missedPackets"],0,{}));
    if (job.contains("lines")) field(tr("图像行数","Image lines"),number(job["lines"],0,{}));
    if (job.contains("archivedPositions")) field(tr("轨迹点","Track points"),number(job["archivedPositions"],0,{}));
    doc+="</dl><p>"+tr("评分反映特征匹配或输出证据，并非统计概率。只有通过协议检查的帧标为 validated-frames。",
                         "Scores describe feature fit or observed output, not probabilities. Only protocol-checked frames are marked validated-frames.")+"</p>";
    if (job.contains("decodedText")) doc+="<pre>"+escape(job["decodedText"])+"</pre>";
    if (job.contains("image")) {
        const auto name=QFileInfo(job["image"].toString()).fileName();
        doc+="<img alt=\"APT\" src=\""+QString::fromLatin1(QUrl::toPercentEncoding(name))+"\">";
        doc+="<p>"+escape(job["firstLineUtc"])+(job["estimatedUtc"].toBool() ? tr(" · 估算 UTC"," · Estimated UTC") : "")+"</p>";
    }
    title(tr("归档文件","Archived files"));
    doc+="<ul>";
    auto entry=[&](const QVariant& value) {
        const auto name=QFileInfo(value.toString()).fileName();
        if (name.isEmpty()) return;
        const auto path=QString::fromLatin1(QUrl::toPercentEncoding(name));
        doc+="<li><a href=\"./"+path+"\">"+name.toHtmlEscaped()+"</a></li>";
    };
    for (auto key:{"report","telemetry","track","decoderFile","image"}) entry(job[key]);
    for (const auto& layer:job["registered"].toList()) entry(layer);
    for (auto key:{"segments","audioSegments"}) for (const auto& part:job[key].toList()) {
        const auto row=part.toMap();
        entry(row["path"]);entry(row["metadata"]);entry(row["track"]);
    }
    doc+="</ul><footer>SDRX "+escape(job["version"])+" &nbsp; · &nbsp; "+escape(job["id"])+" &nbsp; · &nbsp; "+escape(job["finishedUtc"])+"</footer></body></html>";
    return doc.toUtf8();
}
} // namespace sdrx::geo
