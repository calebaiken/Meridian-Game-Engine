#include "engine/box.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace meridian;
using enum BoxFace;
constexpr std::array faces{NegativeX, PositiveX, NegativeY, PositiveY, NegativeZ, PositiveZ};
static_assert(BoxTaper{} == BoxTaper{PositiveY, 1} && minimumBoxScale == .05f);
int checks = 0;
void check(bool value, const char* why) {
    ++checks;
    if (!value)
        throw std::runtime_error(why);
}
void reject(auto&& operation) {
    try {
        operation();
    } catch (const std::invalid_argument&) {
        ++checks;
        return;
    }
    throw std::runtime_error("invalid taper accepted");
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
void outlines(BoxTaper taper, const Mesh& mesh) {
    constexpr std::array native{NegativeZ, PositiveZ, NegativeX, PositiveX, PositiveY, NegativeY};
    for (std::size_t i = 0; i < native.size(); ++i) {
        const auto points = boxFaceCorners(taper, native[i]);
        Vec3 center{};
        for (std::size_t j = 0; j < points.size(); ++j) {
            check(points[j] == mesh.vertices[4 * i + j].position, "outline differs from mesh UV perimeter");
            for (int axis = 0; axis < 3; ++axis)
                center[axis] += points[j][axis] * .25f;
        }
        const auto area = cross(sub(points[1], points[0]), sub(points[3], points[0]));
        check(dot(area, mesh.vertices[4 * i].normal) > 0, "outline winding is reversed");
        check(boxFaceHit(taper, {}, center) == native[i], "face center picked a different outline");
    }
}
void geometry() {
    const auto cube = primitive(Shape::Box, 0);
    for (auto face : faces)
        for (float scale : {minimumBoxScale, .375f, std::nextafter(1.f, 0.f), 1.f}) {
            const auto mesh = taperedBox({face, scale});
            check(mesh.vertices.size() == 24 && mesh.indices.size() == 36 && mesh.indices == cube.indices,
                  "topology changed");
            outlines({face, scale}, mesh);
            const int axis = int(face) / 2;
            const float end = int(face) % 2 ? .5f : -.5f;
            std::array<Vec3, 8> corners{};
            std::array<int, 8> copies{};
            for (std::size_t i = 0; i < 24; ++i) {
                const auto& a = cube.vertices[i];
                const auto& v = mesh.vertices[i];
                auto expected = a.position;
                if (expected[axis] == end) {
                    expected[(axis + 1) % 3] *= scale;
                    expected[(axis + 2) % 3] *= scale;
                }
                check(v.position == expected, "corner moved off the intended face");
                const auto p = v.position;
                const int id = int(p.x > 0) + 2 * int(p.y > 0) + 4 * int(p.z > 0);
                if (copies[id]++)
                    check(p == corners[id], "split vertex positions diverged");
                corners[id] = p;
                check(a.u == v.u && a.v == v.v && a.u1 == v.u1 && a.v1 == v.v1 && a.color == v.color,
                      "UV layout or vertex color changed");
                check(std::abs(dot(v.normal, v.normal) - 1) < 1e-6 &&
                          std::abs(dot(v.tangent, v.tangent) - 1) < 1e-6 &&
                          std::abs(dot(v.normal, v.tangent)) < 1e-6 && v.handedness == a.handedness,
                      "invalid tangent frame");
                if (scale == 1)
                    check(v.normal == a.normal && v.tangent == a.tangent, "identity basis changed");
            }
            for (int n : copies)
                check(n == 3, "corner must belong to three sharp faces");
            double volume = 0;
            for (std::size_t i = 0; i < mesh.indices.size(); i += 3) {
                const auto& a = mesh.vertices[mesh.indices[i]];
                const auto& b = mesh.vertices[mesh.indices[i + 1]];
                const auto& c = mesh.vertices[mesh.indices[i + 2]];
                const auto area = cross(sub(b.position, a.position), sub(c.position, a.position));
                check(dot(area, a.position) > 0 && dot(area, a.normal) > .99999 * std::sqrt(dot(area, area)),
                      "inward triangle or incorrect surface normal");
                check(a.normal == b.normal && a.normal == c.normal, "face not flat shaded");
                volume += dot(area, a.position) / 6;
            }
            check(std::abs(volume - (1. + scale + double(scale) * scale) / 3) < 1e-6,
                  "incorrect square frustum volume");
        }
}

void hit(BoxTaper shape, Vec3 origin, Vec3 direction, BoxFace face, double time) {
    double parameter = -1;
    check(boxFaceHit(shape, origin, direction, parameter) == face &&
              boxFaceHit(shape, origin, direction) == face,
          "wrong boundary face");
    check(std::abs(parameter - time) <= 16 * std::numeric_limits<double>::epsilon() * time,
          "wrong ray parameter");
}
void miss(BoxTaper shape, Vec3 origin, Vec3 direction) {
    double parameter = -7;
    check(!boxFaceHit(shape, origin, direction, parameter) && parameter == -7 &&
              !boxFaceHit(shape, origin, direction),
          "false hit or changed output on a miss");
}

void rays() {
    for (auto face : faces) {
        const BoxTaper shape{face, .5f};
        const int axis = int(face) / 2, across = (axis + 1) % 3;
        const float sign = int(face) % 2 ? 1.f : -1.f;
        const auto side = faces[2 * across + 1];
        Vec3 eye{}, inward{}, tangent{};
        eye[axis] = sign;
        inward[axis] = -sign;
        tangent[across] = 1;
        hit(shape, {}, tangent, side, .375);
        hit(shape, {}, eye, face, .5);
        hit(shape, eye, inward, face, .5);
        eye[across] = .375f;
        hit(shape, eye, inward, side, 1);
        eye[across] = .25f;
        hit(shape, eye, inward, std::min(face, side), .5);
        eye[across] = std::nextafter(.25f, 0.f);
        hit(shape, eye, inward, face, .5);
        eye[across] = std::nextafter(.25f, 1.f);
        hit(shape, eye, inward, side, .5 + 0x1p-23);
        eye[across] = std::nextafter(.5f, 1.f);
        miss(shape, eye, inward);

        eye[axis] = .5f * sign;
        eye[across] = 0;
        hit(shape, eye, inward, face, 0);
        hit(shape, eye, tangent, face, 0);
        eye[across] = -1;
        hit(shape, eye, tangent, std::min(face, faces[2 * across]), .75);
    }

    // A corner touched for only one instant and a ray along an extended side.
    hit({}, {0, 1, 0}, {1, -1, 0}, PositiveX, .5);
    miss({}, {0, 1, 0}, {std::nextafter(1.f, 2.f), -1, 0});
    hit({}, {.5f, .5f, .5f}, {1, 2, 3}, PositiveX, 0);
    const BoxTaper t{PositiveY, .5f};
    hit(t, {.1875f, .75f, 0}, {.25f, -1, 0}, PositiveX, .25);
    hit(t, {.1875f, .75f, 0}, {std::nextafter(.25f, 0.f), -1, 0}, PositiveY, .25);
    miss(t, {.1875f, .75f, 0}, {std::nextafter(.25f, 1.f), -1, 0});
    miss(t, {0, 2, 0}, {0, 1, 0});
}

void extremes() {
    using Limits = std::numeric_limits<float>;
    const auto huge = Limits::max(), tiny = Limits::denorm_min();
    for (float speed : {tiny, Limits::min(), 1e-20f, .1f, 1.f, 1e20f, huge}) {
        hit({}, {2, 0, 0}, {-speed, 0, 0}, PositiveX, 1.5 / speed);
        hit({PositiveY, .5f}, {0, 0, -huge}, {0, 0, speed}, NegativeZ, double(huge) / speed);
        hit({}, {huge, huge, huge}, {-speed, -speed, -speed}, PositiveX, double(huge) / speed);
        miss({}, {huge, huge, 0}, {-speed, 0, 0});
    }
    miss({}, {}, {});
    for (float value : {Limits::quiet_NaN(), Limits::infinity(), -Limits::infinity()}) {
        miss({}, {value, 0, 0}, {1, 0, 0});
        miss({}, {}, {0, value, 0});
    }
    for (auto invalid : {BoxFace(-1), BoxFace(6)})
        reject([&] { (void)boxFaceCorners({}, invalid); });
    for (BoxTaper invalid :
         {BoxTaper{BoxFace(-1)}, BoxTaper{BoxFace(6)}, BoxTaper{NegativeY, 0},
          BoxTaper{PositiveY, std::nextafter(minimumBoxScale, 0.f)},
          BoxTaper{NegativeZ, std::nextafter(1.f, 2.f)}, BoxTaper{PositiveX, Limits::quiet_NaN()},
          BoxTaper{PositiveZ, Limits::infinity()}}) {
        double parameter = 42;
        reject([&] { (void)taperedBox(invalid); });
        reject([&] { (void)boxFaceCorners(invalid, NegativeX); });
        reject([&] { (void)boxFaceHit(invalid, {}, {0, 1, 0}, parameter); });
        check(parameter == 42, "invalid taper changed parameter");
    }
}

void tinyDrift() {
    const BoxTaper box{NegativeZ, .25f};
    // At z = -.5 the cap radius is .125. A tiny outward drift cannot
    // intersect it, even when the rounded point looks exactly coplanar.
    hit(box, {2, 0, -.5f}, {-1, 0, 0}, PositiveX, 1.875);
    hit(box, {.3125f, -2, 0}, {0, 1, 0}, PositiveX, 1.6875);
    hit(box, {}, {.25f, 0, -1}, PositiveX, .5);
    for (float drift : {0x1p-60f, 0x1p-110f, std::numeric_limits<float>::denorm_min()}) {
        miss(box, {2, 0, -.5f}, {-1, 0, -drift});
        hit(box, {2, 0, -.5f}, {-1, 0, drift}, PositiveX, 1.875);
        miss(box, {.3125f, -2, 0}, {drift, 1, 0});
        hit(box, {.3125f, -2, 0}, {-drift, 1, 0}, NegativeY, 1.6875);
        // Distinct face times and the two sides of a grazing line can
        // compare equal in double precision. Preserve their geometric order.
        hit(box, {-drift, 0, 0}, {.25f, 0, -1}, NegativeZ, .5);
        hit(box, {drift, 0, 0}, {.25f, 0, -1}, PositiveX, .5);
        hit({}, {-drift, 1, 0}, {1, -1, 0}, PositiveY, .5);
        miss({}, {drift, 1, 0}, {1, -1, 0});
    }
}
} // namespace

int main() {
    try {
        geometry();
        rays();
        extremes();
        tinyDrift();
        std::cout << checks << " tapered box checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Box test failed. " << e.what() << '\n';
        return 1;
    }
}
