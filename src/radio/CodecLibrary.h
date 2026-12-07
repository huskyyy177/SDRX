#pragma once
#include <QDir>
#include <QFileInfo>
#include <QLibrary>
#ifdef _WIN32
#include <windows.h>
#endif
namespace sdrx::radio {
class CodecLibrary {
public:
    explicit CodecLibrary(const QString& name) {
#ifdef _WIN32
        // Load private codecs only beside this executable. Tests can run without QCoreApplication.
        wchar_t path[32768]; auto size=GetModuleFileNameW(nullptr,path,32768); if(!size || size>=32768)return;
        library_.setFileName(QFileInfo(QString::fromWCharArray(path,int(size))).dir().filePath(name+".dll"));
#else
        library_.setFileName(name);
#endif
        ready_=library_.load();
    }
    template<class T> bool symbol(T& slot,const char* name) {if(!ready_)return false;slot=reinterpret_cast<T>(library_.resolve(name));return slot!=nullptr;}
private:
    QLibrary library_;bool ready_=false;
};
}
