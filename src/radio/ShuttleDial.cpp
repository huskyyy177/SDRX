#include "radio/ShuttleDial.h"
#include <algorithm>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <setupapi.h>
extern "C" {
#include <hidsdi.h>
}
#endif

namespace sdrx {
std::optional<JogMovement> ShuttleReports::decode(std::span<const std::uint8_t> bytes) {
    if (bytes.size()!=5) return {};
    const int ring = bytes[0] <= 127 ? bytes[0] : int(bytes[0])-256;
    if (std::abs(ring)>7) return {};
    const unsigned counter=bytes[1], buttons=bytes[3] | (unsigned(bytes[4])<<8);
    const int steps = previous_ ? int((counter-*previous_+128)&255)-128 : 0;
    const bool mute = previous_ && (buttons & ~buttons_ & muteMask_);
    previous_=counter; buttons_=buttons;
    return JogMovement{steps,ring,mute};
}
struct ShuttleDial::Device {
#ifdef _WIN32
    HANDLE file=INVALID_HANDLE_VALUE;
    OVERLAPPED io{};
    std::vector<std::uint8_t> buffer;
    bool pending=false;
    ~Device() {
        if (file!=INVALID_HANDLE_VALUE) {
            if (pending) { DWORD bytes; CancelIoEx(file,&io); GetOverlappedResult(file,&io,&bytes,TRUE); }
            CloseHandle(file);
        }
        if (io.hEvent) CloseHandle(io.hEvent);
    }
#endif
    ShuttleReports reports;
};
ShuttleDial::ShuttleDial() {
    poll_.setInterval(12);
    repeat_.setInterval(140);
    connect(&poll_,&QTimer::timeout,this,&ShuttleDial::read);
    connect(&repeat_,&QTimer::timeout,this,[this]{ if (ring_) emit tuned(ring_); });
}
ShuttleDial::~ShuttleDial() = default;
void ShuttleDial::close() {
    poll_.stop();repeat_.stop();ring_=0;device_.reset();status_.clear();emit changed();
}
void ShuttleDial::open() {
    close();
#ifdef _WIN32
    GUID guid; HidD_GetHidGuid(&guid);
    const auto devices=SetupDiGetClassDevsW(&guid,nullptr,nullptr,DIGCF_PRESENT|DIGCF_DEVICEINTERFACE);
    if (devices!=INVALID_HANDLE_VALUE) {
        for (DWORD i=0;!device_;++i) {
            SP_DEVICE_INTERFACE_DATA entry{};entry.cbSize=sizeof(entry);
            if (!SetupDiEnumDeviceInterfaces(devices,nullptr,&guid,i,&entry)) break;
            DWORD bytes=0;SetupDiGetDeviceInterfaceDetailW(devices,&entry,nullptr,0,&bytes,nullptr);
            if (bytes<sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) continue;
            std::vector<std::byte> storage(bytes);
            auto* detail=reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(storage.data());detail->cbSize=sizeof(*detail);
            if (!SetupDiGetDeviceInterfaceDetailW(devices,&entry,detail,bytes,nullptr,nullptr)) continue;
            auto dev=std::make_unique<Device>();
            dev->file=CreateFileW(detail->DevicePath,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr);
            HIDD_ATTRIBUTES id{};id.Size=sizeof(id);
            if (dev->file==INVALID_HANDLE_VALUE || !HidD_GetAttributes(dev->file,&id)) continue;
            const bool express=id.VendorID==0x0b33 && id.ProductID==0x0020;
            if (!express && !(id.VendorID==0x0b33 && id.ProductID==0x0030) && !(id.VendorID==0x05f3 && id.ProductID==0x0240)) continue;
            PHIDP_PREPARSED_DATA data=nullptr;
            if (!HidD_GetPreparsedData(dev->file,&data)) continue;
            HIDP_CAPS caps{}; auto parsed=HidP_GetCaps(data,&caps); HidD_FreePreparsedData(data);
            // The Windows HID class driver prepends a report-ID byte (zero for unnumbered reports).
            if (parsed!=HIDP_STATUS_SUCCESS || caps.InputReportByteLength!=6) continue;
            dev->io.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
            if (!dev->io.hEvent) continue;
            dev->buffer.resize(caps.InputReportByteLength);dev->reports=ShuttleReports(express);
            device_=std::move(dev);status_=express ? "ShuttleXpress" : "ShuttlePRO";poll_.start();
        }
        SetupDiDestroyDeviceInfoList(devices);
    }
#endif
    if (!device_) status_=QStringLiteral("未找到可读取的 Contour Shuttle");
    emit changed();
}
void ShuttleDial::read() {
#ifdef _WIN32
    auto& d=*device_;
    for (int count=0;count<16;++count) {
        DWORD received=0;
        if (!d.pending) {
            ResetEvent(d.io.hEvent);
            if (!ReadFile(d.file,d.buffer.data(),DWORD(d.buffer.size()),&received,&d.io)) {
                if (GetLastError()!=ERROR_IO_PENDING) break;
                d.pending=true;
            }
        }
        if (d.pending && !GetOverlappedResult(d.file,&d.io,&received,FALSE)) {
            if (GetLastError()==ERROR_IO_INCOMPLETE) return;
            break;
        }
        d.pending=false;
        if (received!=d.buffer.size()) continue;
        auto move=d.reports.decode(std::span(d.buffer).subspan(1));
        if (!move) continue;
        if (move->steps) emit tuned(move->steps);
        if (move->mute) emit muteToggled();
        if (ring_!=move->ring) {
            ring_=move->ring;
            if (ring_) {emit tuned(ring_);repeat_.start();} else repeat_.stop();
        }
        if(count==15) return;
    }
    close();status_=QStringLiteral("飞梭已断开");emit changed();
#endif
}
}
