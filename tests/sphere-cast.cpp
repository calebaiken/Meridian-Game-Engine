#include "engine/physics.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace meridian;
int checks = 0;
constexpr Vec3 right{1, 0, 0};
constexpr float infinity = std::numeric_limits<float>::infinity();
constexpr float nanValue = std::numeric_limits<float>::quiet_NaN();

void require(bool pass, const char* message) {
    ++checks;
    if (!pass)
        throw std::runtime_error(message);
}
void near(Vec3 a, Vec3 b, const char* message) {
    require(std::hypot(a.x - b.x, a.y - b.y, a.z - b.z) < 2e-6, message);
}
Scene single(Dimension dim, Collider collider = Collider::Box) {
    Scene scene;
    scene.dimension = dim;
    auto& target = scene.entities.emplace_back();
    target.id = 6;
    target.body = Body::Static;
    target.collider = collider;
    return scene;
}

void roundedFeatures(Dimension dim) {
    Physics p;
    auto scene = single(dim);
    const bool spatial = dim == Dimension::Space;
    const float z = spatial ? .75f : 73.f;
    const Vec3 start{-3, spatial ? .75f : .6875f, z};
    const float radius = spatial ? .375f : .3125f;
    // Unit cube corner offsets (-1,2,2)/8 have length 3/8.
    // The disk touches a square corner with offsets (-4,3)/16.
    const float distance = spatial ? 2.375f : 2.25f;
    auto hit = p.sphereCast(scene, start, right, distance, radius);
    require(hit && hit->id == 6 && !hit->initialOverlap && !hit->sensor && hit->distance == distance,
            "rounded feature at exact travel limit");
    near(hit->normal, spatial ? Vec3{-1.f / 3, 2.f / 3, 2.f / 3} : Vec3{-.8f, .6f, 0}, "feature normal");
    near(hit->center, {distance - 3, start.y, z}, "center at contact");
    near(hit->point, {-.5f, .5f, spatial ? .5f : z}, "target surface point");
    require(!p.sphereCast(scene, start, right, std::nextafter(distance, 0.f), radius),
            "travel limit one float short");
    if (spatial)
        require(!p.sphereCast(scene, {-3, .8125f, .8125f}, right, 8, radius),
                "expanded box corner lies outside the rounded solid");

    const float gap = std::nextafter(.75f, 1.f) - .75f;
    const Vec3 close{-.75f - gap, 0, 0};
    require(!p.sphereCast(scene, close, right, 0, .25f), "query never inflates a near miss to solver slop");
    hit = p.sphereCast(scene, close, right, gap, .25f);
    require(hit && !hit->initialOverlap && hit->distance == gap, "resolve gap below solver tolerance");
    hit = p.sphereCast(scene, {-.75f, 0, 0}, {-1, 0, 0}, 0, .25f);
    require(hit && hit->initialOverlap && hit->distance == 0, "initial touch moving away");
    hit = p.sphereCast(scene, {}, {0, 1, 0}, 0, .25f);
    require(hit && hit->initialOverlap && hit->normal == right && hit->point == Vec3{.5f, 0, 0},
            "inside box chooses positive local X on ties");
    hit = p.sphereCast(scene, {.125f, -.375f, 0}, right, 0, .5f);
    require(hit && hit->initialOverlap && hit->point == Vec3{.125f, -.5f, 0} && hit->normal == Vec3{0, -1, 0},
            "inside box chooses nearest face");
}

void roundAndRotated(Dimension dim) {
    Physics p;
    auto scene = single(dim, Collider::Sphere);
    auto& e = scene.entities[0];
    e.body = Body::Dynamic;
    e.velocity = {730, -13, 94};
    e.angularVelocity = {10, 90, 75};
    e.size = {2, 1, dim == Dimension::Space ? 3.f : .125f};
    e.rotateBody = true;
    auto hit = p.sphereCast(scene, {-3, .75f, 0}, right, 3, .25f);
    require(hit && hit->distance == 3 && hit->normal == Vec3{0, 1, 0} && hit->point == Vec3{0, .5f, 0},
            "frozen round collider tangent");
    require(!p.sphereCast(scene, {-3, std::nextafter(.75f, 1.f), 0}, right, 8, .25f),
            "tangent outer control");
    hit = p.sphereCast(scene, {}, {0, 1, 0}, 0, .25f);
    require(hit && hit->initialOverlap && hit->normal == Vec3{0, -1, 0} && hit->point == Vec3{0, -.5f, 0},
            "coincident centers use opposite direction");
    // A 5:12:13 triangle makes the normal perpendicular to the cast.
    // A normalized-direction quadratic can round this tangent into a miss.
    e.size = {2, 2, 2};
    for (float scale : {0x1p-120f, 1.f, 0x1p120f}) {
        const Vec3 start{-2.75f, -2.375f, 0}, heading{5 * scale, 12 * scale, 0};
        hit = p.sphereCast(scene, start, heading, 3.25f, .625f);
        require(hit && hit->distance == 3.25f, "exact oblique tangent at endpoint");
        near(hit->center, {-1.5f, .625f, 0}, "oblique tangent center");
        near(hit->normal, {-12.f / 13, 5.f / 13, 0}, "oblique tangent normal");
        require(!p.sphereCast(scene, start, heading, std::nextafter(3.25f, 0.f), .625f),
                "oblique tangent beyond endpoint");
        require(!p.sphereCast(scene, start, heading, 7, std::nextafter(.625f, 0.f)),
                "one-float miss beyond oblique tangent");
    }
    e.collider = Collider::Box;
    e.size = {4, 1, 1};
    e.rotation.z = 90;
    hit = p.sphereCast(scene, {-4, 0, 0}, right, 3.25f, .25f);
    require(hit && hit->distance == 3.25f, "rotated narrow face controls clearance");
    near(hit->normal, {-1, 0, 0}, "rotated box normal");
    near(hit->point, {-.5f, 0, 0}, "rotated box surface point");
    e.rotation = {45, 0, 0};
    if (dim == Dimension::Space) {
        hit = p.sphereCast(scene, {0, 2, -2}, {0, -1, 1}, 3, .25f);
        require(hit && std::abs(hit->distance - (std::sqrt(8.) - .75)) < 1e-6, "pitched face distance");
        near(hit->normal, {0, .70710678f, -.70710678f}, "pitched face normal");
    } else {
        hit = p.sphereCast(scene, {-4, 0, 93}, {1, 0, nanValue}, 10, .25f);
        require(hit && hit->distance == 1.75f && hit->point.z == 93 && hit->center.z == 93,
                "planar mode projects direction before normalization");
    }
}

void quarterTurns(Dimension dim) {
    Physics p;
    auto scene = single(dim);
    auto& box = scene.entities.front();
    box.rotateBody = true;
    box.size = {2, 2, 2};
    const Vec3 left{-1, 0, 0};
    for (float angle : {-720.f, -270.f, -180.f, -90.f, 0.f, 90.f, 180.f, 270.f, 360.f, 450.f, 999990.f}) {
        for (Vec3 angles : {Vec3{0, 0, angle}, Vec3{angle, -90, 180}, Vec3{270, angle, 90}}) {
            box.rotation = angles;
            auto sphere = p.sphereCast(scene, {5, 1.5f, 0}, left, 4, .5f);
            require(sphere && sphere->distance == 4 && sphere->center == Vec3{1, 1.5f, 0} &&
                        sphere->point == Vec3{1, 1, 0} && sphere->normal == Vec3{0, 1, 0},
                    "quarter-turn box tangent reaches the first edge");
            require(!p.sphereCast(scene, {5, 1.5f, 0}, left, std::nextafter(4.f, 0.f), .5f),
                    "quarter-turn tangent one float beyond range");
            const auto ray = p.raycast(scene, {5, 1, 0}, left, 4);
            const auto cast = p.sphereCast(scene, {5, 1, 0}, left, 4, 0);
            require(ray && cast && ray->distance == 4 && ray->distance == cast->distance &&
                        ray->point == Vec3{1, 1, 0} && ray->point == cast->point &&
                        ray->normal == cast->normal,
                    "zero-radius query and ray agree along a rotated face");
        }
    }
    // The two neighboring angles change which side of the edge is grazed.
    box.rotation = {0, 0, std::nextafter(180.f, 0.f)};
    const auto before = p.sphereCast(scene, {5, 1.5f, 0}, left, 10, .5f);
    box.rotation.z = std::nextafter(180.f, infinity);
    const auto after = p.sphereCast(scene, {5, 1.5f, 0}, left, 10, .5f);
    require(before && before->distance > 4.999f && before->distance < 5.001f && after &&
                after->distance > 3.999f && after->distance < 4,
            "adjacent orientations retain genuine shallow crossings");
}

void scaledEndpoints(Dimension dim) {
    Physics p;
    auto scene = single(dim, Collider::Sphere);
    auto& target = scene.entities.front();
    target.size = {2, 2, 2};
    const Vec3 start{-1.9375f, -1.375f, 0};
    // All five headings are exact multiples of the same 8:15:17 direction.
    for (float factor : {1.f, 372183.f, 1.f + 3 * 0x1p-20f, 372183.f * 0x1p90f, 372183.f * 0x1p-149f}) {
        const Vec3 heading{8 * factor, 15 * factor, 0};
        const auto hit = p.sphereCast(scene, start, heading, 2.125f, .0625f);
        require(hit && hit->distance == 2.125f && hit->center == Vec3{-.9375f, .5f, 0},
                "common direction factors preserve the tangent");
        require(!p.sphereCast(scene, start, heading, 10, std::nextafter(.0625f, 0.f)),
                "one float below tangency stays clear");
        const auto larger = p.sphereCast(scene, start, heading, 2.125f, std::nextafter(.0625f, infinity));
        require(larger && larger->distance < 2.125f, "one float above tangency enters earlier");
    }
    for (Collider shape : {Collider::Box, Collider::Sphere}) {
        target.collider = shape;
        // Two distinct failure modes. Rounding 25/24 first loses the first
        // endpoint. A scaled norm can round the length 221 up by one ULP.
        const auto endpoint = [&](Vec3 origin, Vec3 heading, float limit) {
            const auto hit = p.sphereCast(scene, origin, heading, limit, .5f);
            require(hit && hit->distance == limit && hit->center == Vec3{-1.5f, 0, 0},
                    "exact oblique range endpoint");
            require(!p.sphereCast(scene, origin, heading, std::nextafter(limit, 0.f), .5f),
                    "one float before oblique range endpoint");
        };
        endpoint({-3.375f, -.546875f, 0}, {24, 7, 0}, 1.953125f);
        endpoint({-4.9375f, -.328125f, 0}, {220, 21, 0}, 3.453125f);
    }
}

void grazingPrecision(Dimension dim) {
    Physics p;
    auto scene = single(dim, Collider::Sphere);
    scene.entities.front().size = {2, 2, 2};
    // Perpendicular vectors (9797,396) and (-396,9797) both have length
    // 9805. The tangent occurs at a parameter of 1/256 on the raw line.
    const float radius = 9805.f / 256 - 1;
    const Vec3 origin{-39.81640625f, 36.72265625f, 0}, heading{9797, 396, 0};
    const float travel = radius + 1;
    auto hit = p.sphereCast(scene, origin, heading, travel, radius);
    require(hit && hit->distance == travel && hit->center == Vec3{-396.f / 256, 9797.f / 256, 0},
            "large primitive heading preserves an exact tangent");
    require(!p.sphereCast(scene, origin, heading, 50, std::nextafter(radius, 0.f)),
            "one radius float below large tangent");
    hit = p.sphereCast(scene, origin, heading, travel, std::nextafter(radius, infinity));
    require(hit && hit->distance < travel, "one radius float above large tangent");
    if (dim == Dimension::Space) {
        // Off-plane separation squared is smaller than an ULP of the
        // squared radius. A blanket grazing tolerance would turn this into a hit.
        constexpr float z = 0x1p-32f;
        require(!p.sphereCast(scene, {-1.9375f, -1.375f, z}, {8, 15, 0}, 10, .0625f),
                "oblique tangent separated along Z");
        require(!p.sphereCast(scene, {-3, 1.5f, z}, right, 10, .5f), "axial tangent separated along Z");
        require(!p.sphereCast(scene, {0, 1.5f, z}, right, 0, .5f), "initial tangency separated along Z");
    }
}

void queryContract() {
    Physics p;
    Scene scene = single(Dimension::Space);
    const Vec3 start{-3, 0, 0};
    for (float scale : {std::numeric_limits<float>::denorm_min(), 1.f, std::numeric_limits<float>::max()}) {
        auto hit = p.sphereCast(scene, start, {scale, 0, 0}, infinity, .25f);
        require(hit && hit->distance == 2.25f, "scale-independent travel in metres");
    }
    auto far = p.sphereCast(scene, {-0x1p80f, 0, 0}, right, infinity, .25f);
    require(far && far->center == Vec3{-.75f, 0, 0} && far->point == Vec3{-.5f, 0, 0},
            "target-relative hit survives distant origin");
    auto end = p.sphereCast(scene, {-2, 0, 0}, {3.3f, 0, 0}, .9f, .6f);
    require(end && end->distance == .9f, "non-power-of-two scaled direction preserves the range endpoint");
    require(!p.sphereCast(scene, {-2, 0, 0}, {3.3f, 0, 0}, std::nextafter(.9f, 0.f), .6f),
            "non-power-of-two scaled direction respects the range limit");
    for (float invalid : {-1.f, nanValue, infinity})
        require(!p.sphereCast(scene, start, right, 4, invalid), "invalid radius");
    for (float invalid : {-1.f, nanValue})
        require(!p.sphereCast(scene, start, right, invalid, .25f), "invalid range");
    require(!p.sphereCast(scene, start, {}, 4, .25f) &&
                !p.sphereCast(scene, start, {1, 0, infinity}, 4, .25f) &&
                !p.sphereCast(scene, {nanValue, 0, 0}, right, 4, .25f),
            "invalid line");
    for (Vec3 origin : {start, Vec3{}, Vec3{-2, 2, 0}}) {
        auto ray = p.raycast(scene, origin, right, 8);
        auto cast = p.sphereCast(scene, origin, right, 8, 0);
        require(bool(ray) == bool(cast), "point probe classification");
        if (ray)
            require(cast->id == ray->id && cast->distance == ray->distance && cast->normal == ray->normal &&
                        cast->point == ray->point && cast->center == ray->point &&
                        cast->sensor == ray->sensor && cast->initialOverlap == (ray->distance == 0),
                    "point probe ray identity");
    }
}

void filteringAndState() {
    Physics p;
    auto scene = single(Dimension::Space);
    scene.entities.resize(2, scene.entities.front());
    scene.entities[1].id = 2;
    scene.entities[1].sensor = true;
    scene.entities[1].body = Body::Kinematic;
    p.step(scene);
    require(p.contacts.size() == 1 && p.contacts[0].sensor, "existing sensor history");
    const double time = p.time();
    const auto query = [&](QueryFilter f = {}) {
        auto hit = p.sphereCast(scene, {-65536, 0, 0}, right, infinity, .25f, f);
        return hit ? hit->id : 0u;
    };
    require(query() == 2, "lower ID wins equal travel");
    std::reverse(scene.entities.begin(), scene.entities.end());
    require(query() == 2, "order-independent ties");
    auto& sensor = scene.entities[0];
    sensor.position.x = 1.f / 1024;
    require(query() == 6, "distinct distances compare before rounding to float");
    sensor.position.x = -1;
    sensor.category = 4;
    sensor.mask = 2;
    QueryFilter f;
    f.includeSensors = false;
    require(query(f) == 6, "solid only");
    f.includeSensors = true;
    f.includeSolids = false;
    f.category = 2;
    f.mask = 4;
    require(query(f) == 2, "sensor only with mutual acceptance");
    f.category = 1;
    require(query(f) == 0, "target mask rejection");
    f.category = 2;
    f.mask = 1;
    require(query(f) == 0, "probe mask rejection");
    f.mask = 4;
    f.ignore = 2;
    require(query(f) == 0, "ignored ID");
    sensor.enabled = false;
    require(query() == 6, "disabled target skipped");
    require(p.time() == time && p.contacts.size() == 1 && p.contacts[0].sensor && p.stats.substeps == 1,
            "query leaves solver time, statistics and contacts alone");
}
} // namespace

int main() {
    try {
        for (auto dim : {Dimension::Flat, Dimension::Layered, Dimension::Space}) {
            roundedFeatures(dim);
            roundAndRotated(dim);
            quarterTurns(dim);
            scaledEndpoints(dim);
            grazingPrecision(dim);
        }
        queryContract();
        filteringAndState();
        std::cout << checks << " sphere cast checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Sphere cast check failed after " << checks << " checks: " << e.what() << '\n';
        return 1;
    }
}
