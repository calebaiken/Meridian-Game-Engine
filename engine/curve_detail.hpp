#pragma once
#include "engine/scene.hpp"
#include <DirectXMath.h>
#include <array>

namespace meridian {
// Equal levels share the existing generated mesh and instance batch.
inline constexpr std::array curveLevels{6, 8, 12, 16, 20, 24, 32, 40, 48, 64, 96, 128};

struct CurveDetail {
    int segments;
    bool guaranteed;    // Complete projected surface satisfies the requested geometric budget.
    bool saturated;     // Finite bound still exceeds the budget at the largest level.
    bool clipped;       // Depth clipping or an unsafe perspective divide prevents certification.
    double errorPixels; // Positive infinity when clipped.
};

// One camera or shadow viewport. Supply the row-vector world * view * projection
// for a generated primitive spanning [-.5, .5]. Keep the highest level across
// the passes that actually draw it. Width and height are pixels or map texels.
// Invalid arguments throw std::invalid_argument. See docs/curve-detail.md.
[[nodiscard]] CurveDetail curveDetail(Shape, const DirectX::XMFLOAT4X4& localToClip, int width, int height,
                                      float detailPixels);
// Same conservative bound for any native segment count from 6 through 128.
[[nodiscard]] double curveError(Shape, const DirectX::XMFLOAT4X4& localToClip, int width, int height,
                                int segments);
} // namespace meridian
