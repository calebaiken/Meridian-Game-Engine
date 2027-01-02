#pragma once
#include <cstdint>
#include <filesystem>

struct IMFByteStream;

namespace meridian::detail {
inline constexpr uint32_t aacPrerollPairs = 1024;

// In decoded stereo pairs at 48 kHz. Zero length means leave timing to MF.
struct AacPresentation {
    int64_t preroll = 0, frames = 0;
};
AacPresentation aacPresentation(IMFByteStream* source);

// Windows MF output only. Call after releasing the writer, before publishing
// its private temporary file. mixedPairs excludes the 1024 leading pairs.
// On any failure discard the temporary file without publishing it.
void trimAacPreroll(const std::filesystem::path& ownedTemporary, int64_t mixedPairs);
} // namespace meridian::detail
