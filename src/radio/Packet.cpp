#include "radio/Packet.h"
#include <algorithm>
#include <cmath>
#include <cctype>
#include <stdexcept>
#include <string_view>

namespace sdrx::radio {
namespace {
constexpr char letters[] = "\0E\nA SIU\rDRJNFCKTZLWHYPQOBG\0MXV\0";
constexpr char figures[] = "\0003\n- '87\r\0054\a,!:(5+)2\2436019?&\000./;\0";
static_assert(sizeof(letters) == 33 && sizeof(figures) == 33);
void serialCode(Bytes& out, unsigned code) {
    out.push_back(0);
    for (unsigned i = 0; i < 5; ++i) out.push_back((code >> i) & 1);
    out.insert(out.end(), 2, 1);
}
void address(Bytes& frame, std::string_view value, bool last) {
    auto dash = value.find('-');
    auto call = value.substr(0, dash);
    if (call.empty() || call.size() > 6) throw std::invalid_argument("呼号应为 1–6 个字母或数字");
    unsigned ssid = 0;
    if (dash != value.npos) {
        auto suffix = value.substr(dash + 1);
        if (suffix.empty() || suffix.size() > 2) throw std::invalid_argument("SSID 范围为 0–15");
        for (char c : suffix) {
            if (c < '0' || c > '9') throw std::invalid_argument("无效 SSID");
            ssid = ssid * 10 + c - '0';
        }
        if (ssid > 15) throw std::invalid_argument("SSID 范围为 0–15");
    }
    for (char c : call) {
        if (!std::isalnum(static_cast<unsigned char>(c))) throw std::invalid_argument("无效呼号");
        frame.push_back(static_cast<std::uint8_t>(std::toupper(static_cast<unsigned char>(c)) << 1));
    }
    frame.insert(frame.end(), 6 - call.size(), ' ' << 1);
    frame.push_back((last ? 0x61 : 0xe0) | (ssid << 1));
}
std::optional<double> coordinate(std::string_view s, unsigned degrees, char positive, char negative) {
    if (s.size() != degrees + 6 || s[degrees+2] != '.') return {};
    unsigned d = 0, minutes = 0;
    for (unsigned i = 0; i + 1 < s.size(); ++i) {
        if (i == degrees+2) continue;
        if (s[i] < '0' || s[i] > '9') return {};
        if (i < degrees) d = d * 10 + s[i] - '0'; else minutes = minutes * 10 + s[i] - '0';
    }
    if (minutes >= 6000 || (s.back() != negative && s.back() != positive)) return {};
    double value = d + minutes / 6000.;
    if (value > (degrees == 2 ? 90 : 180)) return {};
    return s.back() == negative ? -value : value;
}
}
unsigned field(std::span<const std::uint8_t> bytes, unsigned first, unsigned count) {
    unsigned value = 0;
    for (unsigned i = first; i < first + count; ++i) value = (value << 1) | ((bytes[i / 8] >> (7 - i % 8)) & 1);
    return value;
}
std::uint16_t frameCrc(std::span<const std::uint8_t> bytes) {
    unsigned crc = 0xffff;
    for (auto byte : bytes) {
        crc ^= byte;
        for (int b = 0; b < 8; ++b) crc = (crc >> 1) ^ ((crc & 1) ? 0x8408 : 0);
    }
    return static_cast<std::uint16_t>(~crc);
}
Bytes rttySymbols(std::string_view text) {
    Bytes out(12, 1);
    bool shifted = false;
    serialCode(out, 31);
    for (unsigned char c : text) {
        char value = static_cast<char>(std::toupper(c));
        auto table = [&](bool f) { return std::string_view(f ? figures : letters, 32); };
        auto code = table(shifted).find(value);
        if (code == std::string_view::npos) {
            code = table(!shifted).find(value);
            if (code == std::string_view::npos || !value) throw std::invalid_argument("电文含 ITA2 无法编码的字符");
            shifted = !shifted;
            serialCode(out, shifted ? 27 : 31);
        }
        serialCode(out, unsigned(code));
    }
    out.insert(out.end(), 8, 1);
    return out;
}
Bytes packetSymbols(std::string_view source, std::string_view destination, std::string_view text) {
    if (text.size() > 256) throw std::invalid_argument("AX.25 信息字段最多 256 字节");
    Bytes data;
    address(data, destination, false); address(data, source, true);
    data.insert(data.end(), {0x03, 0xf0}); data.insert(data.end(), text.begin(), text.end());
    auto crc = frameCrc(data); data.push_back(crc & 255); data.push_back(crc >> 8);
    Bytes out;
    auto flag = [&] { for (int i = 0; i < 8; ++i) out.push_back((0x7e >> i) & 1); };
    for (int i = 0; i < 24; ++i) flag();
    int ones = 0;
    for (auto octet : data) for (int b = 0; b < 8; ++b) {
        bool one = (octet >> b) & 1;
        out.push_back(one); ones = one ? ones+1 : 0;
        if (ones == 5) { out.push_back(0); ones = 0; }
    }
    flag(); flag();
    bool tone = true;
    for (auto& bit : out) { if (!bit) tone = !tone; bit = tone; }
    return out;
}
void Hdlc::bit(bool value, const std::function<void(std::span<const std::uint8_t>)>& receive) {
    window_ = ((window_ << 1) | value) & 255;
    if (collecting_) bits_.push_back(value);
    if (window_ != 0x7e) {
        if (bits_.size() > 4096) { collecting_ = false; bits_.clear(); }
        return;
    }
    if (collecting_ && bits_.size() >= 32) {
        Bytes frame;
        unsigned ones = 0, count = 0;
        bool valid = true;
        for (std::size_t i = 0; i + 8 < bits_.size(); ++i) {
            bool one = bits_[i];
            if (ones == 5) { if (one) { valid = false; break; } ones = 0; continue; }
            if (!(count % 8)) frame.push_back(0);
            frame.back() |= one << (count++ % 8);
            ones = one ? ones+1 : 0;
        }
        if (valid && !(count % 8) && frame.size() > 2 && frameCrc(frame) == 0x0f47)
            receive(std::span(frame).first(frame.size()-2));
    }
    collecting_ = true; bits_.clear();
}
void readAprsPosition(Message& m,std::string_view payload) {
    if (payload.empty()) return;
    const auto type=payload.front();
    if (type!='!' && type!='=' && type!='/' && type!='@') return;
    const size_t prefix=(type=='/' || type=='@') ? 8 : 1;
    if (payload.size()<prefix+10) return;
    const auto position=payload.substr(prefix);
    if (position.size()>=19 && position[0]>='0' && position[0]<='9') {
        m.latitude=coordinate(position.substr(0,8),2,'N','S');
        m.longitude=coordinate(position.substr(9,9),3,'E','W');
    } else {
        if (position[0]!='/' && position[0]!='\\' && !(position[0]>='A' && position[0]<='Z')) return;
        auto base91=[](std::string_view digits)->std::optional<int> {
            int n=0;for(unsigned char c:digits){if(c<33 || c>123)return {};n=91*n+c-33;}return n;
        };
        const auto lat=base91(position.substr(1,4)),lon=base91(position.substr(5,4));
        if (lat && lon && *lat<=180*380926 && *lon<=360*190463) {
            m.latitude=90.-*lat/380926.;m.longitude=-180.+*lon/190463.;
        }
    }
}
std::optional<Message> readPacket(std::span<const std::uint8_t> data) {
    std::vector<std::string> calls;
    std::size_t pos = 0;
    while (pos+7 <= data.size() && calls.size() < 10) {
        std::string call;
        for (unsigned i = 0; i < 6; ++i) {
            unsigned c = data[pos+i] >> 1;
            if ((data[pos+i] & 1) || (c != ' ' && !std::isalnum(c))) return {};
            if (c != ' ') call += char(c);
        }
        if (call.empty()) return {};
        unsigned ssid = (data[pos+6] >> 1) & 15;
        if (ssid) call += '-' + std::to_string(ssid);
        calls.push_back(call); pos += 7;
        if (data[pos-1] & 1) break;
    }
    if (calls.size() < 2 || !(data[pos-1]&1) || pos >= data.size()) return {};
    Message m; m.raw.assign(data.begin(),data.end()); m.station = calls[1]; m.text = calls[1] + '>' + calls[0];
    for (std::size_t i = 2; i < calls.size(); ++i) m.text += ',' + calls[i];
    unsigned control = data[pos++];
    if ((control & 0xef) != 0x03 || pos >= data.size() || data[pos++] != 0xf0) {
        m.text += " [AX.25 control=" + std::to_string(control) + "]"; return m;
    }
    std::string payload(data.begin()+pos, data.end());
    for (char& c : payload) if (static_cast<unsigned char>(c) < 32) c = ' ';
    m.text += ':' + payload;
    // APRS101 chapter 13. Keep raw counts: calibration depends on the sender.
    if (payload.starts_with("T#") && payload.size()>=34 && payload[5]==',') {
        AprsTelemetry t;
        t.sequence=payload.substr(2,3);
        bool valid=t.sequence=="MIC" || t.sequence.find_first_not_of("0123456789")==std::string::npos;
        for (int i=0;i<5 && valid;++i) {
            const auto at=6+4*i;
            const auto value=payload.substr(at,3);
            valid=payload[at+3]==',' && value.find_first_not_of("0123456789")==std::string::npos;
            if(valid) {t.analog[i]=unsigned(std::stoi(value));valid=t.analog[i]<=255;}
        }
        t.digital=payload.substr(26,8);
        if(valid && t.digital.find_first_not_of("01")==std::string::npos) m.telemetry=t;
    }
    readAprsPosition(m,payload);
    return m;
}
std::optional<Message> readAis(std::span<const std::uint8_t> data) {
    if (data.size() < 5) return {};
    unsigned type = field(data,0,6), mmsi = field(data,8,30);
    if (!type || type > 27 || !mmsi) return {};
    Message m; m.raw.assign(data.begin(),data.end()); m.station = std::to_string(mmsi);
    m.text = "AIS " + std::to_string(type) + " · MMSI " + m.station;
    // AIS static reports (5, 19, and the two halves of 24) are independent
    // from position reports. Never infer a new fix from a vessel name.
    const auto bits=data.size()*8;
    const auto part=type==24?field(data,38,2):2;
    unsigned nameAt=0;
    if(type==5 && bits>=240) { nameAt=112;m.traffic.shipType=field(data,232,8); }
    if(type==19 && bits>=271) { nameAt=143;m.traffic.shipType=field(data,263,8); }
    if(type==24 && part==0 && bits>=160) nameAt=40;
    if(type==24 && part==1 && bits>=48) m.traffic.shipType=field(data,40,8);
    if(nameAt) {
        for(unsigned i=0;i<20;++i) {
            auto ch=field(data,nameAt+6*i,6);
            if(!ch) break;
            m.traffic.call+=char(ch<32?ch+64:ch);
        }
        while(!m.traffic.call.empty() && m.traffic.call.back()==' ') m.traffic.call.pop_back();
        if(!m.traffic.call.empty()) m.text+=" · "+m.traffic.call;
    }
    if(m.traffic.shipType) m.text+=" · 船型 "+std::to_string(*m.traffic.shipType);
    if (type==8 && data.size()>=7) {
        m.text+=" · DAC "+std::to_string(field(data,40,10))+" / FI "+std::to_string(field(data,50,6))+" · ";
        constexpr char hex[]="0123456789ABCDEF";
        for (auto b:data.subspan(7)) {m.text+=hex[b>>4]; m.text+=hex[b&15];}
    }
    unsigned pos = type >= 1 && type <= 3 ? 61 : (type == 18 || type == 19 ? 57 : 0);
    if (pos && data.size()*8 >= pos+55) {
        auto signedField = [&](unsigned first, unsigned bits) { auto n = int(field(data, first, bits)); return (n & (1 << (bits-1))) ? n - (1 << bits) : n; };
        double lat = signedField(pos+28,27)/600000., lon = signedField(pos,28)/600000.;
        if (std::abs(lat)<=90 && std::abs(lon)<=180) { m.latitude=lat; m.longitude=lon; m.text += " · " + std::to_string(lat) + ", " + std::to_string(lon); }
        auto speed = field(data, pos-11, 10);
        if (speed < 1023) {
            m.traffic.speedKt = speed / 10.;
            m.text += " · " + std::to_string(*m.traffic.speedKt) + " kn";
        }
        if (data.size()*8 >= pos+67) {
            const auto course = field(data, pos+55, 12);
            if (course < 3600) m.traffic.course = course / 10.;
        }
    }
    return m;
}
FskReceiver::FskReceiver(FskMode mode, double rate, double baud, double shift, bool reverse)
    : mode_(mode), rate_(rate), baud_(mode == FskMode::Packet || mode == FskMode::DscVhf ? 1200 : mode == FskMode::Ais ? 9600 : (mode == FskMode::DscHf || mode == FskMode::Navtex) ? 100 : baud), shift_(shift), reverse_(reverse) {
    alpha_ = 1 - std::exp(-kTwoPi * baud_ * 1.5 / rate_);
    if (mode != FskMode::Packet && mode != FskMode::DscVhf) return;
    for (int i = 0; i < 2; ++i) {
        const double tone = mode == FskMode::Packet ? (i ? 2200. : 1200.) : (i ? 2100. : 1300.);
        tones_[i].rotation = std::polar(1., kTwoPi * tone / rate_);
        tones_[i].history.resize(std::max(2, int(std::lround(rate_ / baud_))));
    }
}
double FskReceiver::toneDifference(double audio) {
    for (auto& t : tones_) {
        auto value = t.oscillator * audio;
        t.sum += value - t.history[cursor_]; t.history[cursor_] = value;
        t.oscillator *= t.rotation;
    }
    if (++cursor_ == tones_[0].history.size()) cursor_ = 0;
    return std::norm(tones_[0].sum) - std::norm(tones_[1].sum);
}
void FskReceiver::serial(bool mark, const Report& report) {
    if (serialBit_ == -2) {
        if (!mark && previousLevel_) { serialBit_ = -1; phase_ = 0; code_ = 0; }
    } else if ((phase_ += baud_/rate_) >= 0.5) {
        phase_ -= 1;
        if (serialBit_ == -1 && mark) { serialBit_ = -2; return; }
        if (serialBit_ >= 0 && serialBit_ < 5) code_ |= int(mark) << serialBit_;
        if (++serialBit_ == 6) {
            serialBit_ = -2;
            if (!mark) return;
            if (code_ == 31 || code_ == 27) figures_ = code_ == 27;
            else if (char c = (figures_ ? figures : letters)[code_]; c && (c >= 32 || c == '\n' || c == '\r'))
                report({std::string(1,c)});
        }
    }
}
void FskReceiver::feed(std::span<const cf32> iq, const Report& report) {
    for (auto sample : iq) {
        auto d = sample * std::conj(previous_); previous_ = sample;
        double hz = std::atan2(d.imag(),d.real()) * rate_ / kTwoPi;
        if (mode_ == FskMode::Packet || mode_ == FskMode::DscVhf) level_ = toneDifference(hz) >= 0;
        else {
            lowpass_ += alpha_ * (hz-lowpass_);
            double threshold = mode_ == FskMode::Rtty ? shift_*0.09 : (mode_ == FskMode::DscHf || mode_ == FskMode::Navtex) ? 8.5 : 120;
            if (std::abs(lowpass_) > threshold) level_ = (lowpass_ > 0) != reverse_;
        }
        if (mode_ == FskMode::Rtty) serial(level_, report);
        else {
            if (level_ != previousLevel_) phase_ = 0;
            auto before = phase_; phase_ += baud_/rate_;
            if (before < 0.5 && phase_ >= 0.5) {
                if (mode_ == FskMode::Navtex) {
                    if (auto text=navtex_.bit(level_)) report(Message{std::move(*text)});
                } else if (mode_ == FskMode::DscHf || mode_ == FskMode::DscVhf) {
                    if (auto text = dsc_.bit(level_)) report({std::move(*text)});
                } else {
                    hdlc_.bit(level_ == sampled_, [&](auto bytes) {
                        auto message = mode_ == FskMode::Packet ? readPacket(bytes) : readAis(bytes);
                        if (message) report(std::move(*message));
                    });
                }
                sampled_ = level_;
            }
            if (phase_ >= 1) phase_ -= 1;
        }
        previousLevel_ = level_;
    }
}
} // namespace sdrx::radio
