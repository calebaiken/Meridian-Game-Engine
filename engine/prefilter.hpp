#pragma once
#include "engine/radiance.hpp"
#include <algorithm>

namespace meridian {
inline constexpr int reflectionFaceSize = 128;
inline constexpr int reflectionMipCount = 6; // 128, 64, 32, 16, 8, 4
struct ReflectionMip {
    int size = 0;
    // D3D +X, -X, +Y, -Y, +Z, -Z. Linear RGB, row-major from the top left.
    std::array<std::vector<Vec3>, 6> faces;
};
using ReflectionCube = std::array<ReflectionMip, reflectionMipCount>;

constexpr float reflectionRoughness(int mip) {
    return float(std::clamp(mip, 0, reflectionMipCount - 1)) / (reflectionMipCount - 1);
}
constexpr float reflectionLod(float perceptualRoughness) {
    return std::clamp(perceptualRoughness, 0.f, 1.f) * (reflectionMipCount - 1);
}
Vec3 cubeDirection(int face, float u, float v); // Unit direction, face 0..5 and u,v in [0,1].
ReflectionCube prefilterGGX(const RadianceImage&);

inline constexpr int dfgSize = 64;
using DFGTable = std::array<std::array<float, 2>, dfgSize * dfgSize>;
// RG32F, u = N.V, v = perceptual roughness. Multiply the cube by F0 * R + G.
const DFGTable& ggxDFG();
} // namespace meridian
