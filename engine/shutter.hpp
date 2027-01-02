#pragma once
#include "engine/lens.hpp"
#include <array>
#include <vector>

namespace meridian {
struct Scene;
inline constexpr int maxExposureViews = 256;

struct Shutter {
    int samples = 1;
    double degrees = 180;
    int lensSamples = defaultLensSamples;
    int spatialSamples = 1; // Coverage taps per internal pixel and pupil.
};

struct Exposure {
    std::array<double, 32> times{}; // Absolute seconds. Use the first count entries with equal weight.
    int count = 1;
    int lensSamples = defaultLensSamples; // Per perspective instant with a nonzero pupil.
    int spatialSamples = 1;
};

// Construct once per validated shot, after applying camera overrides. The
// plan owns its cut times. Rebuild after editing the timeline, camera or visible tracks.
class ShutterPlan {
  public:
    ShutterPlan() = default; // The single instant at zero.
    ShutterPlan(const Scene&, int fps, Shutter);
    [[nodiscard]] Exposure at(double seconds) const;

  private:
    std::vector<float> cuts_; // Preserve authored timestamps exactly. Look up with a double clock.
    double duration_ = 0, halfWidth_ = 0;
    int samples_ = 1, lensSamples_ = defaultLensSamples, spatialSamples_ = 1;
};
} // namespace meridian
