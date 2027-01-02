#include "engine/bevel.hpp"
#include "engine/box.hpp"
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace meridian {
Mesh bevelTemplate(BoxTaper taper, int segments) {
    if (!validBoxTaper(taper))
        throw std::invalid_argument("Box bevel requires a valid taper face and scale from 0.05 to 1");
    constexpr int limit = 8;
    if (segments < 1 || segments > limit)
        throw std::invalid_argument("Box bevel segments must be between 1 and 8");

    // Project equally spaced angles onto half a cube face. Both endpoints
    // must be exact to keep the flat face and the neighboring charts aligned.
    std::array<float, limit + 1> ramp{};
    for (int i = 1; i < segments; ++i)
        ramp[i] = float(std::tan(i * std::numbers::pi / (4 * segments)));
    ramp[segments] = 1;
    const auto magnitude = [&](int i) { return ramp[i <= segments ? segments - i : i - segments - 1]; };

    const int side = 2 * (segments + 1);
    Mesh mesh;
    mesh.vertices.reserve(6 * side * side);
    mesh.indices.reserve(36 * (side - 1) * (side - 1));
    for (int face = 0; face < 6; ++face) {
        const auto corners = boxFaceCorners({}, BoxFace(face));
        Vec3 u, v;
        for (int k = 0; k < 3; ++k) {
            u[k] = corners[1][k] - corners[0][k];
            v[k] = corners[3][k] - corners[0][k];
        }
        for (int y = 0; y < side; ++y)
            for (int x = 0; x < side; ++x) {
                // Zero occurs twice along each axis, once on each anchor.
                // The intervening strip spans the planar part of the box.
                const int corner = y <= segments ? int(x > segments) : 3 - int(x > segments);
                const Vec3 anchor = corners[corner];
                Vec3 n;
                for (int k = 0; k < 3; ++k) {
                    const float t = u[k] != 0 ? magnitude(x) : v[k] != 0 ? magnitude(y) : 1.f;
                    n[k] = t == 0 ? 0.f : std::copysign(t, anchor[k]);
                }
                // Canonical positive zero and fixed XYZ evaluation order make
                // the normal bits identical on both copies of a chart seam.
                const float inv = 1.f / std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
                n = {n.x * inv, n.y * inv, n.z * inv};
                const auto a = uint32_t(mesh.vertices.size());
                mesh.vertices.push_back({anchor, n, v.x, v.y, u, 1, v.z, taper.scale});
                if (x + 1 < side && y + 1 < side) {
                    const auto b = a + uint32_t(side);
                    // Mirror the diagonals so all four rounded corners use
                    // the shorter spherical chord at the same grid position.
                    if ((x < segments) != (y < segments))
                        mesh.indices.insert(mesh.indices.end(), {a, a + 1, b, a + 1, b + 1, b});
                    else
                        mesh.indices.insert(mesh.indices.end(), {a, a + 1, b + 1, a, b + 1, b});
                }
            }
    }
    return mesh;
}
} // namespace meridian
