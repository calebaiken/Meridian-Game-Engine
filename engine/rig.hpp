#pragma once
#include "engine/assets.hpp"
#include <array>
#include <span>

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

// The span is valid for the lifetime of model.rig. The path overload reads
// metadata directly without decoding images or skinning the model.
std::span<const ClipInfo> animationClips(const Model&) noexcept;
std::vector<ClipInfo> animationClips(const std::string& path);
// Returns wrapped/clamped local time. Cache by (rig, clip, clipTime).
double clipTime(const Model&, const Animation&, double seconds);
// Returns false for the rest pose. Throws for missing clips or bad inputs.
// Reuse a Pose to retain vertex capacity. No material or index copies.
bool samplePose(const Model&, const Animation&, double seconds, Pose& out);
uint64_t rigBytes(const Model&) noexcept;

namespace detail {
// Pure color clips cannot move geometry. Bounds are available before sampling
// so hidden instances do not allocate a phase or evaluate a track.
bool colorClipBounds(const Model&, int clip, Vec3& minimum, Vec3& maximum) noexcept;
// Like samplePose, except pure color clips reuse the renderer's bind geometry.
// Such clips return true with empty vertices, the bind bounds and baseColors.
bool sampleRenderPose(const Model&, const Animation&, double seconds, Pose& out);
struct RigSource {
    uint32_t node, primitive;
};
std::vector<ClipInfo> readClipInfo(const cgltf_data&);
void buildRig(Model&, const cgltf_data&, std::span<const RigSource> sources);
} // namespace detail
} // namespace meridian
