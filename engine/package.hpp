#pragma once
#include "engine/playback.hpp"
#include <cstddef>
#include <cstdint>
#include <string>

namespace meridian {
struct ProjectReport {
    uint64_t bytes = 0, assetBytes = 0;
    std::size_t assets = 0, references = 0;
};

// The source must have resolved local paths. The host supplies its trusted
// player executable. The destination must be absent under an existing parent.
// Returns only after the whole project directory has been published.
[[nodiscard]] ProjectReport packageProject(const Scene& source, const std::string& player,
                                           const std::string& output, PlaybackMode mode);
} // namespace meridian
