#include "dsp/RdsGroups.h"

#include <algorithm>
#include <string_view>

namespace sdrx {
namespace {
constexpr std::uint32_t kBlockMask = (1u << 26) - 1u;
constexpr std::array<std::uint16_t, 4> kOffsets{0x0fc, 0x198, 0x168, 0x1b4};
constexpr std::uint16_t kOffsetCp = 0x350;
// At 1,187.5 bit/s this is approximately 1.4 seconds. Missing a single group
// must not make a station label flicker, but a lost station must not stay lit.
constexpr unsigned kLostSyncBits = 16u * 104u;

void appendUtf8(std::string& result, char32_t value) {
    if (value < 0x80) {
        result.push_back(static_cast<char>(value));
    } else if (value < 0x800) {
        result.push_back(static_cast<char>(0xc0u | (value >> 6)));
        result.push_back(static_cast<char>(0x80u | (value & 0x3fu)));
    } else {
        result.push_back(static_cast<char>(0xe0u | (value >> 12)));
        result.push_back(static_cast<char>(0x80u | ((value >> 6) & 0x3fu)));
        result.push_back(static_cast<char>(0x80u | (value & 0x3fu)));
    }
}

std::string text(const std::uint8_t* data, std::size_t size) {
    // RDS default G0 repertoire (NRSC-4-A Annex E / EN 50067 Annex E).
    // Escape-selected repertoires are deliberately not interpreted as UTF-8.
    constexpr std::array<char32_t, 128> extended{
        U'á', U'à', U'é', U'è', U'í', U'ì', U'ó', U'ò', U'ú', U'ù', U'Ñ', U'Ç', U'Ş', U'ß', U'¡', U'Ĳ',
        U'â', U'ä', U'ê', U'ë', U'î', U'ï', U'ô', U'ö', U'û', U'ü', U'ñ', U'ç', U'ş', U'ğ', U'ı', U'ĳ',
        U'ª', U'α', U'©', U'‰', U'Ğ', U'ě', U'ň', U'ő', U'π', U'€', U'£', U'$', U'←', U'↑', U'→', U'↓',
        U'º', U'¹', U'²', U'³', U'±', U'İ', U'ń', U'ű', U'µ', U'¿', U'÷', U'°', U'¼', U'½', U'¾', U'§',
        U'Á', U'À', U'É', U'È', U'Í', U'Ì', U'Ó', U'Ò', U'Ú', U'Ù', U'Ř', U'Č', U'Š', U'Ž', U'Ð', U'Ŀ',
        U'Â', U'Ä', U'Ê', U'Ë', U'Î', U'Ï', U'Ô', U'Ö', U'Û', U'Ü', U'ř', U'č', U'š', U'ž', U'đ', U'ŀ',
        U'Ã', U'Å', U'Æ', U'Œ', U'ŷ', U'Ý', U'Õ', U'Ø', U'Þ', U'Ŋ', U'Ŕ', U'Ć', U'Ś', U'Ź', U'Ŧ', U'ð',
        U'ã', U'å', U'æ', U'œ', U'ŵ', U'ý', U'õ', U'ø', U'þ', U'ŋ', U'ŕ', U'ć', U'ś', U'ź', U'ŧ', U' '
    };
    while (size > 0 && (data[size - 1] == ' ' || data[size - 1] == 0)) --size;
    std::string result;
    result.reserve(size);
    for (std::size_t i = 0; i < size; ++i) {
        const auto byte = data[i];
        if (byte == 0x0d) break;
        if (byte < 0x20 || byte == 0x7f) {
            result.push_back(' ');
        } else if (byte < 0x80) {
            // The four substitutions below differ from US ASCII in G0.
            const char32_t value = byte == 0x24 ? U'¤' : byte == 0x5e ? U'―'
                                  : byte == 0x60 ? U'‖' : byte == 0x7e ? U'¯'
                                  : static_cast<char32_t>(byte);
            appendUtf8(result, value);
        } else {
            appendUtf8(result, extended[byte - 0x80]);
        }
    }
    while (!result.empty() && result.back() == ' ') result.pop_back();
    return result;
}
}

std::uint16_t RdsGroupDecoder::syndrome(std::uint32_t word) {
    // Generator x^10+x^8+x^7+x^5+x^4+x^3+1, MSB first.
    for (int bit = 25; bit >= 10; --bit) {
        if (word & (std::uint32_t{1} << bit)) word ^= 0x5b9u << (bit - 10);
    }
    return static_cast<std::uint16_t>(word & 0x3ffu);
}

void RdsGroupDecoder::clearIdentity() {
    status_.ta.reset(); status_.clockUtc.reset(); status_.afKhz.clear();
    status_.networks.clear(); status_.localOffsetMinutes = 0; skipAmAf_ = false;
    status_.pi = 0;
    status_.pty = 0;
    status_.tp = false;
    status_.programService.clear();
    status_.radioText.clear();
    ps_.fill(' ');
    psRepeats_.fill(0);
    rt_.fill(' ');
    rtSegments_ = 0;
    rtFlag_ = -1;
    rtVersionB_ = false;
}

void RdsGroupDecoder::reset() {
    status_ = {};
    shift_ = 0;
    validBits_ = 0;
    nextBlock_ = 0;
    bitsToBoundary_ = 0;
    aligned_ = false;
    bitsSinceGroup_ = 0;
    group_.fill(0);
    clearIdentity();
}

void RdsGroupDecoder::restartSearch() {
    nextBlock_ = 0;
    bitsToBoundary_ = 0;
    aligned_ = false;
    // The failed boundary may itself be the start of another station/group.
    if (validBits_ >= 26 && syndrome(shift_) == kOffsets[0]) {
        group_[0] = static_cast<std::uint16_t>(shift_ >> 10);
        nextBlock_ = 1;
        bitsToBoundary_ = 26;
        aligned_ = true;
    }
}

void RdsGroupDecoder::pushBit(bool bit) {
    shift_ = ((shift_ << 1) | static_cast<std::uint32_t>(bit)) & kBlockMask;
    validBits_ = std::min(validBits_ + 1, 26u);
    bitsSinceGroup_ = std::min(bitsSinceGroup_ + 1, kLostSyncBits);
    if (status_.synced && bitsSinceGroup_ >= kLostSyncBits) {
        status_.synced = false;
        clearIdentity();
    }
    if (validBits_ < 26) return;
    if (nextBlock_ == 0 && !aligned_) {
        restartSearch();
        return;
    }
    if (--bitsToBoundary_ != 0) return;
    const bool versionB = (group_[1] & 0x0800u) != 0;
    const auto expected = nextBlock_ == 2 && versionB ? kOffsetCp : kOffsets[nextBlock_];
    const auto data = static_cast<std::uint16_t>(shift_ >> 10);
    if (syndrome(shift_) != expected || (nextBlock_ == 2 && versionB && data != group_[0])) {
        ++status_.badBlocks;
        restartSearch();
        return;
    }
    group_[nextBlock_++] = data;
    if (nextBlock_ == 4) {
        acceptGroup();
        nextBlock_ = 0;
        bitsToBoundary_ = 26;
    } else {
        bitsToBoundary_ = 26;
    }
}

void RdsGroupDecoder::acceptGroup() {
    if (!status_.synced || status_.pi != group_[0]) clearIdentity();
    status_.synced = true;
    status_.pi = group_[0];
    status_.pty = static_cast<std::uint8_t>((group_[1] >> 5) & 31u);
    status_.tp = (group_[1] & 0x0400u) != 0;
    ++status_.goodGroups;
    bitsSinceGroup_ = 0;
    switch (group_[1] >> 12) {
    case 0:
        status_.ta = (group_[1] & 0x10) != 0;
        if (!(group_[1] & 0x800)) {
            for (unsigned code : {unsigned(group_[2] >> 8), unsigned(group_[2] & 255)}) {
                if (skipAmAf_) { skipAmAf_ = false; continue; }
                if (code == 250) { skipAmAf_ = true; continue; }
                if (code >= 224 && code <= 249) { status_.afKhz.clear(); continue; }
                const unsigned khz = 87500 + code*100;
                auto& list = status_.afKhz;
                if (code && code <= 204 && list.size() < 25 && std::find(list.begin(),list.end(),khz)==list.end()) list.push_back(khz);
            }
        }
        acceptProgramService(); break;
    case 4: if (!(group_[1] & 0x800)) acceptClock(); break;
    case 14: acceptNetwork(); break;
    case 2: acceptRadioText(); break;
    default: break;
    }
}

void RdsGroupDecoder::acceptClock() {
    const int mjd = ((group_[1] & 3) << 15) | (group_[2] >> 1);
    const int hour = ((group_[2] & 1) << 4) | (group_[3] >> 12);
    const int minute = (group_[3] >> 6) & 63;
    const int halfHours = group_[3] & 31;
    if (mjd < 15079 || hour >= 24 || minute >= 60 || halfHours > 24) return;
    status_.clockUtc = std::int64_t(mjd - 40587)*86400 + hour*3600 + minute*60;
    status_.localOffsetMinutes = (group_[3] & 32 ? -30 : 30)*halfHours;
}
void RdsGroupDecoder::acceptNetwork() {
    const auto pi = group_[3];
    if (!pi || (!status_.networks.contains(pi) && status_.networks.size() >= 32)) return;
    auto& other = status_.networks[pi];
    other.tp = (group_[1] & 16) != 0;
    if (group_[1] & 0x800) { other.ta = (group_[1] & 8) != 0; return; }
    const unsigned variant = group_[1] & 15;
    if (variant < 4) {
        other.name[2*variant] = group_[2] >> 8;
        other.name[2*variant+1] = group_[2] & 255;
        other.segments |= 1u << variant;
        if (other.segments == 15) other.ps = text(other.name.data(),8);
    } else if (variant == 13) other.ta = (group_[2] & 1) != 0;
    else if (variant == 4) {
        for (unsigned code : {unsigned(group_[2] >> 8),unsigned(group_[2] & 255)}) {
            if (code >= 224 && code <= 249) other.afKhz.clear();
            const unsigned khz = 87500 + 100*code;
            if (code && code <= 204 && other.afKhz.size()<25 && std::find(other.afKhz.begin(),other.afKhz.end(),khz)==other.afKhz.end()) other.afKhz.push_back(khz);
        }
    }
}
void RdsGroupDecoder::acceptProgramService() {
    const unsigned segment = group_[1] & 3u;
    const std::uint8_t first = static_cast<std::uint8_t>(group_[3] >> 8);
    const std::uint8_t second = static_cast<std::uint8_t>(group_[3]);
    if (ps_[segment * 2] != first || ps_[segment * 2 + 1] != second) {
        // Once a segment was confirmed, a changed value starts a fresh label.
        // This prevents publishing a mix of old/new station names.
        if (psRepeats_[segment] >= 2) psRepeats_.fill(0);
        ps_[segment * 2] = first;
        ps_[segment * 2 + 1] = second;
        psRepeats_[segment] = 1;
    } else {
        psRepeats_[segment] = std::min(psRepeats_[segment] + 1, 2u);
    }
    if (std::all_of(psRepeats_.begin(), psRepeats_.end(), [](unsigned count) { return count >= 2; })) {
        status_.programService = text(ps_.data(), ps_.size());
    }
}

void RdsGroupDecoder::acceptRadioText() {
    const bool versionB = (group_[1] & 0x0800u) != 0;
    const int flag = (group_[1] >> 4) & 1u;
    if (flag != rtFlag_ || versionB != rtVersionB_) {
        rtFlag_ = flag;
        rtVersionB_ = versionB;
        rt_.fill(' ');
        rtSegments_ = 0;
        status_.radioText.clear();
    }
    const unsigned segment = group_[1] & 15u;
    const unsigned width = versionB ? 2u : 4u;
    const unsigned position = segment * width;
    std::array<std::uint8_t, 4> incoming{
        static_cast<std::uint8_t>(group_[2] >> 8), static_cast<std::uint8_t>(group_[2]),
        static_cast<std::uint8_t>(group_[3] >> 8), static_cast<std::uint8_t>(group_[3])};
    const auto begin = incoming.begin() + (versionB ? 2 : 0);
    if ((rtSegments_ & (1u << segment)) != 0 &&
        !std::equal(begin, incoming.end(), rt_.begin() + position)) {
        // Some transmitters change text without toggling A/B. Never reuse the
        // remainder of the old message when that happens.
        rt_.fill(' ');
        rtSegments_ = 0;
        status_.radioText.clear();
    }
    std::copy(begin, incoming.end(), rt_.begin() + position);
    rtSegments_ |= static_cast<std::uint16_t>(1u << segment);
    unsigned contiguous = 0;
    while (contiguous < 16 && (rtSegments_ & (1u << contiguous)) != 0) ++contiguous;
    const unsigned available = contiguous * width;
    const auto end = std::find(rt_.begin(), rt_.begin() + available, 0x0d);
    if (end != rt_.begin() + available || contiguous == 16) {
        status_.radioText = text(rt_.data(), static_cast<std::size_t>(end - rt_.begin()));
    }
}

} // namespace sdrx
