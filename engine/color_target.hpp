#pragma once
#include <cstdint>

struct cgltf_animation_channel;
struct cgltf_data;

namespace meridian::detail {
// Optional KHR_animation_pointer support is per target. A partially usable
// file still reports the extension and counts each omitted channel.
enum class ColorTargets { None, Partial, All };
ColorTargets resolveColorTargets(cgltf_data& data);
// Only for resolved cgltf_animation_path_type_pointer channels.
uint32_t baseColorTarget(const cgltf_animation_channel& channel) noexcept;
} // namespace meridian::detail
