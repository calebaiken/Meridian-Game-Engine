#pragma once
#include "engine/assets.hpp"
#include "engine/box_types.hpp"

namespace meridian {
// GPU template in BoxFace order, (2 * segments + 2) squared vertices per chart.
// Position is a signed corner anchor, normal a radial unit vector in metres.
// Tangent.xyz and (u,v,u1) are the face's +U and +V axes. v1 holds taper.scale.
// The instance supplies the taper face, dimensions and bevel radius.
// segments subdivides 45 degrees. Invalid tapers or counts outside 1..8 throw.
[[nodiscard]] Mesh bevelTemplate(BoxTaper taper, int segments);
} // namespace meridian
