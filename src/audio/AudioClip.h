#pragma once

#include "analysis/AudioStream.h"
#include <filesystem>
#include <vector>

namespace sdrx {

// Save a bounded, contiguous stereo history selection. Run on a file worker,
// never on a receiver or analysis thread. Both formats use the same PCM16.
std::vector<std::uint8_t> encodeAudioClip(std::span<const audio::Stereo> samples, unsigned rate, bool flac,
                                          unsigned inputRate=48000);

// Transcode from the finished PCM file, without loading a long capture into
// memory. Only the caller may delete the source, after a successful conversion.
void encodeAudioFileFlac(const std::filesystem::path& wav, const std::filesystem::path& dest, std::uint64_t frames);

} // namespace sdrx
