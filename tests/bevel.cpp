#include "engine/bevel.hpp"
#include "engine/box.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace {
using namespace meridian;
int checks = 0;
double worstRadius = 0;

void check(bool ok, const char* why) {
    if (!ok)
        throw std::runtime_error(why);
    ++checks;
}
void reject(BoxTaper taper, int segments) {
    try {
        (void)bevelTemplate(taper, segments);
    } catch (const std::invalid_argument&) {
        ++checks;
        return;
    }
    throw std::runtime_error("Invalid bevel template accepted");
}
Vec3 sub(Vec3 a, Vec3 b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double dot(Vec3 a, Vec3 b) {
    return double(a.x) * b.x + double(a.y) * b.y + double(a.z) * b.z;
}

void charts(int n) {
    const auto mesh = bevelTemplate({}, n);
    const int side = 2 * n + 2;
    const auto cells = size_t(6) * (side - 1) * (side - 1);
    check(mesh.vertices.size() == size_t(6) * side * side && mesh.indices.size() == 6 * cells,
          "Unexpected bevel grid dimensions");
    const auto& mat = mesh.material;
    check(mat.color == Vec3{1, 1, 1} && mat.alpha == Alpha::Opaque && mat.opacity == 1 && !mat.unlit &&
              mat.roughness == 1 && mat.metallic == 0 && mat.emissive == Vec3{} && mat.doubleSided,
          "Bevel altered the box material");
    for (const auto& map : mat.maps)
        check(!map.image, "Unexpected map on bevel");

    // Weld only identical anchor and normal bit patterns, including the sign
    // of zero. UV discontinuities across neighboring charts are intentional.
    std::map<std::array<uint32_t, 6>, size_t> ids;
    std::vector<size_t> weld;
    for (int face = 0; face < 6; ++face) {
        const auto corners = boxFaceCorners({}, BoxFace(face));
        const auto u = sub(corners[1], corners[0]), v = sub(corners[3], corners[0]);
        const auto outward = cross(u, v);
        const auto angle = [n](int i) { return (i - n - int(i > n)) * std::numbers::pi / (4 * n); };
        for (int y = 0; y < side; ++y)
            for (int x = 0; x < side; ++x) {
                const auto& vertex = mesh.vertices[weld.size()];
                const auto a = vertex.position, d = vertex.normal;
                check(vertex.tangent == u && Vec3{vertex.u, vertex.v, vertex.u1} == v &&
                          vertex.handedness == 1 && vertex.v1 == 1 && vertex.color == 0xffffffffu,
                      "Incorrect chart axes, orientation or vertex channels");
                check(dot(a, u) == (x <= n ? -.5 : .5) && dot(a, v) == (y <= n ? -.5 : .5) &&
                          dot(a, outward) == .5,
                      "Wrong anchor or missing duplicated center");
                check(std::abs(dot(d, d) - 1) < 4e-7 &&
                          std::abs(std::atan2(dot(d, u), dot(d, outward)) - angle(x)) < 2e-7 &&
                          std::abs(std::atan2(dot(d, v), dot(d, outward)) - angle(y)) < 2e-7,
                      "Uneven arc spacing or incorrect normal");
                std::array<uint32_t, 6> key{};
                for (int k = 0; k < 3; ++k) {
                    key[k] = std::bit_cast<uint32_t>(a[k]);
                    key[k + 3] = std::bit_cast<uint32_t>(d[k]);
                }
                weld.push_back(ids.try_emplace(key, ids.size()).first->second);
            }
    }
    check(ids.size() == cells + 2, "Chart seams do not coincide exactly");
    struct Edge {
        int uses = 0, balance = 0;
    };
    std::map<std::pair<size_t, size_t>, Edge> edges;
    std::vector<bool> used(weld.size());
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        const auto face = mesh.indices[i] / (side * side);
        for (int j = 0; j < 3; ++j) {
            const auto a = mesh.indices[i + j], b = mesh.indices[i + (j + 1) % 3];
            check(a < weld.size() && b < weld.size() && a / (side * side) == face,
                  "Triangle crossed chart or index bounds");
            used[a] = true;
            const auto lo = std::min(weld[a], weld[b]), hi = std::max(weld[a], weld[b]);
            check(lo != hi, "Repeated vertex in a triangle");
            auto& edge = edges[{lo, hi}];
            ++edge.uses;
            edge.balance += weld[a] == lo ? 1 : -1;
        }
    }
    check(edges.size() == 3 * cells && std::find(used.begin(), used.end(), false) == used.end(),
          "Missing triangle or unused vertex");
    for (const auto& item : edges)
        check(item.second.uses == 2 && item.second.balance == 0, "Open seam or inconsistent edge winding");
}

struct Sample {
    Vec3 p, normal;
    float u, v;
};

// Emulate a normalized signed-16 direction and the metric displacement.
// Compare to the distance from the interior box before applying taper.
void shape(const Mesh& mesh, BoxTaper taper, Vec3 size, float metres) {
    const float r = std::min(metres, .49f * std::min({size.x, size.y, size.z}));
    const int axis = int(taper.face) / 2;
    const float sign = int(taper.face) % 2 ? 1.f : -1.f;
    std::vector<Sample> samples;
    samples.reserve(mesh.vertices.size());
    for (const auto& v : mesh.vertices) {
        check(v.v1 == taper.scale, "Incorrect packed taper scale");
        Vec3 n, q, p, excess;
        for (int k = 0; k < 3; ++k)
            n[k] = std::round(v.normal[k] * 32767) / 32767;
        const float length = float(std::sqrt(dot(n, n)));
        for (int k = 0; k < 3; ++k) {
            n[k] /= length;
            q[k] = v.position[k] + (n[k] - 2 * v.position[k]) * (r / size[k]);
            p[k] = size[k] * q[k];
            check(std::abs(q[k]) <= .5f, "Bevel exceeded box bounds");
            excess[k] = std::max(0.f, std::abs(p[k]) - (.5f * size[k] - r));
        }
        const double error = std::abs(std::sqrt(dot(excess, excess)) - r) / r;
        worstRadius = std::max(worstRadius, error);
        check(error <= 1e-5, "Incorrect world radius on face, barrel or corner");

        // Inverse transpose of the taper in object-axis metres.
        const float s = 1 + (v.v1 - 1) * (.5f + sign * q[axis]);
        for (int k = 0; k < 3; ++k)
            if (k != axis) {
                n[k] /= s;
                n[axis] -= sign * (v.v1 - 1) * p[k] * n[k] / size[axis];
                p[k] *= s;
                check(std::abs(p[k]) <= s * (.5f * size[k]), "Vertex outside tapered hull");
            }
        samples.push_back({p, n, float(.5 + dot(q, v.tangent)), float(.5 + dot(q, {v.u, v.v, v.u1}))});
    }
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        const auto& a = samples.at(mesh.indices[i]);
        const auto& b = samples.at(mesh.indices[i + 1]);
        const auto& c = samples.at(mesh.indices[i + 2]);
        const auto area = cross(sub(b.p, a.p), sub(c.p, a.p));
        check(dot(area, a.p) > 0 && dot(area, a.normal) + dot(area, b.normal) + dot(area, c.normal) > 0,
              "Collapsed or inward triangle after taper");
        check((b.u - a.u) * (c.v - a.v) > (b.v - a.v) * (c.u - a.u), "Folded chart projection");
    }
}
} // namespace

int main() {
    using namespace meridian;
    try {
        using F = std::numeric_limits<float>;
        using I = std::numeric_limits<int>;
        for (int n : {I::min(), -1, 0, 9, I::max()})
            reject({}, n);
        for (auto face : {BoxFace(-1), BoxFace(6)})
            reject({face, 1}, 1);
        for (float scale : {0.f, std::nextafter(minimumBoxScale, 0.f), std::nextafter(1.f, 2.f),
                            F::quiet_NaN(), F::infinity(), -F::infinity()})
            reject({BoxFace::PositiveX, scale}, 8);
        for (int n = 1; n <= 8; ++n) {
            charts(n);
            for (int face = 0; face < 6; ++face)
                for (float scale : {minimumBoxScale, .375f, 1.f}) {
                    const BoxTaper taper{BoxFace(face), scale};
                    const auto mesh = bevelTemplate(taper, n);
                    shape(mesh, taper, {1, 1, 1}, 2);
                    shape(mesh, taper, {.5f, 1.5f, 4}, .15f);
                    shape(mesh, taper, {2, .2f, .6f}, .01f);
                    shape(mesh, taper, {.001f, .002f, .003f}, .0002f);
                    shape(mesh, taper, {12, 14, 4}, .7f);
                }
        }
        std::cout << checks << " bevel checks, maximum relative radius error " << worstRadius << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "After " << checks << " checks, " << e.what() << '\n';
        return 1;
    }
}
