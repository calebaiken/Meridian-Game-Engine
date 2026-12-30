#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace meridian {
struct Animation;
struct Entity;
struct Scene;
struct SpriteClip;

// Zero-based animation frame and top-left, row-major sheet cell. The UV
// endpoints already include both flips. The identity sample covers the image.
struct SpriteSample {
    int frame = 0, cell = 0, columns = 1, rows = 1;
    bool flipX = false, flipY = false;
    float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
};

// An immutable snapshot. Implicit full sheets use arithmetic only.
class SpriteTimeline {
  public:
    explicit SpriteTimeline(const SpriteClip&);
    [[nodiscard]] double duration() const noexcept { return double(ticks_) / fps_; }
    [[nodiscard]] uint64_t totalTicks() const noexcept { return ticks_; }
    [[nodiscard]] int frameCount() const noexcept {
        return steps_.empty() ? columns_ * rows_ : int(steps_.size());
    }
    [[nodiscard]] SpriteSample sample(double seconds, const Animation&, bool flipX = false,
                                      bool flipY = false) const;

  private:
    friend class SpriteLibrary;
    struct Step {
        uint32_t end; // Exclusive tick, at most 4096 * 1000000.
        int cell;
    };
    uint32_t id_, ticks_;
    int columns_, rows_, fps_;
    std::string name_;
    std::vector<Step> steps_;
    bool matches(const SpriteClip&) const noexcept;
};

// Sync once before sampling a scene. A failed sync leaves the old data intact.
// Unchanged syncs preserve find() pointers. A rebuild or clear invalidates them.
class SpriteLibrary {
  public:
    void sync(const std::vector<SpriteClip>&);
    void clear() noexcept;
    [[nodiscard]] const SpriteTimeline* find(uint32_t id) const noexcept;
    [[nodiscard]] SpriteSample sample(const Entity&, double seconds) const;

  private:
    struct Index {
        uint32_t id;
        std::size_t slot;
    };
    std::vector<Index> index_;
    std::vector<SpriteTimeline> timelines_;
};

// Validate clips, their aggregate budgets, sprite-only flags and entity references.
// Malformed data and invalid playback parameters throw std::runtime_error.
void validateSprites(const Scene&);
} // namespace meridian
