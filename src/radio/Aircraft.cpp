#include "radio/Aircraft.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace sdrx::radio {
namespace {
int zones(double lat) {
    if (std::abs(lat) > 87) return 1;
    if (std::abs(lat) == 87) return 2;
    double c = std::cos(lat*kPi/180);
    return std::clamp(int(std::floor(kTwoPi/std::acos(1-(1-std::cos(kPi/30))/(c*c)))), 1, 59);
}
int modulo(int x, int n) { return (x%n+n)%n; }
unsigned parityOverlay(std::span<const std::uint8_t> frame) {
    unsigned remainder = 0;
    for (auto byte : frame.first(frame.size()-3)) {
        remainder ^= unsigned(byte) << 16;
        for (int b = 0; b < 8; ++b) remainder = ((remainder << 1) ^ (remainder & 0x800000 ? 0xfff409 : 0)) & 0xffffff;
    }
    return remainder ^ field(frame,unsigned(frame.size()*8-24),24);
}
std::optional<double> surfaceSpeed(unsigned code) {
    if (code==1) return 0.;
    if (code>=2 && code<=8) return (code-1)*.125;
    if (code>=9 && code<=12) return 1.+(code-9)*.25;
    if (code>=13 && code<=38) return 2.+(code-13)*.5;
    if (code>=39 && code<=93) return 15.+(code-39);
    if (code>=94 && code<=108) return 70.+(code-94)*2;
    if (code>=109 && code<=123) return 100.+(code-109)*5;
    return {}; // unknown, reserved or reported as a lower bound
}
}
std::optional<Message> AircraftReceiver::decode(std::span<const std::uint8_t> f, double seconds) {
    if ((f.size()!=7 && f.size()!=14) || !std::isfinite(seconds)) return {};
    const unsigned df=field(f,0,5);
    if ((df>=16)!=(f.size()==14)) return {};
    const auto syndrome=parityOverlay(f);
    const bool squitter=df==17 || (df==18 && field(f,5,3)==0);
    const bool allCall=df==11, reply=df==4 || df==5 || df==20 || df==21;
    if (!(squitter || allCall || reply)) return {};
    if ((squitter && syndrome) || (allCall && syndrome>79)) { ++rejected_;return {}; }
    const auto address=reply ? syndrome : field(f,8,24);
    // Address/parity replies carry no independent ICAO identifier. Accept
    // only an address learned recently from a checked all-call or squitter.
    if (reply) {
        const auto it=planes_.find(address);
        if (it==planes_.end() || seconds<it->second.last || seconds-it->second.last>60) {
            ++rejected_;return {};
        }
    }
    const auto type=field(f,32,5);
    char hex[8]; std::snprintf(hex,sizeof(hex),"%06X",address);
    Message m; m.raw.assign(f.begin(),f.end()); m.station = hex; m.text = std::string("ICAO ") + hex;
    if (!planes_.contains(address) && planes_.size() >= 256) {
        auto oldest = std::min_element(planes_.begin(), planes_.end(), [](const auto& a, const auto& b) {
            return a.second.last < b.second.last;
        });
        planes_.erase(oldest);
    }
    auto& plane = planes_[address];
    if (seconds < plane.last || seconds - plane.last > 900) plane = Airframe{};
    if (!reply) plane.last = seconds;
    if (seconds - plane.altitudeAt > 60) plane.traffic.altitudeFt.reset();
    if (seconds - plane.motionAt > 60) {
        plane.traffic.speedKt.reset(); plane.traffic.course.reset(); plane.traffic.climbFpm.reset();
    }
    if (allCall || reply) {
        m.text+=" · DF"+std::to_string(df);
        if (df==4 || df==20) {
            const auto ac=field(f,19,13);
            if (!(ac&0x40) && (ac&0x10)) {
                const auto feet=25*int(((ac&0x1f80)>>2)|((ac&0x20)>>1)|(ac&15))-1000;
                plane.traffic.altitudeFt=feet;plane.altitudeAt=seconds;
                m.text+=" · "+std::to_string(feet)+" ft";
            }
        } else if (df==5 || df==21) {
            m.text+=" · squawk ";
            for (int p:{20,26,19,27})
                m.text+=char('0'+field(f,p,1)+2*field(f,p+2,1)+4*field(f,p+4,1));
        }
    } else if (type>=5 && type<=8) {
        m.text+=" · surface";
        plane.traffic.altitudeFt.reset();plane.traffic.climbFpm.reset();
        plane.traffic.speedKt=surfaceSpeed(field(f,37,7));
        plane.traffic.course=field(f,44,1) ? std::optional<double>(field(f,45,7)*360./128) : std::nullopt;
        plane.motionAt=seconds;
        auto& pair=plane.surface;
        const int odd=int(field(f,53,1));
        pair[odd]={field(f,54,17)/131072.,field(f,71,17)/131072.,seconds};
        if (reference_ && pair[0].seconds>=0 && pair[1].seconds>=0 &&
            std::abs(pair[0].seconds-pair[1].seconds)<=25) {
            const auto [refLat,refLon]=*reference_;
            const int j=int(std::floor(59*pair[0].lat-60*pair[1].lat+.5));
            double lat[2]{};
            for (int i=0;i<2;++i) {
                lat[i]=(modulo(j,60-i)+pair[i].lat)*90./(60-i);
                if (std::abs(lat[i]-90-refLat)<std::abs(lat[i]-refLat)) lat[i]-=90;
            }
            const int nl=zones(lat[odd]);
            if (nl==zones(lat[1-odd]) && std::abs(lat[odd]-refLat)<45) {
                const int k=int(std::floor(pair[0].lon*(nl-1)-pair[1].lon*nl+.5)),n=std::max(1,nl-odd);
                const auto partial=(modulo(k,n)+pair[odd].lon)*90./n;
                const auto lon=partial+90*std::round((refLon-partial)/90);
                if (std::abs(lon-refLon)<45) {
                    m.latitude=lat[odd];m.longitude=std::remainder(lon,360.);
                    m.text+=" · "+std::to_string(*m.latitude)+", "+std::to_string(*m.longitude);
                }
            }
        }
    } else if (type >= 1 && type <= 4) {
        std::string flight;
        for (int i = 0; i < 8; ++i) {
            unsigned c = field(f,40+i*6,6);
            flight += c >= 1 && c <= 26 ? char('A'+c-1) : c >= 48 && c <= 57 ? char(c) : ' ';
        }
        flight.erase(flight.find_last_not_of(' ') + 1);
        plane.traffic.call = flight;
        m.text += " · " + flight;
    } else if (type == 19) {
        unsigned subtype = field(f,37,3), ew = field(f,46,10), ns = field(f,57,10);
        if ((subtype == 1 || subtype == 2) && ew && ns) {
            double east = (int(ew)-1)*(field(f,45,1)?-1:1), north = (int(ns)-1)*(field(f,56,1)?-1:1);
            int speed = int(std::lround(std::hypot(east,north)*(subtype==2?4:1)));
            plane.traffic.speedKt = speed;
            plane.traffic.course = speed ? std::optional<double>(std::fmod(std::atan2(east,north)*180/kPi + 360.,360.)) : std::nullopt;
            const unsigned climb = field(f,69,9);
            plane.traffic.climbFpm = climb ? std::optional<double>((int(climb)-1)*64*(field(f,68,1) ? -1 : 1)) : std::nullopt;
            plane.motionAt = seconds;
            m.text += " · " + std::to_string(speed) + " kt · " + std::to_string(modulo(int(std::lround(std::atan2(east,north)*180/kPi)),360)) + "°";
        }
    } else if ((type >= 9 && type <= 18) || (type >= 20 && type <= 22)) {
        unsigned alt = field(f,40,12);
        if (type >= 20) {
            plane.traffic.altitudeFt = alt / .3048;
            m.text += " · " + std::to_string(alt) + " m GNSS";
            plane.altitudeAt = seconds;
        } else if (alt & 16) {
            int feet = 25*int(((alt&0xfe0)>>1)|(alt&15))-1000;
            plane.traffic.altitudeFt = feet; plane.altitudeAt = seconds;
            m.text += " · " + std::to_string(feet) + " ft";
        }
        auto& pair = plane.fixes;
        int odd = int(field(f,53,1));
        pair[odd] = {field(f,54,17)/131072.,field(f,71,17)/131072.,seconds};
        if (std::abs(pair[0].seconds-pair[1].seconds) <= 10) {
            int j = int(std::floor(59*pair[0].lat-60*pair[1].lat+.5));
            double lat[2]{};
            for (int i=0;i<2;++i) {
                lat[i] = (modulo(j,60-i)+pair[i].lat)*360/(60-i);
                if (lat[i]>=270) lat[i]-=360;
            }
            int nl = zones(lat[odd]);
            if (std::abs(lat[0])<=90 && std::abs(lat[1])<=90 && nl==zones(lat[1-odd])) {
                int k = int(std::floor(pair[0].lon*(nl-1)-pair[1].lon*nl+.5)), n = std::max(1,nl-odd);
                double lon = (modulo(k,n)+pair[odd].lon)*360/n;
                m.latitude=lat[odd]; m.longitude=lon>=180 ? lon-360 : lon;
                m.text += " · " + std::to_string(*m.latitude) + ", " + std::to_string(*m.longitude);
            }
        }
    } else m.text += " · TC " + std::to_string(type);
    m.traffic = plane.traffic;
    return m;
}
void AircraftReceiver::feed(std::span<const cf32> iq, double rate, const Report& report) {
    if (rate < 2e6) return;
    // Integrate the envelope in half-microsecond bins. Carry the fractional bin
    // and the undecided tail across callbacks (including noninteger input rates).
    double step = 2e6/rate;
    for (auto s : iq) {
        double p = std::norm(s), remaining = 1-fraction_;
        if (step + 1e-12 >= remaining) {
            envelope_.push_back(float(energy_+p*remaining));
            fraction_=std::max(0.,step-remaining); energy_=p*fraction_;
        } else { energy_+=p*step; fraction_+=step; }
    }
    std::size_t pos = 0;
    while (pos+128 <= envelope_.size()) {
        const float* p = envelope_.data()+pos;
        float pulse = std::min({p[0],p[2],p[7],p[9]});
        float quiet = (p[1]+p[3]+p[4]+p[5]+p[6]+p[8]+p[10]+p[11]+p[12]+p[13]+p[14]+p[15])/12;
        if (pulse > quiet*2+1e-12f) {
            std::array<std::uint8_t,14> frame{};
            const unsigned bits=p[16]>p[17] ? 112 : 56;
            const unsigned length=16+2*bits;
            if (pos+length>envelope_.size()) break;
            // A preamble followed by consistently opposed half-bit energies
            // is stronger evidence for pulse-position modulation than crest
            // factor alone. Keep this count independent of frame acceptance.
            unsigned opposed=0;
            for (unsigned i=0;i<bits;++i) {
                const float a=p[16+2*i],b=p[17+2*i];
                frame[i/8] |= (a>b) << (7-i%8);
                opposed+=std::max(a,b)>std::max({3*quiet,.15f*pulse,3*std::min(a,b)});
            }
            if (4*opposed>=3*bits) ++pulseTrains_;
            if (auto message=decode(std::span(frame).first(bits/8),(consumed_+pos)/2e6)) {
                report(std::move(*message)); pos+=length; continue;
            }
        }
        ++pos;
    }
    envelope_.erase(envelope_.begin(),envelope_.begin()+pos); consumed_+=pos;
}
} // namespace sdrx::radio
