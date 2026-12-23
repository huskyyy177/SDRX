#pragma once
#include "core/SampleEvents.h"
#include <cstddef>
#include <algorithm>
#include <span>
#include <string_view>
#include <vector>

namespace sdrx {
// offset is relative to this physical segment, sessionFrame counts only
// written frames across all segments. rf.sourceIndex includes known RF losses.
struct RecordingEvent {
    std::uint64_t offset=0, sessionFrame=0;
    RfBlockState rf{};
    std::uint64_t writerDropped=0;
};
using RecordingTimeline=std::vector<RecordingEvent>;
inline constexpr std::size_t maxRecordingEvents=2048;
std::string captureIsoUtc(std::int64_t ns);
std::string encodeTimeline(std::span<const RecordingEvent> events);
bool decodeTimeline(std::string_view json, RecordingTimeline& events, std::uint64_t first, std::uint64_t frames);
std::optional<RfBlockState> rfAt(std::span<const RecordingEvent> events, std::uint64_t offset, double rate);
RfBlockState advanceRf(RfBlockState state,std::uint64_t frames,double rate);
std::size_t beforeNextEvent(std::span<const RecordingEvent> events,std::uint64_t offset,std::size_t count);
struct PlaybackEvents {
    // Legacy SDRX captures have a single block anchor but no event list.
    // No original source index or gap length can be inferred from it.
    std::optional<RfBlockState> legacy;
    SampleGap gap;
    std::optional<RfBlockState> state;
    std::size_t prepare(std::span<const RecordingEvent> events,std::uint64_t total,std::uint64_t remaining,
                        std::size_t count,double rate,bool loop) {
        const bool wraps=loop && !remaining;
        const auto position=wraps ? 0 : total-remaining;
        state=rfAt(events,position,rate);
        if (!state && legacy) state=advanceRf(*legacy,position,rate);
        gap=state ? state->gap : SampleGap{};
        if (wraps) gap.add(Gap::Playback,0);
        if (events.empty()) return count; // readBlock separately limits plain-file loop reads.
        if (position==total) return count;
        return beforeNextEvent(events,position,std::min<std::uint64_t>(count,total-position));
    }
};
} // namespace sdrx
