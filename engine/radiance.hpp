#pragma once
#include "engine/scene.hpp"
#include <array>

namespace meridian {
struct RadianceImage {
    int width = 0, height = 0;
    std::vector<Vec3> pixels; // Linear RGB, left to right from the top (+Y).
};
RadianceImage loadRadiance(const std::string& path);
// Irradiance / pi, real orthonormal SH in (l,m) order. See docs/radiance.md.
std::array<Vec3, 9> diffuseSH(const RadianceImage& image);
} // namespace meridian
