#pragma once

#include <QDir>
#include <QFileInfo>
#include <QLibrary>
#include <cstddef>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#endif

namespace sdrx::radio {

// All counts are in the caller's units (complex pairs, PCM samples or
// packets). Do not cast signed status values to size_t before checking them.
inline std::size_t checkedOutput(int count, std::size_t capacity, unsigned stride=1) {
    if (count<0 || std::size_t(count)>capacity || !stride || count%stride)
        throw std::runtime_error("解码器返回的帧长度无效");
    return std::size_t(count);
}

class CodecLibrary {
public:
    explicit CodecLibrary(const QString& name) {
#ifdef _WIN32
        // Resolve beside the host even when the tests have no QCoreApplication.
        wchar_t path[32768];
        const auto size=GetModuleFileNameW(nullptr,path,32768);
        if (!size || size>=32768) return;
        const auto dir=QFileInfo(QString::fromWCharArray(path,int(size))).dir();
        library_.setFileName(dir.filePath(name+".dll"));
#else
        library_.setFileName(name);
#endif
        if (!library_.load()) return;
        if (name=="libcodec2" || name=="codec2") {
            const auto version=resolve<int(*)()>("freedv_get_version");
            ready_=version && version()==15;
        } else if (name=="sdrx_opus") {
            const auto version=resolve<const char*(*)()>("opus_get_version_string");
            const auto text=version ? QByteArray(version()) : QByteArray{};
            ready_=text.startsWith("libopus 1.");
        } else {
            const auto version=resolve<unsigned(*)()>("sdrx_codec_abi");
            ready_=version && version()==1;
        }
    }

    template<class T> bool symbol(T& slot,const char* name) {
        slot=ready_ ? resolve<T>(name) : nullptr;
        return slot!=nullptr;
    }
private:
    template<class T> T resolve(const char* name) {
        return reinterpret_cast<T>(library_.resolve(name));
    }
    QLibrary library_;
    bool ready_=false;
};
} // namespace sdrx::radio
