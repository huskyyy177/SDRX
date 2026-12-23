#include "radio/Terrestrial.h"
#include "radio/CodecLibrary.h"
#include <stdexcept>

namespace sdrx::radio {
namespace {
using TsSink = int(*)(void*, const uint8_t*, size_t);
struct Modem {
    CodecLibrary lib{"sdrx_terrestrial"};
    void* (*rxNew)(int, int, double) = nullptr;
    void (*rxFree)(void*) = nullptr;
    int (*rxPush)(void*, const cf32*, size_t, void*, TsSink) = nullptr;
    void* (*txNew)(int, int, const char*) = nullptr;
    void (*txFree)(void*) = nullptr;
    int (*txRead)(void*, cf32*, size_t) = nullptr;
    bool ready = lib.symbol(rxNew, "sdrx_tv_rx_new") && lib.symbol(rxFree, "sdrx_tv_rx_free") &&
                 lib.symbol(rxPush, "sdrx_tv_rx_push") && lib.symbol(txNew, "sdrx_tv_tx_new") &&
                 lib.symbol(txFree, "sdrx_tv_tx_free") && lib.symbol(txRead, "sdrx_tv_tx_read");
};
struct EtiModem {
    CodecLibrary lib{"sdrx_eti"};
    void* (*open)(const char*) = nullptr;
    int (*read)(void*, cf32*, size_t) = nullptr;
    void (*close)(void*) = nullptr;
    bool ready = lib.symbol(open, "sdrx_eti_open") && lib.symbol(read, "sdrx_eti_read") && lib.symbol(close, "sdrx_eti_free");
};
const EtiModem& etiModem() { static EtiModem instance; return instance; }
const Modem& modem() { static Modem instance; return instance; }
struct PacketSink {
    OrderedFileWriter& writer;
    std::size_t accepted=0;
};
int savePackets(void* handle, const uint8_t* data, size_t bytes) noexcept {
    auto& sink=*static_cast<PacketSink*>(handle);
    if (!data || bytes % 188 || bytes>8*1024*1024) return 0;
    for (size_t i = 0; i < bytes; i += 188) if (data[i] != 0x47) return 0;
    try {
        if (!sink.writer.append(QByteArray(reinterpret_cast<const char*>(data),qsizetype(bytes)))) return 0;
        sink.accepted+=bytes/188;
        return 1;
    } catch (...) {return 0;} // Do not throw across the C callback.

}
double ofdmRate(int khz) { return khz == 1712 ? 131e6 / 71 : khz * 8000. / 7; }
}
bool etiAvailable() { return etiModem().ready; }
bool terrestrialAvailable() { return modem().ready; }
bool terrestrialWidth(bool t2, int khz) { return (t2 && khz == 1712) || khz == 6000 || khz == 7000 || khz == 8000; }

TerrestrialReceiver::TerrestrialReceiver(bool t2, int khz, double rate, const std::filesystem::path& path) : file_(path) {
    if (!modem().ready || !(decoder_ = modem().rxNew(t2, khz, rate)))
        throw std::invalid_argument("无法启动地面数字电视接收器，请检查带宽与采样率");
}
TerrestrialReceiver::~TerrestrialReceiver() { finish(); }
void TerrestrialReceiver::finish() {
    if (!decoder_) return;
    if (!failed_) {
        push(nullptr,0);
    }
    modem().rxFree(decoder_);decoder_=nullptr;
    file_.finish();
}
void TerrestrialReceiver::feed(std::span<const cf32> iq) {
    if (!decoder_ || failed_ || iq.empty()) return;
    push(iq.data(),iq.size());
}
void TerrestrialReceiver::push(const cf32* data,std::size_t count) {
    PacketSink sink{file_};
    const auto n=modem().rxPush(decoder_,data,count,&sink,savePackets);
    packets_+=sink.accepted;
    if (n<0 || std::size_t(n)!=sink.accepted) failed_=true;
}
std::string TerrestrialReceiver::status() const {
    if (auto err=file_.error(); !err.empty()) return "写入传输流失败 · "+err;
    if (failed_) return "地面电视解码或传输流格式错误";
    if (packets_) return "已同步 · " + file_.name();
    return "正在搜索地面数字电视信号";
}
BroadcastProgram::BroadcastProgram(bool t2, int khz, double rate, const std::filesystem::path& path)
    : read_(modem().txRead), close_(modem().txFree), real_(ofdmRate(khz), rate), imag_(ofdmRate(khz), rate) {
    const auto name = path.u8string();
    if (!modem().ready || !(encoder_ = modem().txNew(t2, khz, reinterpret_cast<const char*>(name.c_str()))))
        throw std::invalid_argument("请检查电视通道带宽并选择 188 字节对齐的 MPEG-TS 文件");
}
BroadcastProgram::BroadcastProgram(double rate, const std::filesystem::path& path)
    : read_(etiModem().read), close_(etiModem().close), real_(2048000., rate), imag_(2048000., rate) {
    const auto name = path.u8string();
    if (!etiAvailable() || !(encoder_ = etiModem().open(reinterpret_cast<const char*>(name.c_str()))))
        throw std::invalid_argument("请选择有效的 Mode I 原始 ETI(NI) 节目复用流（每帧 6144 字节）");
}
BroadcastProgram::~BroadcastProgram() { close_(encoder_); }
cf32 BroadcastProgram::next() {
    if (cursor_ == i_.size()) {
        if (read_(encoder_, input_.data(), input_.size()) != int(input_.size()))
            throw std::runtime_error("节目输入帧损坏或无法读取");
        for (size_t i=0; i<input_.size(); ++i) scratch_[i] = input_[i].real();
        real_.process(scratch_.data(), scratch_.size(), i_);
        for (size_t i=0; i<input_.size(); ++i) scratch_[i] = input_[i].imag();
        imag_.process(scratch_.data(), scratch_.size(), q_);
        cursor_ = 0;
    }
    const auto at = cursor_++;
    return {i_[at], q_[at]};
}
}
