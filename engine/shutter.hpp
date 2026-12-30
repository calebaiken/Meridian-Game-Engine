#pragma once
#include <array>
#include <vector>

namespace meridian {
struct Scene;

struct Shutter {
    int samples = 1;
    double degrees = 180;
};

struct Exposure {
    std::array<double, 32> times{}; // Absolute seconds. Use the first count entries with equal weight.
    int count = 1;
};

// Construct once per validated shot, after applying camera overrides. The
// plan owns its cut times. Rebuild when the timeline or visible tracks change.
class ShutterPlan {
  public:
    ShutterPlan() = default; // The single instant at zero.
    ShutterPlan(const Scene&, int fps, Shutter);
    [[nodiscard]] Exposure at(double seconds) const;

  private:
    std::vector<float> cuts_; // Preserve authored timestamps exactly. Look up with a double clock.
    double duration_ = 0, halfWidth_ = 0;
    int samples_ = 1;
};
} // namespace meridian
