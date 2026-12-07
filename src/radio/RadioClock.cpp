#include "radio/RadioClock.h"
#include <QDateTime>
#include <QTimeZone>
#include <algorithm>
#include <cmath>

namespace sdrx::radio {
namespace {
// Decimal fields in the radio formats start at either end of the word. Reject
// illegal BCD digits as well as dates outside the calendar.
int bcd(const std::deque<int>& bits, std::initializer_list<int> fromUnits) {
    int digit=0, value=0, weight=1, mask=1;
    for (int pos : fromUnits) {
        if (bits[pos]&1) digit+=mask;
        if (mask==8) {
            if (digit>9) return -1;
            value+=weight*digit; digit=0; weight*=10; mask=1;
        } else mask*=2;
    }
    return value+weight*digit;
}
int parity(const std::deque<int>& s, int first, int last) {
    int result=0;
    for (int i=first;i<=last;++i) result^=s[i]&1;
    return result;
}
}
std::optional<Message> RadioClock::decode() const {
    const auto& s=symbols_;
    if (s.size()!=60) return {};
    QDate date;
    int hour=0, minute=0, offset=0;
    QString stationName;
    if (station_==ClockStation::Dcf77 || station_==ClockStation::Tdf) {
        if (std::any_of(s.begin(),s.end()-1,[](int bit){return bit>1;})) return {};
        if (s[59]!=2 || s[20]!=1 || s[17]==s[18] || parity(s,21,28) || parity(s,29,35) || parity(s,36,58)) return {};
        minute=bcd(s,{21,22,23,24,25,26,27}); hour=bcd(s,{29,30,31,32,33,34});
        const int year=bcd(s,{50,51,52,53,54,55,56,57});
        if (year<0) return {};
        date=QDate(2000+year,bcd(s,{45,46,47,48,49}),bcd(s,{36,37,38,39,40,41}));
        if (date.dayOfWeek()!=bcd(s,{42,43,44})) return {};
        offset=s[17] ? 7200 : 3600;
        stationName=station_==ClockStation::Dcf77 ? "DCF77" : "TDF / ALS162";
    } else if (station_==ClockStation::Msf) {
        if (s[0]!=4) return {};
        for (int i=1;i<60;++i) if (s[i]>3) return {};
        // The minute signature in track A and four independent odd parity bits in B.
        for (int i=52;i<60;++i) if ((s[i]&1)!=int(i>52 && i<59)) return {};
        for (const auto& field : {std::array{17,24,54}, {25,35,55}, {36,38,56}, {39,51,57}})
            if ((parity(s,field[0],field[1]) ^ (s[field[2]]>>1))!=1) return {};
        int year=bcd(s,{24,23,22,21,20,19,18,17});
        if (year<0) return {};
        date=QDate(2000+year,bcd(s,{29,28,27,26,25}),bcd(s,{35,34,33,32,31,30}));
        if (date.dayOfWeek()%7!=bcd(s,{38,37,36})) return {};
        hour=bcd(s,{44,43,42,41,40,39}); minute=bcd(s,{51,50,49,48,47,46,45});
        offset=(s[58]&2) ? 3600 : 0; stationName="MSF";
    } else {
        for (int i=0;i<60;++i) if ((s[i]==2)!=(i==0 || i%10==9)) return {};
        minute=bcd(s,{8,7,6,5,3,2,1}); hour=bcd(s,{18,17,16,15,13,12});
        int ordinal=bcd(s,{33,32,31,30,28,27,26,25,23,22});
        bool japan=station_==ClockStation::Jjy;
        if (japan && (minute==15 || minute==45 || parity(s,12,18)!=s[36] || parity(s,1,8)!=s[37])) return {};
        int year=japan ? bcd(s,{48,47,46,45,44,43,42,41}) : bcd(s,{53,52,51,50,48,47,46,45});
        if (year<0) return {};
        date=QDate(2000+year,1,1);
        if (ordinal<1 || ordinal>date.daysInYear()) return {};
        date=date.addDays(ordinal-1);
        if (japan && bcd(s,{52,51,50})!=date.dayOfWeek()%7) return {};
        stationName=japan ? "JJY" : "WWVB"; offset=japan ? 9*3600 : 0;
    }
    QTime local(hour,minute);
    if (!date.isValid() || !local.isValid()) return {};
    const auto utc=QDateTime(date,local,QTimeZone::fromSecondsAheadOfUtc(offset)).toUTC();
    return Message{(stationName+"  "+utc.toString("yyyy-MM-dd HH:mm 'UTC'")).toStdString()};
}
void RadioClock::pushSymbol(int symbol, const Report& report) {
    if (symbol<0) {symbols_.clear();return;}
    symbols_.push_back(symbol);
    if (symbols_.size()>60) symbols_.pop_front();
    if (auto minute=decode()) report(std::move(*minute));
}
void RadioClock::tick(double signal, const Report& report) {
    bool on;
    int level;
    if (station_==ClockStation::Tdf) {
        // A phase ramp of one radian in 25 ms gives about 6.37 Hz. Tracking
        // the unmodulated carrier also tolerates small tuning offsets.
        if (!initialized_) carrier_=signal;
        carrier_+=.002*(signal-carrier_);
        const double deviation=signal-carrier_;
        level=deviation>3 ? 1 : deviation < -3 ? -1 : 0;
        on=level==1;
    } else {
        if (!initialized_) high_=low_=signal;
        high_=std::max(signal,high_+.001*(signal-high_));
        low_=std::min(signal,low_+.001*(signal-low_));
        const bool positive=station_==ClockStation::Jjy;
        const double threshold=low_+(high_-low_)*((active_==positive) ? .40 : .60);
        on=high_-low_>std::max(1e-6,.12*high_) && (positive ? signal>threshold : signal<threshold);
        level=on;
    }
    initialized_=true;
    if (on && !active_ && elapsed_>155) {
        if (elapsed_>=376 && elapsed_<=424 && (station_==ClockStation::Dcf77 || station_==ClockStation::Tdf)) pushSymbol(2,report);
        else if (elapsed_<184 || elapsed_>216) symbols_.clear();
        elapsed_=0;
    }
    active_=on;
    if (elapsed_<ticksPerSecond) slot_[elapsed_]=level;
    if (elapsed_==180) {
        int symbol=-1;
        if (station_==ClockStation::Tdf) {
            if (slot_[2]==1 && slot_[12]==-1) {
                if (slot_[22]==0 && slot_[32]==0) symbol=0;
                if (slot_[22]==1 && slot_[32]==-1) symbol=1;
            }
        } else if (station_==ClockStation::Msf) {
            if (slot_[10] && !slot_[110]) {
                if (slot_[70] && slot_[90]) symbol=4;
                else if (!slot_[70]) symbol=slot_[30]+2*slot_[50];
            }
        } else {
            const auto end=std::find(slot_.begin(),slot_.begin()+180,0);
            const int duration=int(end-slot_.begin());
            if (station_==ClockStation::Dcf77) {
                if (std::abs(duration-20)<=6) symbol=0;
                if (std::abs(duration-40)<=6) symbol=1;
            } else {
                const bool jjy=station_==ClockStation::Jjy;
                if (std::abs(duration-40)<=10) symbol=jjy?2:0;
                if (std::abs(duration-100)<=10) symbol=1;
                if (std::abs(duration-160)<=10) symbol=jjy?0:2;
            }
        }
        pushSymbol(symbol,report);
    }
    if (elapsed_<10000) ++elapsed_;
}
void RadioClock::feed(std::span<const cf32> iq,const Report& report) {
    for (auto z:iq) {
        if (station_==ClockStation::Tdf) {
            sum_+=std::arg(z*std::conj(previous_))*rate_/kTwoPi;
            previous_=z;
        } else sum_+=std::abs(z);
        ++count_; phase_+=ticksPerSecond;
        if (phase_>=rate_) {phase_-=rate_;tick(sum_/count_,report);sum_=0;count_=0;}
    }
}
}
