#include "audio/FuncubeControl.h"

#include <array>

#ifdef _WIN32
#include <windows.h>
#include <setupapi.h>
extern "C" {
#include <hidsdi.h>
}
#include <vector>
#endif

namespace sdrx {

struct FuncubeControl::Impl {
    AudioIqKind kind = AudioIqKind::FuncubePro;
#ifdef _WIN32
    HANDLE device = INVALID_HANDLE_VALUE;
    bool powered = false;

    bool transfer(bool write, std::array<std::uint8_t, 65>& report) const {
        if (device == INVALID_HANDLE_VALUE) return false;
        OVERLAPPED io{};
        io.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!io.hEvent) return false;
        DWORD count = 0;
        constexpr DWORD reportBytes = 65;
        const BOOL done = write ? WriteFile(device, report.data(), reportBytes, &count, &io)
                                : ReadFile(device, report.data(), reportBytes, &count, &io);
        bool ok = done != FALSE;
        if (!done && GetLastError() == ERROR_IO_PENDING) {
            if (WaitForSingleObject(io.hEvent, 180) == WAIT_OBJECT_0) {
                ok = GetOverlappedResult(device, &io, &count, FALSE) != FALSE;
            } else {
                CancelIoEx(device, &io);
                GetOverlappedResult(device, &io, &count, TRUE);
            }
        }
        CloseHandle(io.hEvent);
        return ok && count == reportBytes;
    }

    bool command(std::uint8_t command, std::uint32_t value) const {
        std::array<std::uint8_t, 65> report{};
        report[1] = command;
        for (unsigned i = 0; i < 4; ++i) report[i + 2] = static_cast<std::uint8_t>(value >> (8 * i));
        if (!transfer(true, report)) return false;
        report.fill(0);
        return transfer(false, report) && report[1] == command && report[2] == 1;
    }
#endif
};

FuncubeControl::FuncubeControl() : impl_(std::make_unique<Impl>()) {}
FuncubeControl::~FuncubeControl() { close(); }

bool FuncubeControl::open(AudioIqKind kind, std::string& error) {
    close();
    impl_->kind = kind;
#ifdef _WIN32
    GUID guid{};
    HidD_GetHidGuid(&guid);
    const auto devices = SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devices == INVALID_HANDLE_VALUE) { error = "无法枚举 FUNcube HID 接口"; return false; }
    const USHORT product = kind == AudioIqKind::FuncubePlus ? 0xfb31 : 0xfb56;
    bool multiple = false;
    for (DWORD index = 0; ; ++index) {
        SP_DEVICE_INTERFACE_DATA entry{};
        entry.cbSize = sizeof(entry);
        if (!SetupDiEnumDeviceInterfaces(devices, nullptr, &guid, index, &entry)) break;
        DWORD bytes = 0;
        SetupDiGetDeviceInterfaceDetailW(devices, &entry, nullptr, 0, &bytes, nullptr);
        if (bytes < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) continue;
        std::vector<std::byte> storage(bytes);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(storage.data());
        detail->cbSize = sizeof(*detail);
        if (!SetupDiGetDeviceInterfaceDetailW(devices, &entry, detail, bytes, nullptr, nullptr)) continue;
        const auto handle = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (handle == INVALID_HANDLE_VALUE) continue;
        HIDD_ATTRIBUTES attributes{};
        attributes.Size = sizeof(attributes);
        const bool matched = HidD_GetAttributes(handle, &attributes) && attributes.VendorID == 0x04d8
                             && attributes.ProductID == product;
        if (!matched) { CloseHandle(handle); continue; }
        if (impl_->device != INVALID_HANDLE_VALUE) { CloseHandle(handle); multiple = true; break; }
        impl_->device = handle;
    }
    SetupDiDestroyDeviceInfoList(devices);
    if (multiple) { close(); error = "检测到多个同型号 FUNcube，当前一次只能配对一台"; return false; }
    if (impl_->device != INVALID_HANDLE_VALUE) return true;
    error = "未找到所选型号的 FUNcube HID 接口";
#else
    error = "FUNcube 的 USB 控制目前需要 Windows";
#endif
    return false;
}

bool FuncubeControl::configure(const AudioIqSettings& settings) {
#ifdef _WIN32
    const bool plus = impl_->kind == AudioIqKind::FuncubePlus;
    // Some early firmware does not implement Bias-T. An optional OFF
    // request must not block capture, but explicit activation still requires ACK.
    if (plus) impl_->command(126, 0);
    if (!impl_->command(110, static_cast<std::uint32_t>(settings.lna)) || !impl_->command(114, settings.mixer)) return false;
    if (!plus) return true;
    if (!impl_->command(117, static_cast<std::uint32_t>(settings.ifGain))) return false;
    if (settings.biasTee) {
        impl_->powered = true; // Also attempt power-off if the ACK is lost.
        if (!impl_->command(126, 1)) return false;
    }
    return true;
#else
    (void)settings;
    return false;
#endif
}

bool FuncubeControl::tune(std::uint32_t frequency) {
#ifdef _WIN32
    return impl_->command(101, frequency);
#else
    (void)frequency;
    return false;
#endif
}

void FuncubeControl::close() {
#ifdef _WIN32
    if (impl_->device == INVALID_HANDLE_VALUE) return;
    if (impl_->powered) impl_->command(126, 0);
    CloseHandle(impl_->device);
    impl_->device = INVALID_HANDLE_VALUE;
    impl_->powered = false;
#endif
}

} // namespace sdrx
