// Independent public-API checks. The expected points below come from chords,
// support planes and known right triangles. Only zero-radius parity uses raycast.
#include "engine/physics.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace {
using namespace meridian;
using U = std::uint32_t;
using Result = std::optional<SphereCastHit>;
constexpr float inf = std::numeric_limits<float>::infinity();
constexpr float nanValue = std::numeric_limits<float>::quiet_NaN();
constexpr Vec3 right{1, 0, 0}, left{-1, 0, 0}, up{0, 1, 0};
unsigned checks = 0, failures = 0;
Dimension dimension;
const Physics query;

void check(bool ok, std::string_view name, std::string_view component = {}) {
    ++checks;
    if (!ok && ++failures <= 24)
        std::cerr << "FAIL " << checks << " dimension " << int(dimension) << " " << name << " " << component
                  << '\n';
}
bool bits(float a, float b) {
    return std::bit_cast<U>(a) == std::bit_cast<U>(b);
}
bool bits(Vec3 a, Vec3 b) {
    return bits(a.x, b.x) && bits(a.y, b.y) && bits(a.z, b.z);
}
bool near(Vec3 a, Vec3 b, double tol) {
    return std::abs(double(a.x) - b.x) <= tol && std::abs(double(a.y) - b.y) <= tol &&
           std::abs(double(a.z) - b.z) <= tol;
}
Entity target(Collider collider, U id = 37) {
    Entity e;
    e.id = id;
    e.body = Body::Static;
    e.collider = collider;
    e.shape = collider == Collider::Box ? Shape::Sphere : Shape::Box;
    e.size = {2, 2, 2};
    if (dimension != Dimension::Space)
        e.position.z = -19;
    return e;
}
Scene single(Collider c = Collider::Box) {
    Scene s;
    s.dimension = dimension;
    s.entities.push_back(target(c));
    return s;
}
float layer() {
    return dimension == Dimension::Space ? 0.f : 41.f;
}
void hit(std::string_view name, const Result& h, float distance, Vec3 center, Vec3 point, Vec3 normal,
         U id = 37, bool sensor = false, double tol = 2e-6) {
    check(bool(h), name, "missing hit");
    if (!h)
        return;
    check(h->id == id && h->sensor == sensor && h->initialOverlap == (distance == 0), name, "ID or flags");
    check(h->distance >= 0 && std::abs(double(h->distance) - distance) <= tol &&
              (distance != 0 || h->distance == 0),
          name, "distance");
    check(near(h->center, center, tol), name, "moving center");
    check(near(h->point, point, tol), name, "target point");
    check(near(h->normal, normal, tol) &&
              std::abs(std::hypot(double(h->normal.x), double(h->normal.y), double(h->normal.z)) - 1) < 2e-6,
          name, "unit normal");
    if (dimension != Dimension::Space)
        check(h->point.z == point.z && h->center.z == center.z && h->normal.z == 0, name, "planar depth");
}

void principalAxes() {
    auto s = single();
    for (int axis = 0; axis < (dimension == Dimension::Space ? 3 : 2); ++axis)
        for (float sign : {-1.f, 1.f}) {
            Vec3 o{0, 0, layer()}, d{}, center = o, point = o, n{};
            o[axis] = 6 * sign;
            d[axis] = -13 * sign;
            center[axis] = 1.5f * sign;
            point[axis] = n[axis] = sign;
            for (auto c : {Collider::Box, Collider::Sphere}) {
                s.entities[0] = target(c);
                hit("inclusive face or pole endpoint", query.sphereCast(s, o, d, 4.5f, .5f), 4.5f, center,
                    point, n, 37, false, 0);
                check(!query.sphereCast(s, o, d, std::nextafter(4.5f, 0.f), .5f),
                      "one float short of endpoint");
                check(!query.sphereCast(s, o, n, inf, .5f), "separated motion away");
            }
        }
}

void roundedBox() {
    const auto s = single();
    const float z = layer();
    const Vec3 corner{-1, 1, z};
    // At a side offset 3/4 the remaining chord is 1, on a radius of 5/4.
    hit("round edge", query.sphereCast(s, {-5, 1.75f, z}, right, 3, 1.25f), 3, {-2, 1.75f, z}, corner,
        {-.8f, .6f, 0});
    check(!query.sphereCast(s, {-5, 1.75f, z}, right, 2.875f, 1.25f), "inflated slab enters too early");
    check(!query.sphereCast(s, {-5, 1.75f, z}, right, std::nextafter(3.f, 0.f), 1.25f),
          "edge endpoint bracket");
    hit("diagonal corner approach", query.sphereCast(s, {-4, 5, z}, {3, -4, 0}, 4, 1.25f), 3.75f,
        {-1.75f, 2, z}, corner, {-.6f, .8f, 0});
    // The isolated tangent is orthogonal to (-3,4). A smaller disk misses
    // the entire box, even though the ray enters its padded bounding box.
    const Vec3 o{-3.75f, .5f, z}, t{4, 3, 0};
    hit("oblique tangent", query.sphereCast(s, o, t, 2.5f, 1.25f), 2.5f, {-1.75f, 2, z}, corner,
        {-.6f, .8f, 0});
    check(!query.sphereCast(s, o, t, inf, std::nextafter(1.25f, 0.f)), "one float below tangent radius");
    hit("parallel top tangent", query.sphereCast(s, {-5, 2.25f, z}, right, 4, 1.25f), 4, {-1, 2.25f, z},
        corner, up);
    check(!query.sphereCast(s, {-5, std::nextafter(2.25f, inf), z}, right, inf, 1.25f), "above top tangent");
    if (dimension != Dimension::Space)
        return;
    // Signed cyclic permutations of the (12,3,4,13) right tetrahedron.
    for (int a = 0; a < 3; ++a)
        for (int signs = 0; signs < 8; ++signs) {
            Vec3 q{signs & 1 ? 1.f : -1.f, signs & 2 ? 1.f : -1.f, signs & 4 ? 1.f : -1.f};
            Vec3 offset{}, direction{}, origin{}, center{}, normal{};
            offset[a] = 1.5f;
            offset[(a + 1) % 3] = .375f;
            offset[(a + 2) % 3] = .5f;
            for (int k = 0; k < 3; ++k) {
                center[k] = q[k] * (1 + offset[k]);
                normal[k] = q[k] * offset[k] / 1.625f;
            }
            origin = center;
            origin[a] = 6 * q[a];
            direction[a] = -q[a];
            hit("spherical vertex cap", query.sphereCast(s, origin, direction, 3.5f, 1.625f), 3.5f, center, q,
                normal);
            check(!query.sphereCast(s, origin, direction, std::nextafter(3.5f, 0.f), 1.625f),
                  "vertex endpoint bracket");
        }
    check(!query.sphereCast(s, {-5, 2, 2}, right, inf, 1.25f),
          "clearance from longitudinal edge exceeds radius");
    hit("tangent along longitudinal edge", query.sphereCast(s, {-5, 1.75f, 2}, right, 4, 1.25f), 4,
        {-1, 1.75f, 2}, {-1, 1, 1}, {0, .6f, .8f});
}

void sphereChords() {
    auto s = single(Collider::Sphere);
    s.entities.front().size = {4, 2, dimension == Dimension::Space ? 6.f : .125f};
    const float z = layer();
    // The target radius is 1 even when the inactive Z extent is smaller.
    hit("sphere or disk chord", query.sphereCast(s, {-5, 1.5f, z}, right, 3, 1.5f), 3, {-2, 1.5f, z},
        {-.8f, .6f, z}, {-.8f, .6f, 0});
    check(!query.sphereCast(s, {-5, 1.5f, z}, right, std::nextafter(3.f, 0.f), 1.5f),
          "sphere endpoint bracket");
    hit("sphere tangent", query.sphereCast(s, {-5, 2.5f, z}, right, 5, 1.5f), 5, {0, 2.5f, z}, {0, 1, z}, up);
    check(!query.sphereCast(s, {-5, std::nextafter(2.5f, inf), z}, right, inf, 1.5f),
          "outside sphere tangent");
    if (dimension == Dimension::Space) {
        s.entities[0].size = {4, 8, 2};
        hit("smallest sphere extent on Z", query.sphereCast(s, {-6, .75f, 1}, right, 3, 2.25f), 3,
            {-3, .75f, 1}, {-12.f / 13, 3.f / 13, 4.f / 13}, {-12.f / 13, 3.f / 13, 4.f / 13});
    }
}

void scaledTangents() {
    const auto s = single(Collider::Sphere);
    const float z = layer(), radius = 1.f / 16;
    const Vec3 o{-31.f / 16, -22.f / 16, z};
    // Radius 17/16 at the tangent center (-15,8)/16 is perpendicular
    // to (8,15). The displacement from o is (8,15)/8. All component
    // products below are exact binary32, even the subnormal pair.
    const Vec3 center{-15.f / 16, .5f, z}, normal{-15.f / 17, 8.f / 17, 0};
    const float larger = std::nextafter(radius, inf);
    const double chord = std::sqrt((double(larger) - radius) * (2. + larger + radius));
    const Vec3 before{float(center.x - 8 * chord / 17), float(center.y - 15 * chord / 17), z};
    const Vec3 radial{float(before.x / (1. + larger)), float(before.y / (1. + larger)), 0};
    for (float scale :
         {1.f, 372183.f, 1.f + 3 * 0x1p-20f, std::ldexp(372183.f, 90), std::ldexp(372183.f, -149)}) {
        const Vec3 d{8 * scale, 15 * scale, 0};
        hit("scaled 8-15-17 tangent", query.sphereCast(s, o, d, 2.125f, radius), 2.125f, center,
            {normal.x, normal.y, z}, normal);
        check(!query.sphereCast(s, o, d, std::nextafter(2.125f, 0.f), radius),
              "range just before scaled tangent");
        check(!query.sphereCast(s, o, d, 10, std::nextafter(radius, 0.f)),
              "one radius float below scaled tangent");
        hit("one radius float above scaled tangent", query.sphereCast(s, o, d, 10, larger),
            float(2.125 - chord), before, {radial.x, radial.y, z}, radial);
    }
}

void obliqueEndpoints() {
    const float z = layer(), reach = 125.f / 64;
    const Vec3 origin{-3.375f, -.546875f, z}, heading{24, 7, 0};
    // The displacement to the center of the near face or pole is exactly
    // (24,7)*5/64. Rounding 25/24 before multiplying can exceed the limit.
    for (auto c : {Collider::Box, Collider::Sphere}) {
        const auto s = single(c);
        hit("7-24-25 inclusive endpoint", query.sphereCast(s, origin, heading, reach, .5f), reach,
            {-1.5f, 0, z}, {-1, 0, z}, left);
        check(!query.sphereCast(s, origin, heading, std::nextafter(reach, 0.f), .5f),
              "one float before 7-24-25 endpoint");
    }
}

void cardinalFaces() {
    auto s = single();
    auto& e = s.entities.front();
    e.rotateBody = true;
    // A cube is invariant under signed quarter turns. At exactly the
    // grazing height the first contact belongs to the approaching edge.
    for (int axis = dimension == Dimension::Space ? 0 : 2; axis < 3; ++axis) {
        const int a = (axis + 1) % 3, b = (axis + 2) % 3;
        Vec3 n{};
        n[b] = 1;
        for (float angle : {-720.f, -270.f, -180.f, -90.f, 90.f, 180.f, 270.f, 360.f, 990.f}) {
            e.rotation = {};
            e.rotation[axis] = angle;
            for (float sign : {-1.f, 1.f}) {
                Vec3 o{0, 0, layer()}, d{}, q = o;
                o[a] = 5 * sign;
                o[b] = 1.5f;
                d[a] = -sign;
                q[a] = sign;
                q[b] = 1;
                Vec3 center = q;
                center[b] = 1.5f;
                hit("quarter-turn grazing endpoint", query.sphereCast(s, o, d, 4, .5f), 4, center, q, n);
                check(!query.sphereCast(s, o, d, std::nextafter(4.f, 0.f), .5f), "short quarter-turn cast");
                o[b] = std::nextafter(1.5f, inf);
                check(!query.sphereCast(s, o, d, 10, .5f), "quarter-turn just above face");
                o[b] = 1;
                const auto ray = query.raycast(s, o, d, 4);
                const auto cast = query.sphereCast(s, o, d, 4, 0);
                check(ray && cast && ray->distance == 4 && ray->point == q && cast->center == q &&
                          bits(cast->distance, ray->distance) && bits(cast->normal, ray->normal),
                      "quarter-turn ray along face");
            }
        }
    }
    if (dimension == Dimension::Space) {
        // Z180, X90, Y-90 takes local axes to -Z, +X and -Y.
        e.size = {2, 4, 6};
        e.rotation = {90, -90, 180};
        hit("compound quarter turns", query.sphereCast(s, {5, 3.5f, 0}, left, 3, .5f), 3, {2, 3.5f, 0},
            {2, 3, 0}, up);
        hit("compound quarter turns second face", query.sphereCast(s, {0, 5, 1.5f}, {0, -1, 0}, 2, .5f), 2,
            {0, 3, 1.5f}, {0, 3, 1}, {0, 0, 1});
    }
}

void adjacentOrientations() {
    auto s = single();
    auto& e = s.entities.front();
    e.rotateBody = true;
    const float z = layer();
    const Vec3 o{5, 1.5f, z};
    for (float angle : {-270.f, -90.f, 90.f, 180.f, 360.f}) {
        for (float side : {-inf, inf}) {
            e.rotation.z = std::nextafter(angle, side);
            const double delta = (double(e.rotation.z) - angle) * (std::numbers::pi / 180);
            const double c = std::cos(delta), sn = std::sin(delta);
            if (delta < 0) {
                // The right corner drops. The offset face crosses the
                // probe path at x = 1.5 (cos(delta)-1)/sin(delta).
                const double x = -1.5 * std::tan(delta * .5);
                check(!query.sphereCast(s, o, left, 4, .5f), "one angle float below quarter turn");
                hit("tilted face after corner drops", query.sphereCast(s, o, left, 10, .5f), float(5 - x),
                    {float(x), 1.5f, z}, {float(x + .5 * sn), float(1.5 - .5 * c), z},
                    {float(-sn), float(c), 0});
            } else {
                // The raised corner (c-s,c+s) meets the outer half of
                // the moving disk before the center travels four metres.
                const double y = 1.5 - c - sn, x = std::sqrt((.5 - y) * (.5 + y));
                const float entry = float(c - sn + x);
                hit("raised corner one float above quarter turn", query.sphereCast(s, o, left, 4, .5f),
                    5 - entry, {entry, 1.5f, z}, {float(c - sn), float(c + sn), z},
                    {float(2 * x), float(2 * y), 0});
            }
        }
    }
}

void orientations() {
    auto s = single();
    auto& e = s.entities[0];
    e.position = {8, -2, dimension == Dimension::Space ? 0.f : -19.f};
    e.size = {4, 2, 6};
    e.rotation.z = 45;
    e.body = Body::Kinematic;
    e.velocity = {-90, 18, 7};
    e.angularVelocity = {0, 0, 720};
    e.locked = true;
    const float z = layer(), u = float(std::sqrt(.5));
    const Vec3 from{4, -6, z}, d{1, 1, 0};
    hit("locked collider ignores visual rotation", query.sphereCast(s, from, d, inf, .5f), 5 * u,
        {6.5f, -3.5f, z}, {6.5f, -3, z}, {0, -1, 0});
    e.rotateBody = true;
    // A centered approach to local -X. Velocity and spin have no role in a frozen query.
    hit("rotated rectangular face", query.sphereCast(s, from, d, inf, .5f), 8 * u - 2.5f,
        {8 - 2.5f * u, -2 - 2.5f * u, z}, {8 - 2 * u, -2 - 2 * u, z}, {-u, -u, 0});
    if (dimension != Dimension::Space)
        return;
    e.size = {2, 4, 6};
    e.rotation = {90, 90, 30};
    // Z30, X90, Y90 maps the basis to (1/2,0,-sqrt(3)/2),
    // (sqrt(3)/2,0,1/2) and (0,-1,0), respectively.
    auto basis = [](double x, double y, double z) -> Vec3 {
        const double v = std::sqrt(.75);
        return {float(.5 * x + v * y), float(-z), float(-v * x + .5 * y)};
    };
    e.position = {};
    hit("compound rotation vertex", query.sphereCast(s, basis(-6, 2.375, 3.5), basis(1, 0, 0), 5, 1.625f),
        3.5f, basis(-2.5, 2.375, 3.5), basis(-1, 2, 3), basis(-12. / 13, 3. / 13, 4. / 13));
}

void starts() {
    auto s = single();
    const float z = layer();
    hit("inside nearest face", query.sphereCast(s, {0, .75f, z}, right, 0, .25f), 0, {0, .75f, z}, {0, 1, z},
        up);
    hit("inside equidistant faces", query.sphereCast(s, {0, 0, z}, up, 0, 2), 0, {0, 0, z}, {1, 0, z}, right);
    if (dimension == Dimension::Space)
        hit("inside nearest back face", query.sphereCast(s, {0, 0, -.75f}, up, 0, .5f), 0, {0, 0, -.75f},
            {0, 0, -1}, {0, 0, -1});
    const Vec3 corner{-1.375f, 1.5f, z};
    for (float radius : {.625f, .75f})
        hit("outside center touching or intersecting a corner",
            query.sphereCast(s, corner, {-3, 4, 0}, 0, radius), 0, corner, {-1, 1, z}, {-.6f, .8f, 0});
    check(!query.sphereCast(s, corner, {-3, 4, 0}, inf, std::nextafter(.625f, 0.f)),
          "one float clear while separating");
    s.entities[0] = target(Collider::Sphere);
    hit("coincident centers", query.sphereCast(s, {0, 0, z}, {3, 4, 0}, 0, .75f), 0, {0, 0, z},
        {-.6f, -.8f, z}, {-.6f, -.8f, 0});
    hit("interior sphere center", query.sphereCast(s, {0, -.5f, z}, left, 0, .25f), 0, {0, -.5f, z},
        {0, -1, z}, {0, -1, 0});
    hit("positive radius below contact slop", query.sphereCast(s, {0, .5f, z}, right, 0, 0x1p-24f), 0,
        {0, .5f, z}, {0, 1, z}, up);
    hit("outward tangency at zero range", query.sphereCast(s, {2, 0, z}, right, 0, 1), 0, {2, 0, z},
        {1, 0, z}, right);
}

void conditioning() {
    const float z = layer(), huge = std::numeric_limits<float>::max();
    for (auto c : {Collider::Box, Collider::Sphere}) {
        auto s = single(c);
        for (float scale : {std::numeric_limits<float>::denorm_min(), 1e-27f, 1.f, 1e27f, huge})
            hit("direction scale invariance", query.sphereCast(s, {-5, 0, z}, {scale, 0, 0}, inf, .5f), 3.5f,
                {-1.5f, 0, z}, {-1, 0, z}, left);
        // A gap smaller than solver contact slop remains a positive query distance.
        s.entities[0].size = {.0625f, .0625f, .0625f};
        const float x = std::nextafter(.0625f, inf), gap = x - .0625f;
        check(!query.sphereCast(s, {x, 0, z}, left, 0, .03125f), "one float clear at zero range");
        hit("tiny positive clearance", query.sphereCast(s, {x, 0, z}, left, gap, .03125f), gap,
            {.0625f, 0, z}, {.03125f, 0, z}, right, 37, false, 1e-14);
    }
    // Cancellation in a squared-distance discriminant can collapse these
    // three distinct lines to a tangent. Compare the small contact offset
    // independently of the million-metre travel, which rounds to 1e6.
    const auto s = single(Collider::Sphere);
    const float y = std::nextafter(2.f, 0.f);
    const float chord = float(std::sqrt((2. - y) * (2. + y)));
    hit("distant near-graze", query.sphereCast(s, {-1e6f, y, z}, right, 1e6f, 1), 1e6f, {-chord, y, z},
        {-.5f * chord, .5f * y, z}, {-.5f * chord, .5f * y, 0});
    hit("distant tangent", query.sphereCast(s, {-1e6f, 2, z}, right, 1e6f, 1), 1e6f, {0, 2, z}, {0, 1, z},
        up);
    check(!query.sphereCast(s, {-1e6f, std::nextafter(2.f, inf), z}, right, inf, 1), "distant near-miss");
    check(!query.sphereCast(s, {huge, huge, z}, {-1, -1, 0}, inf, 1), "unrepresentable distance");
}

void filters() {
    Scene s;
    s.dimension = dimension;
    constexpr U group = 1u << 30, layerBit = 1u << 20;
    for (U id = 1; id <= 7; ++id) {
        auto e = target(Collider::Box, id);
        e.position.x = float(id) * 3;
        e.category = layerBit | 2;
        e.mask = group | 8;
        if (id == 1)
            e.enabled = false;
        if (id == 2)
            e.body = Body::None;
        if (id == 3)
            e.mask = 8;
        if (id == 4)
            e.category = 2;
        if (id == 5) {
            e.body = Body::Dynamic;
            e.sensor = true;
        }
        if (id == 6)
            e.body = Body::Kinematic;
        s.entities.push_back(e);
    }
    QueryFilter f;
    f.category = group;
    f.mask = layerBit;
    const float z = layer();
    auto cast = [&] { return query.sphereCast(s, {0, 0, z}, right, inf, .5f, f); };
    auto expect = [&](U id) {
        const float x = 3.f * id;
        hit("symmetric filter and eligibility", cast(), x - 1.5f, {x - 1.5f, 0, z}, {x - 1, 0, z}, left, id,
            id == 5);
    };
    expect(5);
    f.includeSensors = false;
    expect(6);
    f.ignore = 6;
    expect(7);
    f.includeSolids = false;
    check(!cast(), "exclude both kinds");
    f.includeSensors = true;
    expect(5);
    f.ignore = 5;
    check(!cast(), "ignore only eligible sensor");
    f.ignore = 0;
    f.includeSolids = true;
    f.mask = 0;
    check(!cast(), "empty query mask");
    f.mask = layerBit;
    f.category = 0;
    check(!cast(), "empty query category");
    f.category = group;
    std::reverse(s.entities.begin(), s.entities.end());
    expect(5);
}

void ties() {
    auto s = single();
    const float z = layer();
    s.entities.push_back(target(Collider::Sphere, 9));
    for (auto& e : s.entities)
        e.position.x = 100000;
    auto cast = [&] { return query.sphereCast(s, {0, 0, z}, right, inf, .5f); };
    for (int i = 0; i < 2; ++i) {
        hit("equal travel prefers smaller ID", cast(), 99998.5f, {99998.5f, 0, z}, {99999, 0, z}, left, 9);
        std::reverse(s.entities.begin(), s.entities.end());
    }
    // Both travel values round to 99998.5f, but the higher-ID box is
    // actually closer by 2^-23 metres. Compare before float conversion.
    s.entities.front().size.x = std::nextafter(2.f, inf);
    for (int i = 0; i < 2; ++i) {
        hit("distinct travel before rounding", cast(), 99998.5f, {99998.5f, 0, z}, {99999, 0, z}, left);
        std::reverse(s.entities.begin(), s.entities.end());
    }
    s.entities.pop_back();
    s.entities[0].size.x = std::nextafter(2.f, 0.f);
    check(!query.sphereCast(s, {0, 0, z}, right, 99998.5f, .5f),
          "range excludes travel rounding down to endpoint");
    hit("one endpoint float farther",
        query.sphereCast(s, {0, 0, z}, right, std::nextafter(99998.5f, inf), .5f), 99998.5f, {99998.5f, 0, z},
        {99999, 0, z}, left);
}

void boundaries() {
    const auto s = single();
    const float z = layer();
    const Vec3 o{-5, 0, z};
    for (float radius : {-1.f, inf, -inf, nanValue})
        check(!query.sphereCast(s, o, right, inf, radius), "invalid radius");
    for (float range : {-1.f, -inf, nanValue})
        check(!query.sphereCast(s, o, right, range, .5f), "invalid range");
    for (Vec3 d : {Vec3{}, Vec3{nanValue, 1, 0}, Vec3{1, inf, 0}})
        check(!query.sphereCast(s, o, d, inf, .5f), "invalid projected direction");
    for (Vec3 p : {Vec3{-inf, 0, 0}, Vec3{0, nanValue, 0}, Vec3{0, 0, inf}})
        check(!query.sphereCast(s, p, right, inf, .5f), "nonfinite origin");
    check(!query.sphereCast(s, {0, 0, z}, {}, 0, 1), "zero direction even when overlapping");
    if (dimension != Dimension::Space) {
        check(!query.sphereCast(s, {0, 0, z}, {0, 0, -3}, inf, 1), "no projected direction");
        for (float discarded : {1e30f, nanValue})
            hit("only projected direction matters", query.sphereCast(s, o, {1, 0, discarded}, inf, .5f), 3.5f,
                {-1.5f, 0, z}, {-1, 0, z}, left);
    } else {
        check(!query.sphereCast(s, o, {1, 0, nanValue}, inf, .5f), "nonfinite spatial direction");
    }
    // A 1/256 m descent over 2^19 m ends on the middle of the top face.
    // The axial speed is indistinguishable from one in double precision.
    const Vec3 shallow{-524288, 1.50390625f, z}, d{1, -0x1p-27f, 0};
    hit("near-parallel plane", query.sphereCast(s, shallow, d, inf, .5f), 524288, {0, 1.5f, z}, {0, 1, z},
        up);
    check(!query.sphereCast(s, shallow, d, std::nextafter(524288.f, 0.f), .5f), "near-parallel endpoint");
}

void zeroRadius() {
    const float z = layer();
    for (auto c : {Collider::Box, Collider::Sphere}) {
        auto s = single(c);
        s.entities[0].rotateBody = true;
        s.entities[0].rotation.z = 37;
        s.entities[0].sensor = true;
        for (Vec3 o : {Vec3{-4, .25f, z}, Vec3{.125f, 0, z}, Vec3{-4, 3, z}}) {
            const Vec3 d{4, -.25f, dimension == Dimension::Space ? 0.f : 12.f};
            const auto ray = query.raycast(s, o, d, inf);
            const auto cast = query.sphereCast(s, o, d, inf, 0);
            check(bool(ray) == (o.y < 3) && bool(ray) == bool(cast), "ray and radius-zero hit selection");
            if (ray && cast)
                check(cast->id == ray->id && cast->sensor == ray->sensor &&
                          cast->initialOverlap == (ray->distance == 0) &&
                          bits(cast->distance, ray->distance) && bits(cast->point, ray->point) &&
                          bits(cast->center, ray->point) && bits(cast->normal, ray->normal),
                      "bitwise radius-zero parity");
        }
        QueryFilter f;
        f.includeSensors = false;
        check(!query.sphereCast(s, {-4, 0, z}, right, inf, 0, f), "zero-radius filter");
    }
}

bool unchanged(const Physics& p, const Physics& q) {
    const auto& a = p.stats;
    const auto& b = q.stats;
    if (p.time() != q.time() || p.contacts.size() != q.contacts.size() || a.substeps != b.substeps ||
        a.sweepEvents != b.sweepEvents || a.angularSweeps != b.angularSweeps ||
        a.substepLimit != b.substepLimit || a.sweepLimit != b.sweepLimit || a.spinLimit != b.spinLimit ||
        a.angularSweepLimit != b.angularSweepLimit || a.fields.bodies != b.fields.bodies ||
        a.fields.contributions != b.fields.contributions || a.fields.limited != b.fields.limited ||
        a.fields.aggregateLimits != b.fields.aggregateLimits)
        return false;
    return std::equal(
        p.contacts.begin(), p.contacts.end(), q.contacts.begin(), [](const Contact& x, const Contact& y) {
            return x.a == y.a && x.b == y.b && x.sensor == y.sensor && x.pointCount == y.pointCount &&
                   bits(x.normal, y.normal) && bits(x.point, y.point) && bits(x.depth, y.depth) &&
                   bits(x.normalImpulse, y.normalImpulse);
        });
}
void frozenQueries() {
    Scene s;
    s.dimension = dimension;
    s.physics.hz = 64;
    s.physics.gravity = {0, -8, 0};
    s.physics.damping = 0;
    s.sampleTime = 1.25;
    Entity floor = target(Collider::Box, 7), load = target(Collider::Box, 8),
           sensor = target(Collider::Box, 9);
    floor.position = {0, -.5f, 0};
    floor.size = {8, 1, 6};
    load.position = {0, .5f, 0};
    load.size = {1, 1, 1};
    load.body = Body::Dynamic;
    sensor.position = {0, 2, 0};
    sensor.size = {4, 4, 4};
    sensor.sensor = true;
    s.entities = {floor, load, sensor};
    ForceField field;
    field.id = 1;
    field.kind = FieldKind::Directional;
    field.direction = {0, -1, 0};
    field.strength = 8;
    field.accelerationLimit = 2;
    s.fields.push_back(field);
    Physics p;
    check(p.advance(s, 1.5 / 64) == 1 && p.contacts.size() == 2 && p.stats.fields.limited == 1,
          "nonempty contact and field history");
    Physics control = p;
    Scene other = s;
    const auto saved = serializeScene(s);
    const Physics& frozen = p;
    const Scene& view = s;
    const float z = layer();
    const Vec3 o{0, 5, z}, down{0, -5, 0};
    for (int i = 0; i < 3; ++i) {
        hit("live frozen sensor", frozen.sphereCast(view, o, down, 10, .5f), .5f, {0, 4.5f, z}, {0, 4, z}, up,
            9, true);
        check(!frozen.sphereCast(view, o, up, inf, .5f), "frozen miss");
        check(!frozen.sphereCast(view, o, down, -1, .5f), "frozen invalid query");
        Scene moved = view;
        moved.entities.back().position.x = 100;
        hit("query uses current transform", frozen.sphereCast(moved, o, down, 10, .5f), 3.5f, {0, 1.5f, z},
            {0, 1, z}, up, 8);
    }
    check(unchanged(p, control) && serializeScene(s) == saved && s.sampleTime == 1.25,
          "queries preserve contact order, impulse bits, counters, clock and scene");
    check(p.advance(s, .5 / 64) == 1 && control.advance(other, .5 / 64) == 1 && unchanged(p, control) &&
              serializeScene(s) == serializeScene(other),
          "fractional tick survives queries");
}
} // namespace

int main() try {
    for (auto dim : {Dimension::Flat, Dimension::Layered, Dimension::Space}) {
        dimension = dim;
        principalAxes();
        roundedBox();
        sphereChords();
        scaledTangents();
        obliqueEndpoints();
        cardinalFaces();
        adjacentOrientations();
        orientations();
        starts();
        conditioning();
        filters();
        ties();
        boundaries();
        zeroRadius();
        frozenQueries();
    }
    std::cout << checks << " sphere cast QA checks and " << failures << " failures\n";
    return failures != 0;
} catch (const std::exception& e) {
    std::cerr << "FAIL sphere cast QA raised " << e.what() << '\n';
    return 1;
}
