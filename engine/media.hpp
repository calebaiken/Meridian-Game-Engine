#pragma once
#include "engine/scene.hpp"
#include <memory>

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
    void play(const std::vector<AudioClip>& clips, float time);
    void stop();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

class MovieWriter {
  public:
    MovieWriter(const std::string& path, int width, int height, int fps, const std::vector<AudioClip>& clips);
    ~MovieWriter();
    void add(const std::vector<uint8_t>& rgba); // top row first, tightly packed, opaque
    void finish(bool replace = true); // publishes the complete movie, aborts on destruction without finish()
  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace meridian
