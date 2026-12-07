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
bool validParity(std::span<const std::uint8_t> frame) {
    unsigned remainder = 0;
    for (auto byte : frame) {
        remainder ^= unsigned(byte) << 16;
        for (int b = 0; b < 8; ++b) remainder = ((remainder << 1) ^ (remainder & 0x800000 ? 0xfff409 : 0)) & 0xffffff;
    }
    return remainder == 0;
}
}
std::optional<Message> AircraftReceiver::decode(std::span<const std::uint8_t> f, double seconds) {
    if (f.size() != 14 || field(f,0,5) != 17 || !validParity(f)) return {};
    unsigned address = field(f,8,24), type = field(f,32,5);
    char hex[8]; std::snprintf(hex,sizeof(hex),"%06X",address);
    Message m; m.station = hex; m.text = std::string("ICAO ") + hex;
    if (!planes_.contains(address) && planes_.size() >= 256) {
        auto oldest = std::min_element(planes_.begin(), planes_.end(), [](const auto& a, const auto& b) {
            return a.second.last < b.second.last;
        });
        planes_.erase(oldest);
    }
    auto& plane = planes_[address];
    if (seconds < plane.last || seconds - plane.last > 900) plane = Airframe{};
    plane.last = seconds;
    if (seconds - plane.altitudeAt > 60) plane.traffic.altitudeFt.reset();
    if (seconds - plane.motionAt > 60) {
        plane.traffic.speedKt.reset(); plane.traffic.course.reset(); plane.traffic.climbFpm.reset();
    }
    if (type >= 1 && type <= 4) {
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
    while (pos+240 <= envelope_.size()) {
        const float* p = envelope_.data()+pos;
        float pulse = std::min({p[0],p[2],p[7],p[9]});
        float quiet = (p[1]+p[3]+p[4]+p[5]+p[6]+p[8]+p[10]+p[11]+p[12]+p[13]+p[14]+p[15])/12;
        if (pulse > quiet*2+1e-12f) {
            std::array<std::uint8_t,14> frame{};
            for (unsigned i=0;i<112;++i) frame[i/8] |= (p[16+2*i]>p[17+2*i]) << (7-i%8);
            if (auto message=decode(frame,(consumed_+pos)/2e6)) { report(std::move(*message)); pos+=240; continue; }
        }
        ++pos;
    }
    envelope_.erase(envelope_.begin(),envelope_.begin()+pos); consumed_+=pos;
}
} // namespace sdrx::radio
