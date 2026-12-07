#include "core/SerialPort.h"

#include <QRegularExpression>
#include <algorithm>
#include <array>
#include <cwchar>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <Windows.h>
#endif

namespace sdrx {
QStringList SerialPort::availablePorts() {
    QStringList ports;
#ifdef _WIN32
    std::vector<wchar_t> devices(65536);
    if (!QueryDosDeviceW(nullptr, devices.data(), static_cast<DWORD>(devices.size()))) return ports;
    const QRegularExpression pattern(QStringLiteral("^COM[1-9][0-9]{0,4}$"));
    for (const wchar_t* current = devices.data(); *current; current += std::wcslen(current) + 1) {
        const auto name = QString::fromWCharArray(current).toUpper();
        if (pattern.match(name).hasMatch()) ports.push_back(name);
    }
    ports.removeDuplicates();
    std::sort(ports.begin(), ports.end(), [](const QString& a, const QString& b) {
        return a.mid(3).toInt() < b.mid(3).toInt();
    });
#endif
    return ports;
}

bool SerialPort::open(const QString& port, unsigned baud, QString& error) {
    close();
#ifdef _WIN32
    if (!availablePorts().contains(port)) { error = QStringLiteral("串口不可用，请刷新后重新选择"); return false; }
    const auto path = (QStringLiteral("\\\\.\\") + port).toStdWString();
    const auto handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        error = QStringLiteral("无法打开 %1（Windows 错误 %2）").arg(port).arg(GetLastError());
        return false;
    }
    DCB settings{};
    settings.DCBlength = sizeof(settings);
    settings.BaudRate = baud;
    settings.ByteSize = 8;
    settings.Parity = NOPARITY;
    settings.StopBits = ONESTOPBIT;
    settings.fBinary = TRUE;
    settings.fDtrControl = DTR_CONTROL_DISABLE;
    settings.fRtsControl = RTS_CONTROL_DISABLE;
    COMMTIMEOUTS timeouts{};
    // With both total read timeouts at zero, MAXDWORD returns available bytes immediately.
    timeouts.ReadIntervalTimeout = MAXDWORD;
    timeouts.WriteTotalTimeoutConstant = 40;
    if (!SetCommState(handle, &settings) || !SetCommTimeouts(handle, &timeouts)) {
        error = QStringLiteral("无法配置 %1 为 %2 baud · 8N1（Windows 错误 %3）").arg(port).arg(baud).arg(GetLastError());
        CloseHandle(handle);
        return false;
    }
    handle_ = handle;
    return true;
#else
    (void)port; (void)baud;
    error = QStringLiteral("串口当前支持 Windows");
    return false;
#endif
}

void SerialPort::close() {
#ifdef _WIN32
    if (handle_) CloseHandle(handle_);
#endif
    handle_ = nullptr;
}
int SerialPort::paddleContacts() const {
#ifdef _WIN32
    DWORD flags=0;
    if (handle_ && GetCommModemStatus(handle_,&flags)) return ((flags&MS_CTS_ON) ? 1 : 0) | ((flags&MS_DSR_ON) ? 2 : 0);
#endif
    return -1;
}
int SerialPort::read(std::span<char> dst, QString& error) {
#ifdef _WIN32
    DWORD received = 0;
    if (handle_ && ReadFile(handle_, dst.data(), static_cast<DWORD>(dst.size()), &received, nullptr)) return int(received);
    error = QStringLiteral("串口读取失败（Windows 错误 %1）").arg(GetLastError());
#else
    (void)dst; error = QStringLiteral("串口当前支持 Windows");
#endif
    return -1;
}
int SerialPort::write(QByteArrayView data, QString& error) {
#ifdef _WIN32
    DWORD sent = 0;
    if (handle_ && WriteFile(handle_, data.data(), static_cast<DWORD>(data.size()), &sent, nullptr)) return int(sent);
    error = QStringLiteral("串口写入失败（Windows 错误 %1）").arg(GetLastError());
#else
    (void)data; error = QStringLiteral("串口当前支持 Windows");
#endif
    return -1;
}
} // namespace sdrx
