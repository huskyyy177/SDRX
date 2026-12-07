#include "app/UiText.h"
#include "app/StationInstruments.h"
#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibrary>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QUrlQuery>
#include <QtConcurrentRun>
#include <array>
#include <cstdint>
#ifdef _WIN32
#include <windows.h>
#endif

namespace sdrx {
namespace {
#ifdef _WIN32
// The x64 VISA C ABI uses 32-bit session handles and a pointer-sized attribute state.
QString visaExchange(const QString& address,const QByteArray& command) {
    wchar_t system[MAX_PATH];
    const unsigned length=GetSystemDirectoryW(system,MAX_PATH);
    if (!length || length>=MAX_PATH) return uiText("无法定位系统 VISA 运行库");
    const QDir dir(QString::fromWCharArray(system,length));
    QLibrary library(dir.filePath("visa64.dll"));
    if (!library.load()) { library.setFileName(dir.filePath("visa32.dll")); if(!library.load()) return uiText("找不到 x64 VISA 运行库"); }
    using Session=std::uint32_t;
    using Status=std::int32_t;
    const auto manager=reinterpret_cast<Status (*)(Session*)>(library.resolve("viOpenDefaultRM"));
    const auto open=reinterpret_cast<Status (*)(Session,const char*,unsigned,unsigned,Session*)>(library.resolve("viOpen"));
    const auto close=reinterpret_cast<Status (*)(Session)>(library.resolve("viClose"));
    const auto attr=reinterpret_cast<Status (*)(Session,unsigned,std::uintptr_t)>(library.resolve("viSetAttribute"));
    const auto write=reinterpret_cast<Status (*)(Session,const char*,unsigned,unsigned*)>(library.resolve("viWrite"));
    const auto read=reinterpret_cast<Status (*)(Session,char*,unsigned,unsigned*)>(library.resolve("viRead"));
    if (!manager || !open || !close || !attr || !write || !read) return uiText("VISA 运行库接口不完整");
    Session rm=0,device=0;
    auto error=manager(&rm);
    if (error<0) return uiText("无法打开 VISA 资源管理器");
    const auto releaseRm=qScopeGuard([&]{close(rm);});
    error=open(rm,address.toLatin1().constData(),0,1500,&device);
    if (error<0) return uiText("VISA 连接失败 0x%1").arg(quint32(error),8,16,QChar('0'));
    const auto release=qScopeGuard([&]{close(device);});
    if (attr(device,0x3fff001a,1500)<0) return uiText("VISA 无法设置读写时限");
    if (command.trimmed().endsWith('?')) {
        // Socket and serial resources need LF termination. Message-based
        // instruments can also terminate a response using their END indicator.
        attr(device,0x3fff0018,'\n'); attr(device,0x3fff0038,1);
    }
    unsigned count=0;
    error=write(device,command.constData(),unsigned(command.size()),&count);
    if (error<0 || count!=unsigned(command.size())) return uiText("VISA 写入失败");
    if (!command.trimmed().endsWith('?')) return uiText("指令已写入");
    std::array<char,4096> reply{};
    error=read(device,reply.data(),unsigned(reply.size()),&count);
    if(error<0 || count>reply.size()) return uiText("VISA 读取失败 0x%1").arg(quint32(error),8,16,QChar('0'));
    return QString::fromLatin1(reply.data(),count).trimmed();
}
struct LimeState { signed char rx,tx,rxPort,txPort,mode,notch,attenuation,swr,swrSource; };
static_assert(sizeof(LimeState)==9);
QString limeState(const QString& port,int filter,bool notch,int attenuation,bool apply) {
    QLibrary library(QDir(QCoreApplication::applicationDirPath()).filePath("LimeSuite.dll"));
    if (!library.load()) return uiText("程序目录缺少带 LimeRFE 支持的 LimeSuite.dll");
    const auto open=reinterpret_cast<void* (*)(const char*,void*)>(library.resolve("RFE_Open"));
    const auto close=reinterpret_cast<void (*)(void*)>(library.resolve("RFE_Close"));
    const auto get=reinterpret_cast<int (*)(void*,LimeState*)>(library.resolve("RFE_GetState"));
    const auto set=reinterpret_cast<int (*)(void*,LimeState)>(library.resolve("RFE_ConfigureState"));
    if (!open || !close || !get || !set) return uiText("LimeSuite 未导出 LimeRFE 接口");
    const auto path=port.toLatin1(); // LimeSuite expands COM10 and higher itself.
    auto* device=open(path.constData(),nullptr);
    if (!device) return uiText("无法打开 LimeRFE 串口");
    const auto release=qScopeGuard([&]{close(device);});
    LimeState state{};
    if (get(device,&state)!=0) return uiText("无法读取 LimeRFE 状态");
    if (apply) {
        if (state.mode!=0 && state.mode!=2) return uiText("板卡正在发射，请先释放 PTT");
        state.rx=static_cast<signed char>(filter);
        state.rxPort=filter==3 ? 3 : 1;
        state.mode=0;state.notch=notch;state.attenuation=static_cast<signed char>(attenuation);
        const int result=set(device,state);
        if (result) return uiText("LimeRFE 拒绝配置（%1）").arg(result);
        if (get(device,&state)!=0 || state.mode!=0 || state.rx!=filter || state.notch!=notch || state.attenuation!=attenuation)
            return uiText("LimeRFE 设置读回不符");
    }
    return uiText("RX 滤组 %1  ·  衰减 %2 dB  ·  陷波 %3  ·  模式 %4").arg(int(state.rx)).arg(int(state.attenuation)*2).arg(state.notch?"开":"关").arg(int(state.mode));
}
#endif
}
StationInstruments::StationInstruments() {
    connect(&job_,&QFutureWatcher<QString>::finished,this,[this]{done(job_.result());});
}
void StationInstruments::done(QString message) { working_=false;status_=std::move(message);emit changed(); }
void StationInstruments::visa(const QString& resource,const QString& command) {
    if (working_) return;
    const auto address=resource.trimmed(); const auto text=command.trimmed();
    const QRegularExpression ascii("^[ -~]{1,256}$");
    if (!ascii.match(address).hasMatch() || !ascii.match(text).hasMatch()) {done("请输入 VISA 资源和一行 SCPI 指令");return;}
#ifdef _WIN32
    working_=true;status_="正在访问仪器";emit changed();
    job_.setFuture(QtConcurrent::run(visaExchange,address,text.toLatin1()+'\n'));
#else
    done("此构建使用 Windows VISA 运行库");
#endif
}
void StationInstruments::lime(const QString& port,int filter,bool notch,int attenuation,bool apply) {
    if (working_) return;
    const auto serial=port.trimmed().toUpper();
    if (!QRegularExpression("^COM[1-9][0-9]{0,2}$").match(serial).hasMatch() || filter<1 || filter>11 || attenuation<0 || attenuation>7) {done("请检查串口、滤组及接收衰减");return;}
#ifdef _WIN32
    working_=true;status_="正在访问 LimeRFE";emit changed();
    job_.setFuture(QtConcurrent::run(limeState,serial,filter,notch,attenuation,apply));
#else
    done("此构建使用 Windows LimeSuite 运行库");
#endif
}
void StationInstruments::outlet(const QString& address,int id,const QString& action) {
    if (working_) return;
    auto url=QUrl::fromUserInput(address.trimmed());
    if (address.trimmed().isEmpty() || !url.isValid() || (url.scheme()!="http" && url.scheme()!="https") || url.host().isEmpty() || !url.userInfo().isEmpty() || (url.path()!="/" && !url.path().isEmpty()) || url.hasQuery() || url.hasFragment() || id<0 || id>255 || (action!="read" && action!="on" && action!="off")) {done("请输入 Shelly 地址、输出编号和操作");return;}
    const bool query=action=="read";
    url.setPath(query ? "/rpc/Switch.GetStatus" : "/rpc/Switch.Set");
    QUrlQuery parameters;parameters.addQueryItem("id",QString::number(id));
    if (!query) parameters.addQueryItem("on",action=="on"?"true":"false");
    url.setQuery(parameters);
    QNetworkRequest request(url);request.setTransferTimeout(2500);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    working_=true; status_="正在访问插座"; emit changed();
    auto* reply=http_.get(request);reply->setReadBufferSize(16384);
    connect(reply,&QNetworkReply::readyRead,reply,[reply]{if(reply->bytesAvailable()>=16384)reply->abort();});
    connect(reply,&QNetworkReply::finished,this,[this,reply,query]{
        reply->deleteLater();
        if (reply->error()!=QNetworkReply::NoError) {done(reply->errorString());return;}
        const auto obj=QJsonDocument::fromJson(reply->readAll()).object();
        const auto value=obj.value(query?"output":"was_on");
        if (!value.isBool()) {done("插座响应不含开关状态");return;}
        done(query ? (value.toBool()?"插座已开启":"插座已关闭") : uiText("开关指令已确认"));
    });
}
}
