#pragma once
#include "engine/assets.hpp"
#include <array>
#include <compare>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

struct cgltf_data;
namespace meridian {
struct ClipInfo {
    std::string name;
    float duration = 0;
    uint32_t colorChannels = 0; // Accepted base-color tracks, including off-scene materials.
};
// Pose geometry has the same ordering and topology as the imported Model.
// Bounds and positions stay relative to the original center and size.
struct Pose {
    std::vector<std::vector<Vertex>> vertices;
    Vec3 min{}, max{};
    // Linear RGBA factors in mesh order, empty when there are no color
    // channels. A negative alpha leaves that mesh's original factor intact.
    std::vector<std::array<float, 4>> baseColors;
};

namespace animation_detail {
struct PoseState;
}

// Scratch storage for one caller. Reuse across rigs and times, with a
// separate workspace and output Pose for each concurrent sampler.
class PoseWorkspace {
  public:
    PoseWorkspace() noexcept;
    ~PoseWorkspace();
    PoseWorkspace(PoseWorkspace&&) noexcept;
    PoseWorkspace& operator=(PoseWorkspace&&) noexcept;
    PoseWorkspace(const PoseWorkspace&) = delete;
    PoseWorkspace& operator=(const PoseWorkspace&) = delete;

    void clear() noexcept; // Release the retained temporary buffers.
    [[nodiscard]] uint64_t bytes() const noexcept; // Vector capacity, excluding Pose and model data.

  private:
    friend struct animation_detail::PoseState;
    std::unique_ptr<animation_detail::PoseState> state;
};

// The span is valid for the lifetime of model.rig. The path overload reads
// metadata directly without decoding images or skinning the model.
std::span<const ClipInfo> animationClips(const Model&) noexcept;
std::vector<ClipInfo> animationClips(const std::string& path);
// Returns the source clip's wrapped/clamped local time, including during a fade.
// Use detail::posePhase for a complete renderer cache key.
double clipTime(const Model&, const Animation&, double seconds);
// Returns false for the rest pose. Throws for missing clips or bad inputs.
// Reuse a Pose to retain vertex capacity. No material or index copies.
bool samplePose(const Model&, const Animation&, double seconds, Pose& out);
bool samplePose(const Model&, const Animation&, double seconds, Pose& out, PoseWorkspace& scratch);
uint64_t rigBytes(const Model&) noexcept;

namespace detail {
// Track interpolation consumes float key times. A double-precision loop
// remainder can differ by one bit while sampling exactly the same pose.
inline float poseTime(const Model& model, const Animation& a, double seconds) {
    return float(clipTime(model, a, seconds));
}
struct PosePhase {
    int clip;
    float time;
    int nextClip = -1;
    float nextTime = 0, weight = 0;
    auto operator<=>(const PosePhase&) const = default;
};
// Both endpoints and an overlap of identical clip phases share the ordinary
// single-clip key. Transition weight is in scene time, before speed scaling.
[[nodiscard]] PosePhase posePhase(const Model&, const Animation&, double seconds);
// Pure color clips cannot move geometry. Bounds are available before sampling
// so hidden instances do not allocate a phase or evaluate a track.
bool colorClipBounds(const Model&, int clip, Vec3& minimum, Vec3& maximum) noexcept;
// Like samplePose, except pure color clips reuse the renderer's bind geometry.
// Such clips return true with empty vertices, the bind bounds and baseColors.
bool sampleRenderPose(const Model&, const Animation&, double seconds, Pose& out);
bool sampleRenderPose(const Model&, const Animation&, double seconds, Pose& out, PoseWorkspace& scratch);
struct RigSource {
    uint32_t node, primitive;
};
std::vector<ClipInfo> readClipInfo(const cgltf_data&);
void buildRig(Model&, const cgltf_data&, std::span<const RigSource> sources);
} // namespace detail
} // namespace meridian
