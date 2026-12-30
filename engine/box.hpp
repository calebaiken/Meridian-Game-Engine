#pragma once
#include "engine/box_types.hpp"
#include "engine/assets.hpp"
#include <array>
#include <optional>

namespace meridian {
// Contract one face about its center while keeping the opposite face fixed.
// The original box spans [-.5, .5] on each local axis. All functions
// throw std::invalid_argument for an unknown face or scale outside [.05, 1].
[[nodiscard]] Mesh taperedBox(BoxTaper);
// Local perimeter with outward winding, starting at UV (0,0) and then
// visiting (1,0), (1,1), (0,1). Includes the sloping adjacent faces.
[[nodiscard]] std::array<Vec3, 4> boxFaceCorners(BoxTaper, BoxFace);

// First boundary at or ahead of the local origin. From strictly inside,
// return the exit face. An edge or corner belongs to the lowest BoxFace
// among its incident faces. A nonfinite or zero ray has no hit.
[[nodiscard]] std::optional<BoxFace> boxFaceHit(BoxTaper, Vec3 origin, Vec3 direction);
// On a hit write t in origin + t * direction. Inverse-transform a unit
// world ray without renormalizing its direction to retain world distance.
[[nodiscard]] std::optional<BoxFace> boxFaceHit(BoxTaper, Vec3 origin, Vec3 direction, double& parameter);
} // namespace meridian
