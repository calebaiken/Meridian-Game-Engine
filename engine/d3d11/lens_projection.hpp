#pragma once
#include "engine/lens.hpp"
#include <DirectXMath.h>
#include <span>

namespace meridian::d3d {
// Parallel, off-axis views of a single pose. Apply the shift *after* the
// world-to-clip transform, matching meshVS even far from the origin. An
// empty span denotes the unchanged central camera.
struct LensProjection {
    std::span<const LensSample> samples;
    float focus = 0;

    DirectX::XMMATRIX project(DirectX::FXMMATRIX clip, const LensSample& sample) const {
        using namespace DirectX;
        const XMVECTOR shear = XMVectorSet(float(sample.shiftX), float(sample.shiftY), 0, 0);
        // w is axial depth in a perspective projection. Only the affine
        // translation row needs the constant term in (w - focus).
        XMMATRIX result;
        for (int i = 0; i < 3; ++i)
            result.r[i] = clip.r[i] + shear * XMVectorSplatW(clip.r[i]);
        result.r[3] = clip.r[3] + shear * (XMVectorGetW(clip.r[3]) - focus);
        return result;
    }
};
} // namespace meridian::d3d
