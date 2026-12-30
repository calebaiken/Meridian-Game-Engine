#pragma once
#include <array>

namespace meridian {
inline constexpr int minLensSamples = 2, maxLensSamples = 64, defaultLensSamples = 8;
inline constexpr double minApertureMm = 0, maxApertureMm = 250, minFocusMeters = .05, maxFocusMeters = 3500;

struct Lens {
    int samples = defaultLensSamples;
    double apertureMm = 0;  // Entrance pupil diameter. Zero gives the original sharp view.
    double focusMeters = 5; // Axial distance from the unshifted camera.
};
struct LensSample {
    double x = 0, y = 0;           // Eye offset in meters along camera right and up.
    double shiftX = 0, shiftY = 0; // Add to row-vector LH perspective _31 and _32.
};
struct LensPattern {
    std::array<LensSample, maxLensSamples> taps{};
    int count = 1;
};

// Use the first count entries with equal weights. Keep the original camera axes
// and use the unshifted perspective _11 and _22 as scaleX and scaleY.
[[nodiscard]] LensPattern sampleLens(Lens, double scaleX, double scaleY, int shutterIndex = 0,
                                     int shutterCount = 1);
// Continuous circular pupil diameter in image pixels, assuming square pixels.
[[nodiscard]] double blurDiameter(Lens, double depthMeters, double scaleY, int height);
} // namespace meridian
