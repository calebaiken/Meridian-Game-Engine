#include "engine/color_target.hpp"
#include "vendor/cgltf.h"
#include "vendor/json.hpp"
#include <algorithm>
#include <charconv>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace meridian::detail {
namespace {
using Json = nlohmann::json;
constexpr std::string_view extension = "KHR_animation_pointer";
constexpr std::string_view materials = "/materials/";
constexpr std::string_view property = "/pbrMetallicRoughness/baseColorFactor";

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

std::string_view decoded(char* text) {
    return {text, cgltf_decode_string(text)};
}

const char* pointerObject(const cgltf_animation_channel& channel) {
    const char* object = nullptr;
    for (size_t i = 0; i < channel.extensions_count; ++i) {
        auto& ext = channel.extensions[i];
        if (decoded(ext.name) == extension) {
            require(!object && ext.data, "Repeated or empty GLB animation pointer");
            object = ext.data;
        }
    }
    const bool path = channel.target_path == cgltf_animation_path_type_pointer;
    require(bool(object) == path && !(path && channel.target_node), "Invalid GLB animation pointer target");
    return object;
}

// cgltf retains each unknown extension as an isolated JSON object. Decode only
// this object, including escaped slashes and Unicode escapes in the target.
std::string readPointer(std::string_view object) {
    require(object.size() <= 65536, "GLB animation pointer exceeds 64 KiB");
    bool found = false;
    auto check = [&](int depth, Json::parse_event_t event, Json& value) {
        require(depth <= 64, "GLB animation pointer nesting limit exceeded");
        if (depth == 1 && event == Json::parse_event_t::key && value == "pointer") {
            require(!found, "Duplicate GLB animation pointer property");
            found = true;
        }
        return true;
    };
    auto doc = Json::parse(object, check, false);
    auto it = doc.find("pointer");
    require(it != doc.end() && it->is_string(), "Missing GLB animation pointer string");
    auto& path = it->get_ref<std::string&>();
    require(path.starts_with('/') && path.find('\0') == std::string::npos, "Invalid GLB animation pointer");
    return std::move(path);
}

// A pointer to a different property remains an optional unsupported channel.
// An invalid index or component selection on the supported path is an error.
bool resolve(cgltf_animation_channel& channel, std::string_view path, size_t materialCount) {
    if (!path.starts_with(materials))
        return false;
    path.remove_prefix(materials.size());
    const auto separator = path.find('/');
    if (separator == path.npos || !path.substr(separator).starts_with(property))
        return false;
    const auto tail = path.substr(separator + property.size());
    if (!tail.empty() && tail.front() != '/')
        return false;
    const auto number = path.substr(0, separator);
    uint32_t index = 0;
    const auto end = number.data() + number.size();
    const auto result = std::from_chars(number.data(), end, index);
    require(result.ec == std::errc{} && result.ptr == end && (number.size() == 1 || number[0] != '0') &&
                index < materialCount && tail.empty(),
            "Invalid GLB base color target");
    // cgltf_validate skips node-less channels. Validate these sampler layouts
    // before the rig decoder reads their timestamps, keys and derivatives.
    const auto* sampler = channel.sampler;
    require(sampler && sampler->input && sampler->output, "Incomplete GLB color sampler");
    const auto& input = *sampler->input;
    const auto& output = *sampler->output;
    const bool cubic = sampler->interpolation == cgltf_interpolation_type_cubic_spline;
    require(input.type == cgltf_type_scalar && input.component_type == cgltf_component_type_r_32f &&
                input.count >= (cubic ? 2u : 1u) && input.count <= 8'000'000,
            "Invalid GLB color timeline");
    require(output.type == cgltf_type_vec4 && output.count == input.count * (cubic ? 3u : 1u) &&
                (output.component_type == cgltf_component_type_r_32f ||
                 output.component_type == cgltf_component_type_r_8 ||
                 output.component_type == cgltf_component_type_r_8u ||
                 output.component_type == cgltf_component_type_r_16 ||
                 output.component_type == cgltf_component_type_r_16u),
            "Use one RGBA vector per GLB color key, or three for cubic interpolation");
    channel.target_material = index;
    return true;
}
} // namespace

ColorTargets resolveColorTargets(cgltf_data& data) {
    auto result = ColorTargets::None;
    std::vector<uint32_t> targets;
    for (size_t i = 0; i < data.animations_count; ++i) {
        const auto& clip = data.animations[i];
        targets.clear();
        for (size_t k = 0; k < clip.channels_count; ++k) {
            auto& channel = clip.channels[k];
            const char* object = pointerObject(channel);
            if (!object)
                continue;
            if (!resolve(channel, readPointer(object), data.materials_count)) {
                channel.target_path = cgltf_animation_path_type_invalid;
                result = ColorTargets::Partial;
                continue;
            }
            if (result == ColorTargets::None)
                result = ColorTargets::All;
            require(targets.size() < 4096, "GLB clip exceeds 4096 color channels");
            targets.push_back(channel.target_material);
        }
        if (targets.size() > 1) {
            std::sort(targets.begin(), targets.end());
            require(std::adjacent_find(targets.begin(), targets.end()) == targets.end(),
                    "Multiple GLB channels target one base color");
        }
    }
    return result;
}

uint32_t baseColorTarget(const cgltf_animation_channel& channel) noexcept {
    return channel.target_material;
}
} // namespace meridian::detail
