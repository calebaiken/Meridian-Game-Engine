#pragma once
#include "engine/scene.hpp"
#include <memory>
#include <optional>

namespace meridian {
// Initialize COM on the calling thread. Keep Media alive until all writers finish.
class Media {
  public:
    Media();
    ~Media();
    float duration(const std::string& path);
    // Decode a complete source through the playback PCM format without an
    // output device. Throws for an empty, malformed or over-budget stream.
    void verifyAudio(const std::string& path);
    // Write a new stereo PCM16 WAV through the preview mixer. Returns sample pairs.
    [[nodiscard]] int64_t mixWave(const std::string& path, const std::vector<AudioClip>& clips,
                                  double duration);
    // Optional exclusive end in timeline seconds. Omit for free-running simulation.
    void play(const std::vector<AudioClip>& clips, double time, std::optional<double> timelineEnd = {});
    void stop();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

class MovieWriter {
  public:
    // Silence after timelineEnd fills the last video frame. Omitting it
    // preserves the standalone writer's frame-driven audio interval.
    MovieWriter(const std::string& path, int width, int height, int fps, const std::vector<AudioClip>& clips,
                std::optional<double> timelineEnd = {});
    ~MovieWriter();
    void add(const std::vector<uint8_t>& rgba); // top row first, tightly packed, opaque
    // Includes silence added to finish the last picture. Excludes codec padding.
    [[nodiscard]] int64_t audioFrames() const noexcept;
    void finish(bool replace = true); // publishes the complete movie, aborts on destruction without finish()
  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace meridian
