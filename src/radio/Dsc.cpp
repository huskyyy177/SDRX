#include "radio/Dsc.h"
#include <bit>
#include <span>
#include <string_view>

namespace sdrx::radio {
namespace {
constexpr unsigned reverseSeven(unsigned value) {
    unsigned reversed = 0;
    for (int i=0; i<7; ++i) { reversed = 2*reversed + (value & 1); value >>= 1; }
    return reversed;
}
constexpr unsigned code(unsigned value) { return (reverseSeven(value) << 3) | (7-std::popcount(value)); }
constexpr int decode(unsigned word) {
    unsigned data = reverseSeven(word >> 3);
    return word == code(data) ? int(data) : -1;
}
constexpr std::array<unsigned,10> makeSync() {
    std::array<unsigned,10> matches{};
    auto symbol = [](int slot){ return code(slot%2 ? 111-slot/2 : 125); };
    for (int i=0; i<10; ++i) matches[i] = (symbol(i)<<20) | (symbol(i+1)<<10) | symbol(i+2);
    return matches;
}
constexpr auto sync = makeSync();
constexpr unsigned mask = (1u<<30)-1;
bool endCode(int n) { return n == 117 || n == 122 || n == 127; }
std::string digits(std::span<const int> fields) {
    std::string s;
    for (int n : fields) {
        if (n < 0 || n > 99) return {};
        s += char('0'+n/10); s += char('0'+n%10);
    }
    return s;
}
std::string identity(std::span<const int> fields) {
    auto s = digits(fields);
    if (!s.empty()) { if (s.back() == '0') s.pop_back(); else s.insert(9,"-"); }
    return s;
}
std::optional<std::string> describe(std::span<const int> msg) {
    const int format = msg.front();
    const bool broadcast = format == 116, distress = format == 112, area = format == 102;
    if (!broadcast && !distress && !area && format != 114 && format != 120 && format != 123) return {};
    const std::size_t from = distress ? 1 : broadcast ? 2 : 7;
    if (msg.size() < from+8) return {};
    const auto station = identity(msg.subspan(from,5));
    if (station.empty()) return {};
    const int category = distress ? 112 : msg[from-1];
    const char* label = nullptr;
    switch (category) {
    case 100: label = "常规"; break;
    case 108: label = "安全"; break;
    case 110: label = "紧急"; break;
    case 112: label = "遇险"; break;
    default: return {};
    }
    std::string text = "DSC "; text += label; text += " · MMSI " + station;
    if (distress) {
        if (msg.size()<16) return {};
        constexpr std::string_view nature[]{"火灾或爆炸","进水","碰撞","搁浅","倾斜","下沉","漂流","未指定","弃船","海盗或武装袭击","人员落水"};
        const int n = msg[6];
        text += " · ";
        text += n>=100 && n<=110 ? nature[n-100] : n==112 ? "EPIRB" : "原因未分类";
        auto where = digits(msg.subspan(7,5));
        if (where.size()==10 && where.front()>='0' && where.front()<='3') {
            const int q = where.front()-'0';
            text += " · " + where.substr(1,2) + "°" + where.substr(3,2) + (q>=2 ? "′S " : "′N ");
            text += where.substr(5,3) + "°" + where.substr(8,2) + (q%2 ? "′W" : "′E");
        }
        auto time = digits(msg.subspan(12,2));
        if (time.size()==4 && time.substr(0,2)<"24" && time.substr(2)<"60") text += " · " + time.substr(0,2) + ":" + time.substr(2) + " UTC";
    } else if (broadcast) text += " → 全船";
    else {
        const auto target = area ? digits(msg.subspan(1,5)) : identity(msg.subspan(1,5));
        if (target.empty()) return {};
        text += area ? " → 区域 " : " → "; text += target;
    }
    if (!distress) text += " · 指令 " + std::to_string(msg[from+5]) + "/" + std::to_string(msg[from+6]);
    return text;
}
}
std::optional<std::string> DscFramer::bit(bool level) {
    history_ = ((history_ << 1) | unsigned(level)) & mask;
    if (slot_ < 0) {
        for (int first=0; first<int(sync.size()); ++first) {
            if (history_ != sync[first] && (history_^mask) != sync[first]) continue;
            invert_ = history_ != sync[first];
            slot_ = first+3; sinceSync_ = 0;
            fields_.clear(); direct_.fill(-1);
            break;
        }
        return {};
    }
    if (++sinceSync_ < 10) return {};
    sinceSync_ = 0;
    const int n = decode((history_ ^ (invert_ ? mask : 0)) & 1023);
    const auto slot = slot_++;
    if (slot >= 160) { slot_ = -1; return {}; }
    if (!(slot & 1)) { direct_[slot%5] = n; return {}; }
    if (slot < 17) return {};
    // A repeat arrives five physical slots after its first transmission.
    const int earlier = direct_[slot%5];
    if ((n < 0 && earlier < 0) || (n >= 0 && earlier >= 0 && n != earlier)) { slot_ = -1; return {}; }
    const int value = n>=0 ? n : earlier;
    if (slot == 19) {
        if (fields_.front() != value) slot_ = -1;
        return {};
    }
    if (fields_.size() >= 9 && endCode(fields_.back())) {
        // The two final DX slots repeat EOS while its delayed copies and ECC arrive.
        // The same numeric value in a telecommand must not terminate the message.
        const int end = fields_.back();
        const int a = direct_[(slot-3)%5], b = direct_[(slot-1)%5];
        if ((a == end || b == end) && (a < 0 || a == end) && (b < 0 || b == end)) {
            slot_ = -1;
            int ecc = 0;
            for (int v : fields_) ecc ^= v;
            return ecc == value ? describe(fields_) : std::nullopt;
        }
    }
    fields_.push_back(value);
    return {};
}
} // namespace sdrx::radio
