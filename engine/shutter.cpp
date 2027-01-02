#include "engine/shutter.hpp"
#include "engine/subpixel.hpp"
#include "engine/camera.hpp"
#include "engine/pose_lookup.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace meridian {
ShutterPlan::ShutterPlan(const Scene& scene, int fps, Shutter shutter)
    : duration_(scene.duration), samples_(shutter.samples), lensSamples_(shutter.lensSamples),
      spatialSamples_(shutter.spatialSamples) {
    if (fps < 1 || fps > 240)
        throw std::invalid_argument("Shutter frame rate must be 1 to 240 fps");
    if (samples_ < 1 || samples_ > 32)
        throw std::invalid_argument("Shutter samples must be 1 to 32");
    if (lensSamples_ < minLensSamples || lensSamples_ > maxLensSamples)
        throw std::invalid_argument("Lens samples must be 2 to 64");
    if (!validSubpixelCount(spatialSamples_))
        throw std::invalid_argument("Spatial samples must be 1, 4, 8 or 16");
    if (!(shutter.degrees >= 0 && shutter.degrees <= 360))
        throw std::invalid_argument("Shutter angle must be 0 to 360 degrees");
    if (!(duration_ >= .25 && duration_ <= 3600))
        throw std::invalid_argument("Shutter duration must be 0.25 to 3600 seconds");
    if (samples_ > 1)
        halfWidth_ = shutter.degrees / (720. * fps);
    // Preflight the whole shot. A collapsed shutter still samples the pupil
    // once at the requested time. Sharp or orthographic times need one view.
    const int times = halfWidth_ == 0 ? 1 : samples_;
    const int views = times * spatialSamples_;
    if (views > maxExposureViews || (views * lensSamples_ > maxExposureViews && hasAperture(scene)))
        throw std::invalid_argument("Shutter, spatial and lens samples exceed the 256-view exposure limit");

    // Before a track's first key the sampler already holds its first pose.
    // A cut therefore needs two keys, even if the first key has a cut flag.
    const auto collect = [&](const auto& keys, auto transition) {
        for (std::size_t i = 0; i < keys.size(); ++i) {
            const auto time = keys[i].time;
            if (!(time >= 0 && time <= duration_) || (i && time <= keys[i - 1].time))
                throw std::invalid_argument("Invalid shutter key time or order");
            if (halfWidth_ > 0 && i && transition(keys[i - 1], keys[i]))
                cuts_.push_back(time);
        }
    };
    collect(scene.keys,
            [](const Keyframe& a, const Keyframe& b) { return b.cut || a.camera.view != b.camera.view; });
    for (const auto& entity : scene.entities) {
        if (!entity.enabled)
            continue;
        collect(entity.keys, [](const TransformKey&, const TransformKey& b) { return b.cut; });
        // The switch is on the scene clock even when either local clip
        // runs backwards or stands still. Hidden meshes do not switch
        // visibly, but their lights can still have transform cuts above.
        const auto& a = entity.animation;
        if (entity.shape != Shape::Model || a.nextClip < 0 || a.clip < 0 || a.transitionDuration != 0 ||
            !detail::drawsMesh(entity))
            continue;
        const float start = a.transitionStart;
        if (!std::isfinite(start) || start < 0)
            throw std::invalid_argument("Invalid shutter animation transition time");
        if (halfWidth_ > 0 && start > 0 && start <= duration_)
            cuts_.push_back(start);
    }

    std::sort(cuts_.begin(), cuts_.end());
    cuts_.erase(std::unique(cuts_.begin(), cuts_.end()), cuts_.end());
    if (cuts_.size() < cuts_.capacity() / 2)
        cuts_.shrink_to_fit();
}

Exposure ShutterPlan::at(double seconds) const {
    if (!(seconds >= 0 && seconds <= duration_))
        throw std::invalid_argument("Shutter time must be within the sequence");
    Exposure result;
    result.times[0] = seconds;
    result.lensSamples = lensSamples_;
    result.spatialSamples = spatialSamples_;
    if (halfWidth_ == 0)
        return result;

    // The incoming shot owns the cut itself. Never round the query down
    // to float before this search, even for a frame adjacent to a key.
    const auto next = std::upper_bound(cuts_.begin(), cuts_.end(), seconds);
    const double start = next == cuts_.begin() ? 0. : *(next - 1);
    const double stop = next == cuts_.end() ? duration_ : *next;
    const double left = seconds - halfWidth_, right = seconds + halfWidth_;
    const double open = std::max(start, left);
    const double close = std::min(stop, right);
    if (open >= close)
        return result;

    // Midpoints can round onto an exclusive boundary. Clamp the rounded
    // samples, never the exposure width used for their quadrature.
    const double last = next != cuts_.end() && close == stop ? std::nextafter(stop, open) : close;
    const bool centered = open == left && close == right;
    result.count = samples_;
    for (int i = 0; i < samples_; ++i) {
        // Symmetric offsets preserve the exact middle tick for odd counts.
        // Averaging rounded endpoints can move a sprite one frame too early.
        const double time = centered ? seconds + halfWidth_ * ((2 * i + 1 - samples_) / double(samples_))
                                     : std::lerp(open, close, (i + .5) / samples_);
        result.times[i] = std::clamp(time, open, last);
    }
    return result;
}
} // namespace meridian
