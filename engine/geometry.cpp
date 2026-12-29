#include "engine/assets.hpp"
#include <DirectXMath.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace meridian {
using namespace DirectX;
namespace {
XMVECTOR xyz(Vec3 a) {
    return XMVectorSet(a.x, a.y, a.z, 0);
}
Vec3 vec(FXMVECTOR a) {
    return {XMVectorGetX(a), XMVectorGetY(a), XMVectorGetZ(a)};
}
} // namespace
void generateTangents(Mesh& mesh) {
    // Per-corner UV discontinuities must already be split in the index buffer.
    // Accumulate an area-weighted frame, then orthonormalize per vertex.
    // Explicit glTF tangents take precedence over this fallback.
    auto& vs = mesh.vertices;
    auto& is = mesh.indices;
    const auto& uv = mesh.material.maps[Normal];
    auto coords = [&](const Vertex& v) {
        float s = uv.channel ? v.u1 : v.u, t = uv.channel ? v.v1 : v.v;
        return std::pair{uv.u.x * s + uv.u.y * t, uv.v.x * s + uv.v.y * t};
    };
    std::vector<Vec3> bitangent(vs.size());
    for (size_t i = 0; i + 2 < is.size(); i += 3) {
        auto& a = vs[is[i]];
        auto& b = vs[is[i + 1]];
        auto& c = vs[is[i + 2]];
        auto [u, v] = coords(a);
        auto [s, t] = coords(b);
        auto [x, y] = coords(c);
        s -= u;
        t -= v;
        x -= u;
        y -= v;
        float det = s * y - t * x;
        if (std::abs(det) < 1e-15f)
            continue;
        auto q = xyz(b.position) - xyz(a.position), r = xyz(c.position) - xyz(a.position);
        float area = XMVectorGetX(XMVector3Length(XMVector3Cross(q, r)));
        auto tangent = (q * y - r * t) * (area / det), binormal = (r * s - q * x) * (area / det);
        for (size_t j = i; j < i + 3; ++j) {
            auto k = is[j];
            vs[k].tangent = vec(xyz(vs[k].tangent) + tangent);
            bitangent[k] = vec(xyz(bitangent[k]) + binormal);
        }
    }
    for (size_t i = 0; i < vs.size(); i++) {
        auto& v = vs[i];
        auto n = xyz(v.normal), t = xyz(v.tangent);
        if (!(XMVectorGetX(XMVector3LengthSq(n)) > 1e-10f))
            n = XMVectorSet(0, 1, 0, 0);
        n = XMVector3Normalize(n);
        t -= n * XMVector3Dot(n, t);
        if (!(XMVectorGetX(XMVector3LengthSq(t)) > 1e-15f))
            t = XMVector3Cross(std::abs(v.normal.y) < .9f ? XMVectorSet(0, 1, 0, 0) : XMVectorSet(1, 0, 0, 0),
                               n);
        t = XMVector3Normalize(t);
        v.normal = vec(n);
        v.tangent = vec(t);
        v.handedness = XMVectorGetX(XMVector3Dot(XMVector3Cross(n, t), xyz(bitangent[i]))) < 0 ? -1.f : 1.f;
    }
}

// Separate face vertices preserve sharp cube edges. Plane and sprite share
// the same XY surface, with UV (0,0) in the upper-left corner.
Mesh primitive(Shape shape, int segments) {
    segments = std::clamp(segments, 6, 128);
    Mesh mesh;
    auto& vs = mesh.vertices;
    auto& is = mesh.indices;
    auto quad = [&](Vec3 n, Vec3 a, Vec3 b, Vec3 c, Vec3 d) {
        uint32_t k = uint32_t(vs.size());
        vs.insert(vs.end(), {{a, n, 0, 0}, {b, n, 1, 0}, {c, n, 1, 1}, {d, n, 0, 1}});
        is.insert(is.end(), {k, k + 1, k + 2, k, k + 2, k + 3});
    };
    constexpr float h = .5f;
    if (shape == Shape::Box) {
        quad({0, 0, -1}, {-h, h, -h}, {h, h, -h}, {h, -h, -h}, {-h, -h, -h});
        quad({0, 0, 1}, {h, h, h}, {-h, h, h}, {-h, -h, h}, {h, -h, h});
        quad({-1, 0, 0}, {-h, h, h}, {-h, h, -h}, {-h, -h, -h}, {-h, -h, h});
        quad({1, 0, 0}, {h, h, -h}, {h, h, h}, {h, -h, h}, {h, -h, -h});
        quad({0, 1, 0}, {-h, h, h}, {h, h, h}, {h, h, -h}, {-h, h, -h});
        quad({0, -1, 0}, {-h, -h, -h}, {h, -h, -h}, {h, -h, h}, {-h, -h, h});
    } else if (shape == Shape::Sphere || shape == Shape::Cylinder) {
        const bool sphere = shape == Shape::Sphere;
        const int rows = sphere ? (segments + 1) / 2 : 1;
        for (int i = 0; i <= rows; ++i) {
            float v = float(i) / rows, r = sphere ? std::sin(XM_PI * v) : 1.f;
            float y = sphere ? std::cos(XM_PI * v) : 1.f - v * 2;
            for (int j = 0; j <= segments; ++j) {
                float u = float(j) / segments, x = std::cos(u * XM_2PI) * r, z = std::sin(u * XM_2PI) * r;
                uint32_t k = uint32_t(vs.size()), l = k + segments + 1;
                vs.push_back({{h * x, h * y, h * z}, {x, sphere ? y : 0.f, z}, u, v});
                if (i == rows || j == segments)
                    continue;
                if (!sphere || i > 0)
                    is.insert(is.end(), {k, k + 1, l});
                if (!sphere || i + 1 < rows)
                    is.insert(is.end(), {k + 1, l + 1, l});
            }
        }
        if (!sphere)
            for (float y : {-1.f, 1.f}) {
                uint32_t center = uint32_t(vs.size());
                vs.push_back({{0, h * y, 0}, {0, y, 0}, .5f, .5f});
                for (int j = 0; j <= segments; ++j) {
                    float angle = XM_2PI * j / segments, x = h * std::cos(angle), z = h * std::sin(angle);
                    uint32_t k = uint32_t(vs.size());
                    vs.push_back({{x, h * y, z}, {0, y, 0}, x + .5f, z + .5f});
                    if (j)
                        is.insert(is.end(), {center, y > 0 ? k : k - 1, y > 0 ? k - 1 : k});
                }
            }
    } else {
        quad({0, 0, -1}, {-h, h, 0}, {h, h, 0}, {h, -h, 0}, {-h, -h, 0});
    }
    generateTangents(mesh);
    return mesh;
}
} // namespace meridian
