#include "ui/ProgrammeGuide.h"
#include "radio/CodecLibrary.h"
#include "radio/BroadcastApps.h"
#include <QtConcurrent>
#include <QFileInfo>
#include <QMap>

namespace sdrx {
namespace {
using Entry = void(*)(void*,quint16,qint64,quint32,const char*,size_t,const char*,size_t);
struct GuideRows { QMap<int,QVariantMap> stations; int count=0; };
void appendEntry(void* ctx, quint16 id, qint64 utc, quint32 seconds, const char* name, size_t nameSize,
                 const char* text, size_t textSize) {
    auto& data=*static_cast<GuideRows*>(ctx);
    auto& station=data.stations[id];
    const auto title=QString::fromUtf8(name,qsizetype(std::min<size_t>(nameSize,512)));
    const auto description=QString::fromUtf8(text,qsizetype(std::min<size_t>(textSize,1024)));
    if (utc==-1) {
        station={{"id",id},{"name",title},{"provider",description},{"events",QVariantList{}}};
    } else if (data.count<2048) {
        auto events=station.value("events").toList();
        events.append(QVariantMap{{"title",title},{"text",description},{"start",utc*1000},{"duration",seconds}});
        station.insert("events",events); ++data.count;
    }
}
QVariantMap scanFile(const QString& name) {
    static radio::CodecLibrary lib("sdrx_terrestrial");
    using Scan = int(*)(const char*,void*,Entry);
    static const auto scan=[] { Scan fn=nullptr; lib.symbol(fn,"sdrx_tv_guide"); return fn; }();
    if (!scan) return {{"error","节目表解析模块不可用"}};
    GuideRows data;
    if (scan(name.toUtf8().constData(),&data,appendEntry)<=0) return {{"error","请选择包含 188 字节 TS 包的本地录制文件"}};
    for (const auto& value : radio::readBroadcastApps(name)) {
        const auto app=value.toMap(); const int id=app.value("service").toInt();
        auto& service=data.stations[id];
        if (!service.contains("id")) service={{"id",id},{"name",QString::number(id)},{"events",QVariantList{}}};
        auto apps=service.value("apps").toList(); apps.append(app); service.insert("apps",apps);
    }
    QVariantList list;
    for (const auto& station:data.stations) list.append(station);
    return {{"services",list},{"events",data.count}};
}
}
ProgrammeGuide::ProgrammeGuide(QObject* parent) : QObject(parent) {
    connect(&worker_, &QFutureWatcher<QVariantMap>::finished, this, [this] { guide_=worker_.result(); emit changed(); });
}
void ProgrammeGuide::inspect(const QUrl& file) {
    if (busy()) return;
    const auto path=file.toLocalFile();
    if (!file.isLocalFile() || !QFileInfo(path).isFile()) { guide_={{"error","请选择本地传输流文件"}}; emit changed(); return; }
    guide_.clear(); worker_.setFuture(QtConcurrent::run(scanFile,path)); emit changed();
}
}
