#include "radio/Navtex.h"
#include <bit>
#include <algorithm>
#include <string_view>

namespace sdrx::radio {
namespace {
// CCIR 476, written in transmission order (first element of a word in bit 6).
constexpr std::array<int,26> codes{113,39,92,101,53,108,86,75,89,116,60,83,78,77,71,90,58,85,105,23,57,30,114,46,106,99};
constexpr std::string_view figures="-?:\x05" "3!&$8\a().,9014'57=2/6+";
static_assert(figures.size()==codes.size());
}
std::optional<std::string> NavtexFramer::bit(bool mark) {
    history_=((history_<<1)|mark)&0x3fff;
    constexpr unsigned phasing=(0x33<<7)|0x78;
    if (history_==phasing || history_==(phasing^0x3fff)) {
        locked_=true; inverted_=history_!=phasing; bits_=stored_=oldest_=errors_=0;
        figures_=false;direct_=true;text_.clear();return {};
    }
    if (!locked_ || ++bits_!=7) return {};
    bits_=0;
    const unsigned code=(history_&127) ^ (inverted_?127:0);
    const int valid=std::popcount(code)==4 ? int(code) : -1;
    direct_=!direct_;
    if (!direct_) {
        pending_[(oldest_+stored_)%3]=valid;
        if (stored_<3) ++stored_;
        return {};
    }
    if (stored_<3) return {};
    const int first=pending_[oldest_]; oldest_=(oldest_+1)%3; --stored_;
    // Two different legal words are ambiguous. Either copy may repair an erasure.
    const int value=first==valid || valid<0 ? first : first<0 ? valid : -1;
    if (value<0 && ++errors_>7) {locked_=false;text_.clear();return {};}
    if (value>=0) errors_=0;
    if (value==0x36) {figures_=true;return {};}
    if (value==0x2d) {figures_=false;return {};}
    char decoded='?';
    if (value==0x0f || value==0x1b) decoded='\n';
    else if (value==0x1d) decoded=' ';
    else if (value>=0) {
        auto it=std::find(codes.begin(),codes.end(),value);
        if (it==codes.end()) return {};
        auto index=it-codes.begin(); decoded=figures_ ? figures[index] : char('A'+index);
        if (decoded<32) return {};
    }
    if (decoded!='\n' || text_.empty() || text_.back()!='\n') text_+=decoded;
    if (!text_.starts_with("ZCZC")) {
        if (text_.size()>4) text_.erase(0,text_.size()-4);
        return {};
    }
    if (text_.size()>8192) {text_.clear();return {};}
    if (!text_.ends_with("\nNNNN")) return {};
    auto result=std::move(text_); text_.clear();return result;
}
}
