#pragma once
#include "engine/runtime.hpp"

namespace meridian {
enum class PlaybackMode { Simulation, Sequence };

struct PlaybackAdvance {
    unsigned ticks = 0;        // Completed simulation ticks in this call.
    double droppedSeconds = 0; // Can include previously pending time after a rate change.
};

// Keep the authored scene alive and immutable throughout playback. The host
// owns rendering, media, focus and action mappings. Each player owns one
// working scene and an independent fixed-step runtime.
class Playback {
  public:
    Playback(const Scene& authored, PlaybackMode mode);
    Playback(Scene&&, PlaybackMode) = delete;
    Playback(const Scene&&, PlaybackMode) = delete;
    Playback(const Playback&) = delete;
    Playback& operator=(const Playback&) = delete;

    [[nodiscard]] const Scene& scene() const noexcept { return scene_; }
    [[nodiscard]] Runtime& runtime() noexcept { return runtime_; }
    [[nodiscard]] const Runtime& runtime() const noexcept { return runtime_; }
    [[nodiscard]] double time() const noexcept;
    // Read after updating. Includes pending time. A drop can move this back.
    [[nodiscard]] double mediaTime() const noexcept;
    [[nodiscard]] bool paused() const noexcept { return paused_; }
    [[nodiscard]] bool ended() const noexcept;

    void pause(bool paused); // True clears held actions and pending edges.
    void restart();          // Play from zero, retaining runtime callbacks.
    void advance(double dt); // Up to 250 ms of simulation, or one sequence sample.
    // Interactive simulation also bounds the number of ticks per frame.
    // Both advance paths share the same fractional tick. Zero budget is invalid.
    [[nodiscard]] PlaybackAdvance advanceRealtime(double seconds, unsigned maxTicks = 8);
    void seek(double seconds); // Absolute sequence time. Preserves pause.
    void step();               // One paused simulation tick.

  private:
    const Scene& authored_;
    const PlaybackMode mode_;
    Scene scene_;
    Runtime runtime_;
    double pending_ = 0;
    double carry_ = 0, previousDelta_ = 0, deltaError_ = 0;
    bool paused_ = false, updating_ = false;

    void requireIdle() const;
    void sample(double time);
    double deltaError(double dt);
    PlaybackAdvance simulate(bool singleTick, double seconds, unsigned maxTicks);
};
} // namespace meridian
