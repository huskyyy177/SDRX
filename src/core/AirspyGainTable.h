#pragma once

// Airspy R2/Mini preset calibration data from libairspy (airspyone_host).
// See licenses/libairspy.txt for the redistribution notice.
#include "core/AirspySettings.h"

namespace sdrx {
struct AirspyGainStages { int lna; int mix; int vga; };

namespace airspy_gain_detail {
// In increasing order of the user-facing gain index. Stage units are driver steps.
inline constexpr AirspyGainStages linearity[] = {
    { 0,  0,  4}, { 0,  0,  5}, { 0,  1,  6}, { 0,  1,  7},
    { 0,  1,  8}, { 0,  1,  9}, { 0,  2, 10}, { 1,  2, 10},
    { 3,  0, 10}, { 5,  0, 10}, { 6,  1, 10}, { 8,  0, 10},
    { 9,  0, 10}, { 8,  5, 10}, { 9,  6, 10}, { 9,  6, 11},
    {10,  7, 11}, {12,  8, 11}, {13,  9, 11}, {14, 11, 11},
    {14, 12, 12}, {14, 12, 13},
};

inline constexpr AirspyGainStages sensitivity[] = {
    { 0,  0,  4}, { 1,  0,  4}, { 2,  0,  4}, { 3,  0,  4},
    { 5,  1,  4}, { 6,  2,  4}, { 7,  2,  4}, { 8,  3,  4},
    { 9,  4,  4}, { 9,  4,  5}, {12,  4,  5}, {12,  7,  5},
    {13,  8,  5}, {14,  9,  5}, {14,  9,  6}, {14, 10,  7},
    {14, 10,  8}, {14, 11,  9}, {14, 12, 10}, {14, 12, 11},
    {14, 12, 12}, {14, 12, 13},
};
static_assert(sizeof(linearity) / sizeof(*linearity) == kAirspyMaxGainIndex + 1);
static_assert(sizeof(sensitivity) / sizeof(*sensitivity) == kAirspyMaxGainIndex + 1);
} // namespace airspy_gain_detail

inline constexpr AirspyGainStages airspyGainStages(AirspyGainMode mode, int index) {
    return mode == AirspyGainMode::Linearity ? airspy_gain_detail::linearity[index]
                                             : airspy_gain_detail::sensitivity[index];
}
} // namespace sdrx
