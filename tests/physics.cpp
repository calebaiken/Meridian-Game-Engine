#include "engine/physics.hpp"
#include "engine/runtime.hpp"
#include "engine/collision.hpp"
#include <random>
#include <DirectXMath.h>
#include <numbers>
#include <utility>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace {
using namespace meridian;

int checks = 0;
void require(bool ok, const char* message) {
    ++checks;
    if (!ok)
        throw std::runtime_error(message);
}
void near(float measured, float expected, const char* message, float tolerance = 1e-4f) {
    if (!(std::abs(measured - expected) <= tolerance)) {
        std::cerr << "Measured " << measured << ", expected " << expected << '\n';
    }
    require(std::abs(measured - expected) <= tolerance, message);
}
Entity body(uint32_t id, Body type, Vec3 center, Collider collider = Collider::Box) {
    Entity e;
    e.id = id;
    e.position = center;
    e.body = type;
    e.collider = collider;
    e.restitution = 0;
    return e;
}
Scene scene(std::initializer_list<Entity> bodies) {
    Scene s;
    s.physics.gravity = {};
    s.physics.damping = 0;
    s.entities = bodies;
    return s;
}

void freeFall() {
    float previousError = 0;
    for (int hz : {30, 60, 120, 240}) {
        Scene s = scene({body(1, Body::Dynamic, {0, 10, 0})});
        s.physics.gravity = {0, -9.8f, 0};
        s.physics.hz = hz;
        Physics p;
        for (int i = 0; i < hz; ++i)
            p.step(s);
        const Entity& e = s.entities[0];
        const float error = 10 - 4.9f - e.position.y;
        near(e.velocity.y, -9.8f, "free-fall velocity");
        near(error, 4.9f / float(hz), "semi-implicit finite sum");
        if (previousError > 0)
            near(previousError / error, 2, "first-order convergence", 0.005f);
        previousError = error;
    }
    Scene s = scene({body(1, Body::Dynamic, {})});
    s.entities[0].velocity = {2, 0, 0};
    s.physics.damping = 1.25f;
    Physics p;
    for (int i = 0; i < 120; ++i)
        p.step(s);
    near(s.entities[0].velocity.x, 2 * std::exp(-1.25f), "exponential damping");
}

void clockTests() {
    auto replay = [](int fps) {
        Physics p;
        Scene s = scene({body(1, Body::Dynamic, {})});
        s.physics.gravity = {1, 2, 3};
        int ticks = 0;
        for (int i = 0; i < fps; ++i)
            ticks += p.advance(s, 1.0 / fps);
        require(ticks == 120, "fixed-step tick count");
        return s.entities[0].position.z;
    };
    require(replay(30) == replay(144), "frame partition changed replay");
    Scene s;
    Physics p;
    require(p.advance(s, -1) == 0 && p.advance(s, std::numeric_limits<double>::infinity()) == 0,
            "invalid frame interval");
    require(p.advance(s, 1) == 30, "catch-up bound");
    require(p.advance(s, 1.0 / 240) == 0, "partial tick");
    p.reset();
    require(p.advance(s, 1.0 / 240) == 0, "reset discarded fractional time");
    require(p.advance(s, 1.0 / 240) == 1, "fractional accumulation");
}

void fieldClock() {
    for (auto mode : {Dimension::Flat, Dimension::Layered, Dimension::Space})
        for (int solver = 0; solver < 3; ++solver) {
            Scene s = scene({body(1, Body::Dynamic, {})});
            s.dimension = mode;
            s.physics.hz = 8;
            s.physics.continuous = solver == 1;
            s.entities[0].rotateBody = solver == 2;
            Physics p;
            require(p.advance(s, .1875) == 1 && p.time() == .125 && !p.stats.fields.bodies,
                    "field clock did not advance through an empty scene");
            auto& f = s.fields.emplace_back();
            f.id = 1;
            f.kind = FieldKind::Directional;
            f.start = .1875f;
            f.strength = 8;
            // Half a tick remains accumulated. The field turns on halfway
            // through the next full simulation tick.
            Physics copy = p;
            Physics assigned;
            assigned = p;
            auto c = s, a = s;
            require(p.advance(s, .0625) == 1 && copy.advance(c, .0625) == 1 &&
                        assigned.advance(a, .0625) == 1,
                    "physics copy lost the fractional clock");
            const auto& e = s.entities[0];
            near(e.velocity.y, -.5f, "field activation during copied tick");
            near(e.position.y, -.0625f, "field applied before drift");
            require(p.time() == .25 && p.time() == copy.time() && p.time() == assigned.time() &&
                        e.velocity == c.entities[0].velocity && e.velocity == a.entities[0].velocity,
                    "copied elapsed times disagree");
            s.physics.hz = 4;
            s.physics.gravity.y = 2;
            s.physics.damping = 1;
            s.entities[0].size.y = .05f;
            p.step(s);
            near(e.velocity.y, -2 * std::exp(-.25f), "fields must precede gravity and world drag");
            require(p.time() == .5 && p.stats.fields.bodies == 1 && p.stats.fields.contributions == 1,
                    "substeps repeated the field");
            require(copy.time() == .25 && assigned.time() == .25, "clock state shared across copies");
            s.fields.clear();
            p.step(s);
            require(p.time() == .75 && !p.stats.fields.bodies && !p.stats.fields.contributions,
                    "inactive tick retained field telemetry");
            copy.reset();
            require(!copy.time() && !copy.stats.fields.bodies && !copy.stats.fields.limited,
                    "physics reset lost elapsed time origin");
            copy.step(c);
            require(copy.time() == .125 && !copy.stats.fields.contributions,
                    "physics reset did not rearm delayed field");
        }
}

void planes() {
    for (auto mode : {Dimension::Flat, Dimension::Layered, Dimension::Space}) {
        Scene s = scene(
            {body(1, Body::Dynamic, {0, 0, 6}, Collider::Sphere), body(2, Body::Static, {0.9f, 0, -3})});
        s.dimension = mode;
        s.entities[0].size.z = 0.01f;
        s.entities[0].velocity.z = 12;
        Physics p;
        p.step(s);
        if (mode == Dimension::Space) {
            near(s.entities[0].position.z, 6.1f, "active depth");
            require(p.contacts.empty(), "separated 3D bodies");
        } else {
            near(s.entities[0].position.z, 6, "visual z changed in planar mode");
            near(s.entities[0].position.x, -0.1f, "2D radius included visual depth");
            require(p.contacts.size() == 1, "planar contact missing");
        }
    }
}

void wallsAndContacts() {
    Scene s = scene({body(5, Body::Dynamic, {}), body(2, Body::Static, {0.85f, 0, 0}),
                     body(3, Body::Dynamic, {}), body(4, Body::None, {})});
    s.physics.hz = 30;
    s.entities[0].velocity = {30, 0, 0};
    s.entities[1].size.x = 0.01f;
    s.entities[1].velocity.x = -5;
    s.entities[2].enabled = false;
    s.entities[2].velocity.x = 4;
    Physics p;
    p.step(s);
    near(s.entities[0].position.x, 0.345f, "thin wall crossing");
    near(s.entities[0].velocity.x, 0, "static velocity leaked into collision");
    near(s.entities[2].position.x, 0, "disabled body moved");
    require(p.contacts.size() == 1, "substep contact deduplication");
    const Contact& c = p.contacts.front();
    require(c.a == 2 && c.b == 5 && c.depth > 0, "pair ID or penetration");
    near(c.normal.x, -1, "normal must point from lower ID to higher ID");
    p.reset();
    require(p.contacts.empty(), "reset contact buffer");
    s.entities[0].position.x = -5;
    p.step(s);
    require(p.contacts.empty(), "stale contacts persisted after separation");
}

void sphereGeometry() {
    Scene s = scene({body(1, Body::Static, {}), body(2, Body::Dynamic, {1.4f, 1.4f, 0}, Collider::Sphere)});
    s.entities[0].size = {2, 2, 2};
    Entity& ball = s.entities[1];
    Physics p;
    p.step(s);
    require(p.contacts.empty(), "false contact at a box corner");
    ball.position = {1.3f, 1.3f, 0};
    p.step(s);
    require(p.contacts.size() == 1, "sphere corner contact");
    near(p.contacts[0].normal.x, std::sqrt(0.5f), "corner normal");
    near(ball.position.y, 1 + std::sqrt(0.125f), "corner separation");
    ball.position = {0.6f, 0, 0};
    p.step(s);
    near(ball.position.x, 1.5f, "sphere escaped embedded center");
    ball.position = {-1.49f, 0, 0};
    ball.velocity = {5, 0, 0};
    ball.restitution = 0.8f;
    p.step(s);
    near(ball.velocity.x, -4, "sphere-first restitution");
}

void momentum() {
    Scene s = scene({body(1, Body::Dynamic, {-1, 0, 0}, Collider::Sphere),
                     body(2, Body::Dynamic, {0.01f, 0, 0}, Collider::Sphere)});
    auto& a = s.entities[0];
    auto& b = s.entities[1];
    b.mass = 3;
    a.velocity.x = 4;
    a.restitution = 1;
    Physics p;
    p.step(s);
    near(a.velocity.x, -2, "light body rebound");
    near(b.velocity.x, 2, "heavy body rebound");
    near(a.velocity.x + 3 * b.velocity.x, 4, "linear momentum");
    near(a.velocity.x * a.velocity.x + 3 * b.velocity.x * b.velocity.x, 16, "twice kinetic energy");
    b.position = a.position;
    b.velocity = a.velocity = {};
    p.step(s);
    near(std::abs(a.position.x - b.position.x), 1, "coincident centers");
}

void restingContacts() {
    Scene s = scene({body(1, Body::Static, {0, -0.5f, 0})});
    s.entities[0].size = {20, 1, 20};
    s.physics.gravity.y = -24;
    for (uint32_t i = 0; i < 10; ++i) {
        s.entities.push_back(body(i + 2, Body::Dynamic, {0, float(i) + 0.5f, 0}));
        s.entities.back().restitution = 0.4f;
    }
    Physics p;
    for (int i = 0; i < 600; ++i)
        p.step(s);
    require(p.contacts.size() == 10, "stack support contacts");
    near(p.contacts.front().normalImpulse, 10 * 24.f / 120, "full locked stack support load");
    near(s.entities.back().position.y, 9.5f, "stack drift");
    near(s.entities.back().velocity.y, 0, "resting chatter");
    s.entities.resize(2);
    s.entities.back().velocity.x = 5;
    for (int i = 0; i < 10; ++i)
        p.step(s);
    near(s.entities.back().velocity.x, 4, "Coulomb sliding friction");
}

void stackReactions() {
    // A remote oriented collider activates the rigid solver. Both solvers
    // must report the same load, including gravity along a reversed axis.
    for (bool remote : {false, true})
        for (int axis = 0; axis < 3; ++axis)
            for (float sign : {-1.f, 1.f}) {
                Scene s = scene({});
                s.physics.gravity[axis] = -sign * 9.81f;
                for (int i = 0; i < 3; ++i) {
                    auto& e = s.entities.emplace_back(body(i + 1, i ? Body::Dynamic : Body::Static, {}));
                    e.position[axis] = sign * (i - .5f);
                    e.friction = 0;
                }
                if (remote)
                    s.entities.emplace_back(body(4, Body::Static, {100, 0, 0})).rotateBody = true;
                Physics p;
                p.step(s);
                require(p.contacts.size() == 2, "two loaded interfaces");
                near(p.contacts[0].normalImpulse, 2 * 9.81f / 120, "floor carries both boxes", 1e-6f);
                near(p.contacts[1].normalImpulse, 9.81f / 120, "lower box carries upper box", 1e-6f);
            }
}

void kinematics() {
    Scene s = scene({body(1, Body::Kinematic, {}), body(2, Body::Dynamic, {1, 0, 0}),
                     body(3, Body::Static, {-0.9f, 0, 0})});
    s.entities[0].velocity.x = 3;
    s.physics.damping = 5;
    Physics p;
    p.step(s);
    require(p.contacts.size() == 2, "kinematic contacts");
    near(s.entities[0].position.x, 3.0f / 120, "kinematic prescribed path");
    near(s.entities[1].velocity.x, 3, "kinematic impulse transfer");
    near(s.entities[2].position.x, -0.9f, "static body moved");
}

void rayQueries() {
    Scene s = scene({body(4, Body::Static, {6, 0, 0}), body(2, Body::Dynamic, {3, 0, 0}, Collider::Sphere),
                     body(1, Body::Static, {1, 0, 0}), body(3, Body::None, {})});
    s.entities[2].enabled = false;
    Physics p;
    auto hit = p.raycast(s, {}, {10, 0, 0}, 20);
    require(hit && hit->id == 2, "nearest active hit");
    near(hit->distance, 2.5f, "direction normalization");
    near(hit->normal.x, -1, "sphere normal");
    for (float scale : {std::numeric_limits<float>::min(), std::numeric_limits<float>::max()}) {
        auto scaled = p.raycast(s, {}, {scale, 0, 0}, 20);
        require(scaled && scaled->id == 2 && scaled->distance == 2.5f, "scale-independent sphere ray");
    }
    require(!p.raycast(s, {}, {1, 0, 0}, 2.49f), "ray exceeded range");
    require(!p.raycast(s, {}, {}, 10), "zero direction");
    hit = p.raycast(s, {8, 0, 0}, {-1, 0, 0}, 3);
    require(hit && hit->id == 4, "negative box ray");
    near(hit->point.x, 6.5f, "box entry point");
    near(hit->normal.x, 1, "box outward normal");
    hit = p.raycast(s, {3, 0, 0}, {0, 1, 0}, 0);
    require(hit && hit->distance == 0 && hit->normal.y == -1, "ray inside volume");
    require(!p.raycast(s, {0, 0, 1}, {1, 0, 0}, 20), "parallel outside slab");
    require(!p.raycast(s, {-10000, 0.51f, 0}, {1, 0, 0}, 20000), "distant miss rounded to tangent");
    s.dimension = Dimension::Layered;
    hit = p.raycast(s, {0, 0, 1}, {1, 0, 6}, 20);
    require(hit && hit->id == 2 && hit->point.z == 1, "layered ray projection");
}

void collisionFilters() {
    constexpr uint32_t high = 1u << 30;
    for (auto mode : {Dimension::Flat, Dimension::Layered, Dimension::Space})
        for (int solver = 0; solver < 3; ++solver)
            for (int reject = 0; reject < 3; ++reject) {
                Scene s = scene(
                    {body(8, Body::Dynamic, {-1.1f, 0, 0}, Collider::Sphere), body(2, Body::Static, {})});
                s.dimension = mode;
                s.physics.continuous = solver == 2;
                auto& mover = s.entities[0];
                auto& wall = s.entities[1];
                mover.velocity.x = 24;
                mover.category = high | 4;
                mover.mask = reject == 1 ? 1 : 2;
                wall.rotateBody = solver == 1;
                wall.category = 2;
                wall.mask = reject == 2 ? 0 : high;
                Physics p;
                p.step(s);
                require(p.contacts.size() == (reject ? 0u : 1u), "asymmetric collision mask");
                near(mover.position.x, reject ? -.9f : -1.f, "masked wall displacement");
                near(mover.velocity.x, reject ? 24.f : 0.f, "masked wall impulse");
                require(p.stats.sweepEvents == (solver == 2 && !reject ? 1u : 0u),
                        "masked collision spent an impact slot");
            }

    Scene s = scene({body(1, Body::Static, {1, 0, 0}), body(2, Body::Static, {2, 0, 0}),
                     body(3, Body::Static, {4, 0, 0}, Collider::Sphere)});
    s.entities[0].mask = 0;
    s.entities[1].category = high;
    s.entities[1].mask = 2;
    s.entities[1].sensor = true;
    s.entities[1].rotateBody = true;
    s.entities[1].rotation.z = 45;
    Physics p;
    auto ray = [&](QueryFilter filter) { return p.raycast(s, {}, {1, 0, 0}, 10, filter); };
    const auto hit = p.raycast(s, {}, {1, 0, 0}, 10);
    require(hit && hit->sensor && hit->id == 2, "default ray sensor eligibility");
    near(hit->distance, 2 - std::sqrt(.5f), "rotated sensor ray distance");
    const auto solid = ray({.includeSensors = false});
    require(solid && solid->id == 3 && !solid->sensor, "solid-only ray");
    require(!ray({.category = 4, .mask = high}) && !ray({.mask = 0}) &&
                !ray({.ignore = 2, .includeSolids = false}),
            "query membership and exclusions");
    require(ray({.category = 2, .mask = high, .includeSolids = false}).has_value(), "sensor-only ray");
    const auto saved = serializeScene(s);
    auto restored = parseScene(saved);
    require(restored.entities[0].mask == 0 && restored.entities[1].category == high &&
                restored.entities[1].mask == 2 && restored.entities[1].sensor,
            "sensor schema round trip");
}

void sensorGeometry() {
    for (auto mode : {Dimension::Flat, Dimension::Layered, Dimension::Space}) {
        Scene s = scene({body(9, Body::Static, {}), body(2, Body::Static, {.8f, .8f, 0}, Collider::Sphere),
                         body(7, Body::Kinematic, {-.8f, -.8f, 0}, Collider::Sphere)});
        s.dimension = mode;
        auto& area = s.entities[0];
        area.size = {4, .1f, 1};
        area.rotation.z = 45;
        area.rotateBody = area.sensor = true;
        area.category = 2;
        area.mask = 1;
        if (mode != Dimension::Space)
            area.position.z = 10;
        Physics p;
        auto hits = p.overlaps(s, 9, {.includeSolids = false});
        require(hits.size() == 2 && hits[0].a == 2 && hits[1].a == 7 && hits[0].sensor && hits[1].sensor,
                "ordered static and kinematic overlap queries");
        require(p.contacts.empty() && p.overlaps(s, 9, {.includeSensors = false}).empty() &&
                    p.overlaps(s, 9, {.ignore = 7}).size() == 1 && p.overlaps(s, 42).empty(),
                "overlap filtering or query side effect");
        p.step(s);
        require(p.contacts.size() == 1 && p.contacts[0].a == 7 && p.contacts[0].b == 9 &&
                    p.contacts[0].sensor && p.contacts[0].normalImpulse == 0,
                "static pair raised automatic event");
        require(p.contactsFor(s, 7, {.mask = 2}).size() == 1 && p.contactsFor(s, 9, {.mask = 2}).empty() &&
                    p.contactsFor(s, 9, {.includeSolids = false}).size() == 1 &&
                    p.contactsFor(s, 7, {.ignore = 9}).empty(),
                "contact query must filter the other body");
        area.mask = 0;
        require(p.overlaps(s, 7).empty(), "overlap ignored mask update");
        area.mask = 1;
        area.rotation.z = -45;
        require(p.overlaps(s, 9).empty(), "rotated sensor used broad-phase geometry");
        area.enabled = false;
        require(p.overlaps(s, 9).empty(), "disabled sensor query");
    }
}

void passiveSensors() {
    // A spinning trigger alone must not select a different solver, change
    // adaptive subdivision or absorb any part of an existing support load.
    for (int solver = 0; solver < 3; ++solver) {
        Scene reference = scene({body(1, Body::Static, {0, -.5f, 0}), body(2, Body::Dynamic, {0, .5f, 0})});
        reference.physics.gravity.y = -9.81f;
        reference.physics.angularDamping = 0;
        reference.physics.continuous = solver == 2;
        reference.entities[0].size = {20, 1, 20};
        reference.entities[1].rotateBody = solver == 1;
        reference.entities[1].velocity.x = 4;
        auto observed = reference;
        auto& sensor = observed.entities.emplace_back(body(3, Body::Dynamic, {0, .5f, 0}));
        sensor.sensor = sensor.rotateBody = true;
        sensor.size = {4, 4, 4};
        sensor.angularVelocity.z = 120;
        auto& remote = observed.entities.emplace_back(body(4, Body::Kinematic, {100, 0, 0}));
        remote.sensor = true;
        remote.size = {.01f, .01f, .01f};
        remote.velocity.x = 6000;
        Physics a, b;
        a.step(reference);
        b.step(observed);
        require(a.stats.substeps == b.stats.substeps && a.stats.sweepEvents == b.stats.sweepEvents &&
                    !b.stats.substepLimit && !b.stats.sweepLimit,
                "sensor changed solid integration");
        require(b.contacts.size() == 3 && b.contacts[1].sensor && b.contacts[2].sensor &&
                    b.contacts[1].normalImpulse == 0 && b.contacts[2].normalImpulse == 0,
                "sensor exerted impulse");
        near(b.contacts[0].normalImpulse, a.contacts.at(0).normalImpulse, "sensor diverted support load",
             1e-6f);
        near(observed.entities[2].velocity.y, -9.81f / 120, "dynamic sensor gravity");
        near(observed.entities[2].rotation.z, 1, "dynamic sensor free spin");
        observed.entities.resize(2);
        require(serializeScene(reference) == serializeScene(observed), "sensor changed a solid trajectory");
    }
}

void sensorCrossings() {
    Scene s = scene({body(1, Body::Dynamic, {-10, 0, 0}, Collider::Sphere), body(2, Body::Static, {})});
    s.physics.continuous = true;
    s.physics.maxSubsteps = 1;
    s.entities[0].size = {.1f, .1f, .1f};
    s.entities[0].velocity.x = 6000;
    s.entities[0].restitution = 1;
    s.entities[1].size = {.002f, 5, 5};
    // Cross a dense row twice, then a sensor behind the starting point.
    // No part of the reflected path reaches the sensor behind the wall.
    for (int i = 0; i < 82; ++i) {
        const float x = i < 80 ? -9.f + i * .1f : (i == 80 ? -20.f : 6.f);
        auto& zone = s.entities.emplace_back(body(i + 3, Body::Static, {x, 0, 0}));
        zone.sensor = zone.rotateBody = true;
        zone.rotation.z = 30;
        zone.size = {.002f, 1, 1};
    }
    Physics p;
    p.step(s);
    require(p.stats.sweepEvents == 1 && !p.stats.sweepLimit, "sensors spent sweep budget");
    require(p.contacts.size() == 82 && p.contacts.back().b == 83 &&
                p.contactsFor(s, 1, {.includeSolids = false}).size() == 81,
            "blocked or reflected sensor path");
    require(p.overlaps(s, 1).empty(), "instantaneous query retained a crossing");
    near(s.entities[0].velocity.x, -6000, "sensor interrupted rebound");
    near(s.entities[0].position.x, -40.102f, "sensor consumed sweep time");
}

void angularCrossings() {
    // A 90 degree turn with both endpoint poses clear. The old fixed-frame
    // sweep missed every one of these combinations, including rotating solids.
    for (const auto dim : {Dimension::Flat, Dimension::Layered, Dimension::Space})
        for (bool sensor : {true, false})
            for (auto shape : {Collider::Sphere, Collider::Box}) {
                const float x = 1.5f / std::sqrt(2.f);
                auto s = scene({body(1, Body::Kinematic, {}), body(2, Body::Dynamic, {x, x, 0}, shape)});
                s.dimension = dim;
                s.physics.continuous = true;
                s.physics.maxSubsteps = 1;
                auto& bar = s.entities[0];
                auto& target = s.entities[1];
                bar.sensor = sensor;
                bar.rotateBody = true;
                bar.size = {4, .02f, .1f};
                bar.angularVelocity.z = 10800;
                target.size = {.1f, .1f, .1f};
                target.restitution = 1;
                target.friction = bar.friction = 0;
                if (dim != Dimension::Space)
                    target.position.z = 17;
                Physics p;
                require(p.overlaps(s, 1).empty(), "angular fixture starts touching");
                p.step(s);
                require(p.contacts.size() == 1 && p.contacts.front().sensor == sensor,
                        "rotating bar missed target");
                require(p.stats.angularSweeps > 0 && !p.stats.angularSweepLimit && !p.stats.sweepLimit &&
                            p.stats.sweepEvents == (sensor ? 0u : 1u),
                        "angular crossing budget");
                const auto& hit = p.contacts.front();
                // Contact begins when the target's support in the face normal
                // reaches the arm's upper face. Solve this scalar equation
                // independently of the conservative advancement.
                double lo = 0, hi = std::numbers::pi / 4;
                for (int k = 0; k < 48; ++k) {
                    auto angle = .5 * (lo + hi);
                    auto c = std::cos(angle), sn = std::sin(angle);
                    const double radius = shape == Collider::Sphere ? .05 : .05 * (c + sn);
                    if (x * (c - sn) > radius + .01)
                        lo = angle;
                    else
                        hi = angle;
                }
                const double c = std::cos(hi), sn = std::sin(hi);
                const double arm = x * (c + sn) + (shape == Collider::Sphere ? 0 : .05 * (c - sn));
                const float impulse = sensor ? 0.f : float(2 * arm * 60 * std::numbers::pi);
                near(hit.normal.x, float(-sn), "rotating face normal X", 2e-6f);
                near(hit.normal.y, float(c), "rotating face normal Y", 2e-6f);
                near(hit.normalImpulse, impulse, "speed at rotating contact", .002f);
                near(target.velocity.x, -float(sn) * impulse, "rotating impulse X", .002f);
                near(target.velocity.y, float(c) * impulse, "rotating impulse Y", .002f);
                near(bar.rotation.z, 90, "spin trajectory split at contact");
                if (sensor)
                    require(target.position.x == x && target.position.y == x && p.overlaps(s, 1).empty(),
                            "angular sensor changed a trajectory or cached an overlap");
            }
}

void angularControls() {
    for (float offset : {-.0002f, .0002f}) {
        const float distance = std::hypot(2.f, .01f) + .05f + offset;
        Scene s =
            scene({body(1, Body::Kinematic, {}), body(2, Body::Static, {distance, 0, 0}, Collider::Sphere)});
        auto& bar = s.entities[0];
        bar.rotateBody = bar.sensor = true;
        bar.size = {4, .02f, .1f};
        bar.rotation.z = -30;
        bar.angularVelocity.z = 7200;
        s.entities[1].size = {.1f, .1f, .1f};
        s.physics.continuous = true;
        Physics p;
        p.step(s);
        require(p.contacts.size() == (offset < 0 ? 1u : 0u) && !p.stats.angularSweepLimit,
                "rotating corner grazing threshold");
    }
    // An arbitrary non-principal free spin uses the energy-based speed
    // envelope, with the same integration for trial and committed poses.
    Scene s = scene({body(1, Body::Dynamic, {}), body(2, Body::Static, {1, 1, 0}, Collider::Sphere)});
    s.physics.angularDamping = 0;
    s.physics.continuous = true;
    s.entities[0].size = {4, .02f, .08f};
    s.entities[0].angularVelocity = {20, 5, 10800};
    s.entities[0].rotateBody = s.entities[0].sensor = true;
    s.entities[1].size = {.2f, .2f, .2f};
    Physics p;
    p.step(s);
    require(p.contacts.size() == 1 && !p.stats.angularSweepLimit && !p.stats.spinLimit,
            "asymmetric rotating box missed sphere");
    s.entities[0].collider = Collider::Sphere;
    p.step(s);
    require(p.stats.angularSweeps == 0, "sphere spin triggered angular sweep");
}

void angularLimits() {
    // Repeated near misses over 100 turns with drifting centers exceed
    // the per-pair search limit. No overlap should be manufactured.
    for (bool sensor : {true, false}) {
        auto s =
            scene({body(1, Body::Kinematic, {}), body(2, Body::Dynamic, {2.05025f, 0, 0}, Collider::Sphere)});
        auto& bar = s.entities[0];
        bar.rotateBody = true;
        bar.sensor = sensor;
        bar.size = {4, .02f, .1f};
        bar.rotation.z = -30;
        bar.angularVelocity.z = 36000;
        s.entities[1].size = {.1f, .1f, .1f};
        s.entities[1].velocity.y = .001f;
        s.physics.hz = 1;
        s.physics.continuous = true;
        s.physics.maxSubsteps = 1;
        Physics p;
        p.step(s);
        require(p.contacts.empty() && !p.stats.sweepLimit && !p.stats.sweepEvents &&
                    p.stats.angularSweepLimit,
                "angular limit did not bound repeated near misses");
        if (sensor)
            near(s.entities[1].position.y, .001f, "sensor limit held solid motion", 1e-8f);
        else
            require(s.entities[1].position.y < .001f,
                    "solid angular limit failed to hold unsupported travel");
    }
}

void advancedSchemaAndForces() {
    Scene s = scene({body(1, Body::Dynamic, {}), body(2, Body::Static, {3, 0, 0})});
    auto& a = s.entities[0];
    auto& p = s.physics;
    require(!a.rotateBody && p.maxSubsteps == 16 && !p.continuous, "legacy defaults");
    a.rotateBody = true;
    a.angularVelocity = {10, 20, 30};
    p.angularDamping = .4f;
    p.continuous = true;
    p.maxSubsteps = 37;
    const auto serial = serializeScene(s);
    auto restored = parseScene(serial);
    require(serializeScene(restored) == serial && restored.entities[0].rotateBody &&
                restored.entities[0].angularVelocity.y == 20 && restored.physics.maxSubsteps == 37 &&
                restored.physics.continuous && restored.physics.angularDamping == .4f,
            "rigid settings round trip");
    auto rejected = [](const std::string& data) {
        try {
            (void)parseScene(data);
            return false;
        } catch (const std::exception&) {
            return true;
        }
    };
    require(rejected(R"({"version":1,"entities":[],"physics":{"maxSubsteps":0}})") &&
                rejected(R"({"version":1,"entities":[],"physics":{"maxSubsteps":129}})") &&
                rejected(R"({"version":1,"entities":[],"physics":{"angularDamping":-0.1}})") &&
                rejected(R"({"version":1,"entities":[],"physics":{"continuous":1}})") &&
                rejected(R"({"version":1,"entities":[{"id":1,"angularVelocity":[1,2]}]})"),
            "invalid dynamics settings");
    Physics solver;
    a.angularVelocity = {};
    a.size = {2, 4, 6};
    a.mass = 3;
    require(solver.applyImpulse(s, 1, {0, 6, 0}, Vec3{2, 0, 0}), "point impulse accepted");
    near(a.velocity.y, 2, "linear impulse");
    // Izz = 3 (2^2 + 4^2) / 12 = 5 kg m^2. Delta Lz = 12 N m s.
    constexpr float deg = 180 / std::numbers::pi_v<float>;
    near(a.angularVelocity.z, 2.4f * deg, "off-center angular impulse");
    require(solver.applyTorque(s, 1, {0, 0, -24}, .5f), "torque accepted");
    near(a.angularVelocity.z, 0, "opposing torque cancels angular impulse");
    require(solver.applyForce(s, 1, {0, -12, 0}, .5f), "center force applied");
    near(a.velocity.y, 0, "center force integration");
    near(a.angularVelocity.z, 0, "center impulse induces no spin");
    require(!solver.applyImpulse(s, 2, {1, 1, 1}) && !solver.applyForce(s, 1, {1, 1, 1}, -1) &&
                !solver.applyTorque(s, 7, {1, 2, 3}, 1) &&
                !solver.applyImpulse(s, 1, {std::numeric_limits<float>::quiet_NaN(), 0, 0}),
            "invalid force or immovable body accepted");
    a.rotation.z = 90;
    solver.applyAngularImpulse(s, 1, {1, 0, 0});
    near(a.angularVelocity.x, deg / 10, "inverse inertia transformed to world frame");
    a.size = {2, 2, 2};
    a.collider = Collider::Sphere;
    a.mass = 2;
    a.angularVelocity = {};
    solver.applyAngularImpulse(s, 1, {0, 0, .8f});
    near(a.angularVelocity.z, deg, "solid sphere inertia");
    a.angularVelocity = {4, 7, 0};
    a.velocity.z = 12;
    s.dimension = Dimension::Layered;
    solver.applyAngularImpulse(s, 1, {3, 2, .8f});
    near(a.angularVelocity.z, .8f * deg, "solid disk inertia");
    near(a.angularVelocity.x, 4, "planar impulse altered locked angle");
    near(a.velocity.z, 12, "planar impulse altered visual depth");
    a.rotateBody = false;
    require(!solver.applyAngularImpulse(s, 1, {0, 0, 1}), "rotation lock ignores torque");
}

void freeSpin() {
    using namespace DirectX;
    Scene s = scene({body(1, Body::Dynamic, {})});
    auto& e = s.entities.front();
    e.rotateBody = true;
    e.size = {1, 2, 3};
    e.rotation = {37, -13, 16};
    e.angularVelocity = {-151, 270, 135};
    s.physics.angularDamping = 0;
    // Independent reference uses the renderer's matrix convention.
    auto state = [&] {
        auto m =
            XMMatrixRotationRollPitchYaw(XMConvertToRadians(e.rotation.x), XMConvertToRadians(e.rotation.y),
                                         XMConvertToRadians(e.rotation.z));
        auto v = e.angularVelocity;
        auto omega = XMVectorSet(v.x, v.y, v.z, 0) * (XM_PI / 180);
        auto local = XMVector3TransformNormal(omega, XMMatrixTranspose(m));
        auto moment = XMVector3TransformNormal(local * XMVectorSet(13 / 12.f, 10 / 12.f, 5 / 12.f, 0), m);
        return std::pair{moment, .5f * XMVectorGetX(XMVector3Dot(omega, moment))};
    };
    Physics solver;
    auto [L0, E0] = state();
    float errorL = 0, errorE = 0;
    for (int j = 0; j < 12000; ++j) {
        solver.step(s);
        auto [l, energy] = state();
        errorL = std::max(errorL, XMVectorGetX(XMVector3Length(l - L0) / XMVector3Length(L0)));
        errorE = std::max(errorE, std::abs(energy - E0) / E0);
    }
    std::cout << "100 s free spin, max relative momentum error " << errorL << ", energy error " << errorE
              << '\n';
    require(errorL < 1e-4f && errorE < 1e-4f, "free asymmetric rigid body drift");
    e.collider = Collider::Sphere;
    e.angularVelocity = {0, 0, 120};
    s.physics.angularDamping = 1.25f;
    for (int j = 0; j < 120; ++j)
        solver.step(s);
    near(e.angularVelocity.z, 120 * std::exp(-1.25f), "angular damping", .001f);
    e.rotation = {15, 25, 0};
    e.angularVelocity = {1, 2, -90};
    e.body = Body::Kinematic;
    for (auto mode : {Dimension::Flat, Dimension::Layered}) {
        s.dimension = mode;
        e.rotation.z = 0;
        for (int j = 0; j < 120; ++j)
            solver.step(s);
        near(e.rotation.z, -90, "kinematic angular velocity");
        near(e.rotation.x, 15, "planar tilt preserved");
        near(e.angularVelocity.y, 2, "planar spin mask");
    }
    s.dimension = Dimension::Space;
    e.rotation = {80, 0, 0};
    e.angularVelocity = {20, 0, 0};
    for (int j = 0; j < 120; ++j)
        solver.step(s);
    near(e.rotation.x, 100, "pitch pole continuity", .002f);
    near(e.rotation.y, 0, "spurious yaw at pitch pole");
}

void orientedContacts() {
    constexpr float c = .70710678f;
    for (auto mode : {Dimension::Flat, Dimension::Layered, Dimension::Space}) {
        Scene s = scene(
            {body(1, Body::Static, {}), body(2, Body::Dynamic, {-c * .5f, c * .5f, 0}, Collider::Sphere)});
        s.dimension = mode;
        Entity& plate = s.entities[0];
        auto& ball = s.entities[1];
        if (mode != Dimension::Space)
            ball.position.z = 81;
        plate.size = {4, .2f, 1};
        plate.rotation.z = 45;
        plate.rotateBody = true;
        Physics solver;
        solver.step(s);
        require(solver.contacts.size() == 1, "rotated plate missed ball");
        auto& hit = solver.contacts[0];
        near(hit.normal.x, -c, "oriented normal X");
        near(hit.normal.y, c, "oriented normal Y");
        near(hit.depth, .1f, "box ball penetration");
        near(ball.position.x, -.6f * c, "oriented separation");
        if (mode != Dimension::Space)
            near(ball.position.z, 81, "layer depth changed on collision");
        ball.enabled = false;
        auto ray = solver.raycast(s, {0, -2, 0}, {0, 9, 0}, 3);
        require(ray && ray->id == 1, "oriented ray miss");
        near(ray->distance, 2 - .1f / c, "rotated ray entry");
        near(ray->normal.x, c, "rotated outward ray normal");
        near(ray->normal.y, -c, "rotated outward ray normal Y");
        require(!solver.raycast(s, {0, -2, 0}, {0, 1, 0}, 1), "rotated ray exceeds limit");
        auto inside = solver.raycast(s, {}, {0, 1, 0}, 0);
        require(inside && inside->distance == 0 && inside->normal.y == -1, "rotated ray starts inside");
    }
    Scene s = scene({body(1, Body::Static, {}), body(2, Body::Dynamic, {})});
    auto& a = s.entities[0];
    auto& b = s.entities[1];
    a.rotateBody = b.rotateBody = true;
    a.size = {4, .2f, 5};
    a.rotation = {23, 32, 16};
    using namespace DirectX;
    auto r =
        XMMatrixRotationRollPitchYaw(XMConvertToRadians(23), XMConvertToRadians(32), XMConvertToRadians(16));
    XMFLOAT3 n;
    XMStoreFloat3(&n, XMVector3TransformNormal(XMVectorSet(0, 1, 0, 0), r));
    b.position = {.55f * n.x, .55f * n.y, .55f * n.z};
    b.rotation = a.rotation;
    Physics solver;
    solver.step(s);
    require(solver.contacts.size() == 1 && solver.contacts.front().pointCount == 4, "full 3D face manifold");
    auto& contact = solver.contacts[0];
    near(contact.normal.x, n.x, "pitch/yaw/roll X");
    near(contact.normal.y, n.y, "pitch/yaw/roll Y");
    near(contact.normal.z, n.z, "pitch/yaw/roll Z");
    near(contact.depth, .05f, "3D face penetration");

    a.rotation = {};
    a.size = b.size = {4, .3f, .4f};
    // These first two slender boxes overlap on all six face axes. Only the
    // edge cross products separate them. The second placement touches on edges.
    b.position = {.173882f, 1.31423f, -.557148f};
    b.rotation = {22.7918f, 55.0357f, -40.9966f};
    solver.step(s);
    require(solver.contacts.empty(), "edge separating axis ignored");
    b.position = {.877017f, .0505631f, -.477088f};
    b.rotation = {81.9301f, -50.35f, 54.4776f};
    solver.step(s);
    require(solver.contacts.size() == 1 && solver.contacts[0].pointCount == 1, "edge pair closest point");
    near(solver.contacts[0].depth, .281542f, "cross-axis edge depth");
    near(solver.contacts[0].normal.y, .993014f, "edge normal");
}

void rigidStacks() {
    for (auto mode : {Dimension::Flat, Dimension::Space})
        for (bool ccd : {false, true}) {
            Scene s = scene({body(1, Body::Static, {0, -.5f, 0})});
            s.dimension = mode;
            s.physics.continuous = ccd;
            s.physics.gravity.y = -9.81f;
            s.physics.angularDamping = 0;
            s.entities[0].size = {50, 1, 50};
            for (int i = 0; i < 10; ++i) {
                auto& e =
                    s.entities.emplace_back(body(uint32_t(i + 2), Body::Dynamic, {0, float(i) + .5f, 0}));
                e.rotateBody = true;
                e.restitution = .5f;
            }
            Physics solver;
            for (int k = 0; k < 1200; ++k)
                solver.step(s);
            auto& top = s.entities.back();
            require(solver.contacts.size() == 10, "resting patch count");
            near(top.position.y, 9.5f, "stack drift after 10 s");
            near(top.velocity.y, 0, "resting stack velocity");
            near(top.angularVelocity.z, 0, "resting patch spun");
            auto& first = solver.contacts.front();
            require(first.pointCount == (mode == Dimension::Space ? 4u : 2u), "resting patch geometry");
            near(first.normalImpulse, 10 * 9.81f / 120, "stack load transmitted to support");
            s.entities.resize(2);
            auto& ball = s.entities.back();
            ball.collider = Collider::Sphere;
            ball.velocity.x = 7;
            for (int k = 0; k < 120; ++k)
                solver.step(s);
            // Sliding stops at v0 / (1 + I / (m R^2)).
            float expected = mode == Dimension::Space ? 5.f : 14.f / 3;
            near(ball.velocity.x, expected, "sliding to pure rolling");
            near(ball.angularVelocity.z * std::numbers::pi_v<float> / 180, -expected / .5f,
                 "no-slip angular rate");
        }
}
void rigidImpact() {
    for (auto mode : {Dimension::Flat, Dimension::Layered, Dimension::Space}) {
        Scene s =
            scene({body(1, Body::Dynamic, {-.8f, .75f, 0}, Collider::Sphere), body(2, Body::Dynamic, {})});
        s.dimension = mode;
        s.physics.continuous = true;
        s.physics.hz = 60;
        s.physics.angularDamping = 0;
        auto& ball = s.entities[0];
        auto& block = s.entities[1];
        ball.rotateBody = block.rotateBody = true;
        ball.size = {.5f, .5f, .5f};
        ball.velocity.x = 4;
        ball.friction = block.friction = 0;
        ball.restitution = 1;
        block.size = {1, 2, 1};
        block.mass = 2;
        Physics p;
        p.step(s);
        constexpr float iz = 10.f / 12;
        constexpr float impulse = 8.f / (1 + .5f + .75f * .75f / iz);
        require(p.stats.sweepEvents == 1 && p.contacts.size() == 1, "eccentric swept impact");
        near(p.contacts[0].normalImpulse, impulse, "effective mass at off-center impact");
        near(block.velocity.x, impulse / 2, "rotating block momentum");
        float spin = block.angularVelocity.z * std::numbers::pi_v<float> / 180;
        near(spin, -.75f * impulse / iz, "impact torque");
        // The initial .05 m gap closes after 3/4 of this 60 Hz tick.
        near(block.rotation.z, block.angularVelocity.z / 240, "angular travel after impact");
        near(ball.velocity.x + 2 * block.velocity.x, 4, "total linear momentum");
        near(-.75f * ball.velocity.x + iz * spin, -3, "total world angular momentum");
        near(ball.velocity.x * ball.velocity.x + 2 * block.velocity.x * block.velocity.x + iz * spin * spin,
             16, "twice kinetic energy for elastic rigid impact");
    }
}
void offsetStacks() {
    for (auto mode : {Dimension::Flat, Dimension::Space}) {
        Scene s = scene({body(1, Body::Static, {0, -.5f, 0})});
        s.dimension = mode;
        s.physics.gravity.y = -9.81f;
        s.physics.angularDamping = 0;
        s.entities[0].size = {16, 1, 16};
        for (int i = 0; i < 5; ++i) {
            Vec3 center = {(i % 2) * .01f, i + .5f, 0};
            s.entities.emplace_back(body(i + 2, Body::Dynamic, center)).rotateBody = true;
        }
        Physics p;
        float maxSpeed = 0, maxHeightError = 0;
        for (int k = 0; k < 1200; ++k) {
            p.step(s);
            for (int i = 0; i < 5; ++i) {
                const auto& e = s.entities[i + 1];
                maxSpeed = std::max(maxSpeed, std::abs(e.velocity.y));
                maxHeightError = std::max(maxHeightError, std::abs(e.position.y - (i + .5f)));
            }
        }
        std::cout << (mode == Dimension::Space ? "3D" : "2D") << " 10 s offset stack, maximum height error "
                  << maxHeightError << " m, vertical speed " << maxSpeed << " m/s\n";
        require(maxHeightError < 1e-4f && maxSpeed < 1e-4f, "offset stack stability");
        require(p.contacts.size() == 5, "five loaded offset interfaces");
        near(p.contacts.front().normalImpulse, 5 * 9.81f / 120, "offset stack support load");

        // Move one box just beyond the supporting edge while another rests
        // on the same floor. Compression alone cannot hold the first box up.
        s.entities.resize(3);
        s.entities[1].position = {8.1f, .5f, 0};
        s.entities[2].position = {0, .5f, 0};
        for (int k = 0; k < 30; ++k)
            p.step(s);
        require(s.entities[1].rotation.z < -1 && s.entities[1].position.y < .5f,
                "overhanging box was artificially supported");
        near(s.entities[2].position.y, .5f, "separate resting contact disturbed");
    }
}
void sweptContacts() {
    for (auto mode : {Dimension::Flat, Dimension::Space}) {
        for (auto collider : {Collider::Box, Collider::Sphere}) {
            Scene s = scene({body(8, Body::Dynamic, {-10, 0, 0}, collider), body(2, Body::Static, {})});
            s.dimension = mode;
            s.physics.continuous = true;
            s.physics.maxSubsteps = 1;
            auto& moving = s.entities[0];
            auto& barrier = s.entities[1];
            moving.size = {.1f, .1f, .1f};
            moving.velocity.x = 6000;
            barrier.size = {.002f, 8, 8};
            Physics solver;
            solver.step(s);
            require(solver.stats.substeps == 1 && solver.stats.sweepEvents == 1 && !solver.stats.sweepLimit,
                    "thin barrier required multiple substeps");
            near(moving.position.x, -.051f, "continuous pass through thin wall");
            near(moving.velocity.x, 0, "continuous stop");
            near(solver.contacts.at(0).normal.x, -1, "swept ID ordering");
            moving.position = {-10, 0, 0};
            moving.velocity.x = 6000;
            barrier.rotateBody = true;
            barrier.rotation.z = 30;
            moving.friction = barrier.friction = 0;
            solver.step(s);
            require(solver.stats.sweepEvents == 1 && solver.contacts.size() == 1, "rotated swept wall");
            float c = std::sqrt(.75f);
            near(solver.contacts[0].normal.x, -c, "rotated TOI normal");
            near(moving.velocity.x * c + moving.velocity.y * .5f, 0, "impact stopped normal speed", .001f);
            near(moving.velocity.x * .5f - moving.velocity.y * c, 3000, "frictionless tangential speed",
                 .001f);
        }
        Scene s = scene({body(1, Body::Dynamic, {-10, 0, 0}, Collider::Sphere),
                         body(2, Body::Dynamic, {10, 0, 0}, Collider::Sphere)});
        s.dimension = mode;
        s.physics.continuous = true;
        s.physics.maxSubsteps = 1;
        s.entities[0].velocity.x = 6000;
        s.entities[1].velocity.x = -6000;
        s.entities[0].restitution = 1;
        Physics solver;
        solver.step(s);
        near(s.entities[0].velocity.x, -6000, "crossing spheres rebound");
        near(s.entities[0].position.x, -41, "preserve remaining motion after impact");
        near(s.entities[1].position.x, 41, "symmetric rebound");
        s.entities[1].body = Body::Static;
        s.entities[1].collider = Collider::Box;
        s.entities[1].position = {};
        s.entities[0].position = {-10, 1.0005f, 0};
        s.entities[0].velocity.x = 6000;
        solver.step(s);
        require(solver.contacts.empty() && !solver.stats.sweepEvents, "swept corner false positive");
        s.entities[0].position = {-10, .9f, 0};
        solver.step(s);
        require(solver.stats.sweepEvents == 1 && solver.contacts.size() == 1, "swept corner missed");
        near(solver.contacts[0].normal.x, .6f, "swept corner feature X");
        near(solver.contacts[0].normal.y, -.8f, "swept corner feature Y");
    }
    Scene s = scene({body(3, Body::Dynamic, {}, Collider::Sphere), body(1, Body::Static, {-1, 0, 0}),
                     body(2, Body::Static, {1, 0, 0})});
    s.entities[0].size = {.2f, .2f, .2f};
    s.entities[0].velocity.x = 170;
    s.entities[0].restitution = 1;
    s.entities[1].size.x = s.entities[2].size.x = .1f;
    s.physics.hz = 30;
    s.physics.continuous = true;
    Physics p;
    p.step(s);
    require(p.stats.sweepEvents == 3 && p.contacts.size() == 2, "multiple impacts in one tick");
    near(s.entities[0].position.x, -17.f / 30, "remaining travel after three impacts");
    near(s.entities[0].velocity.x, -170, "multiple rebounds");
    s.entities[0].velocity.x = 25000;
    p.step(s);
    require(p.stats.sweepEvents == 64 && p.stats.sweepLimit && std::abs(s.entities[0].position.x) < .851f,
            "sweep budget response");
    s.physics.continuous = false;
    s.physics.maxSubsteps = 3;
    p.step(s);
    require(p.stats.substeps == 3 && p.stats.substepLimit, "adaptive translation limit");
}
void rigidRuntime() {
    Scene s = scene({body(1, Body::Dynamic, {-2, 0, 0}, Collider::Sphere), body(2, Body::Static, {})});
    s.entities[0].rotateBody = true;
    s.entities[0].velocity.x = 1000;
    s.physics.continuous = true;
    Runtime runtime;
    std::vector<ContactEvent> events;
    runtime.onContact = [&](Scene&, const ContactEvent& event) { events.push_back(event); };
    runtime.step(s);
    runtime.step(s);
    runtime.physics.applyImpulse(s, 1, {-10, 0, 0});
    runtime.step(s);
    runtime.step(s);
    require(events.size() >= 3 && events[0].phase == ContactPhase::Enter &&
                events[1].phase == ContactPhase::Stay && events.back().phase == ContactPhase::Exit,
            "continuous contact lifecycle");
    near(events[0].contact.normalImpulse, 1000, "runtime impulse propagation");
    near(events[0].contact.point.x, -.5f, "runtime manifold location");
    auto replay = [](int fps) {
        Scene s =
            scene({body(2, Body::Dynamic, {-.8f, .75f, 0}, Collider::Sphere), body(1, Body::Dynamic, {})});
        s.physics.continuous = true;
        s.entities[1].size = {1, 2, 1};
        s.entities[1].rotateBody = true;
        s.entities[0].velocity.x = 8;
        Runtime runtime;
        for (int i = 0; i < fps; ++i)
            runtime.advance(s, 1. / fps);
        return serializeScene(s);
    };
    require(replay(30) == replay(144), "rigid runtime frame partition");
}

void numericalGeometry() {
    using namespace meridian::dynamics;
    std::mt19937 gen(4511);
    std::uniform_real_distribution<float> sample(-1, 1);
    auto random = [&]() { return sample(gen); };
    int overlaps = 0, swept = 0;
    double maxPenetration = 0;
    for (int dim : {2, 3})
        for (int i = 0; i < 20000; ++i) {
            auto make = [&](uint32_t id, bool ball) {
                auto e = body(id, Body::Dynamic, {random() * 2, random() * 2, random() * 2},
                              ball ? Collider::Sphere : Collider::Box);
                e.rotateBody = true;
                e.rotation = {random() * 180, random() * 180, random() * 180};
                e.size = {1.1f + random(), 1.1f + random(), 1.1f + random()};
                e.velocity = {random() * 10, random() * 10, random() * 10};
                return State(e, id, dim);
            };
            State a = make(1, i % 4 == 0 || i % 4 == 1), b = make(2, i % 4 == 1 || i % 4 == 2);
            Patch ab, ba;
            bool hit = manifold(a, b, dim, ab);
            if (hit != manifold(b, a, dim, ba))
                throw std::runtime_error("overlap depends on shape order");
            if (hit) {
                ++overlaps;
                if (ab.count < 1 || ab.count > 8 || std::abs(ab.depth - ba.depth) > 1e-7 ||
                    norm2(ab.normal + ba.normal) > 1e-12)
                    throw std::runtime_error("inconsistent contact geometry");
                a.position -= ab.normal * (ab.depth + 1e-6);
                Patch moved;
                if (manifold(a, b, dim, moved))
                    throw std::runtime_error("separating displacement too short");
            } else {
                const double t = impactTime(a, b, dim, 1), tr = impactTime(b, a, dim, 1);
                if (t != tr && std::abs(t - tr) > 1e-10)
                    throw std::runtime_error("impact time depends on input order");
                if (t == miss) {
                    // Sampled check only, not a proof of no missed impacts.
                    for (int k = 1; k <= 20; k++) {
                        a.position += a.velocity * .05;
                        b.position += b.velocity * .05;
                        Patch late;
                        if (manifold(a, b, dim, late))
                            throw std::runtime_error("missed sampled impact");
                    }
                } else {
                    ++swept;
                    a.position += a.velocity * t;
                    b.position += b.velocity * t;
                    Patch exact;
                    if (!manifold(a, b, dim, exact))
                        throw std::runtime_error("false swept hit");
                    maxPenetration = std::max(maxPenetration, exact.depth);
                }
            }
        }
    require(overlaps > 1000 && swept > 1000 && maxPenetration < 1e-6,
            "geometry coverage or impact precision");
    std::cout << "40,000 shape pairs. " << overlaps << " overlaps, " << swept
              << " swept hits, max impact depth " << maxPenetration << " m\n";
}
void rigidBenchmark() {
    Scene s;
    auto& floor = s.entities.emplace_back(body(1, Body::Static, {0, -.5f, 0}));
    floor.size = {100, 1, 100};
    for (int i = 0; i < 128; ++i) {
        auto& e = s.entities.emplace_back(
            body(i + 2, Body::Dynamic, {float((i % 16) - 8) * 3, .5f, float((i / 16) - 4) * 3}));
        e.rotation.y = float((i * 23) % 360);
        e.rotateBody = true;
    }
    Physics p;
    for (int i = 0; i < 120; ++i)
        p.step(s);
    using Clock = std::chrono::steady_clock;
    std::vector<double> ms(600);
    for (auto& t : ms) {
        auto start = Clock::now();
        p.step(s);
        t = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    }
    require(p.contacts.size() == 128, "rotated benchmark contact count");
    std::sort(ms.begin(), ms.end());
    std::cout << "128 oriented boxes on one floor, 600 ticks. Median " << (ms[299] + ms[300]) * .5
              << " ms, p95 " << ms[569] << " ms per tick\n";
}

void angularBenchmark() {
    Scene s = scene({});
    s.physics.continuous = true;
    for (int i = 0; i < 128; ++i) {
        auto& arm = s.entities.emplace_back(body(i * 2 + 1, Body::Kinematic, {10.f * i, 0, 0}));
        arm.rotateBody = arm.sensor = true;
        arm.size = {4, .02f, .1f};
        arm.angularVelocity.z = 7200;
        auto& target =
            s.entities.emplace_back(body(i * 2 + 2, Body::Static, {10.f * i + 1.5f, 0, 0}, Collider::Sphere));
        target.size = {.1f, .1f, .1f};
    }
    Physics p;
    using Clock = std::chrono::steady_clock;
    std::vector<double> ms;
    ms.reserve(600);
    for (int k = 0; k < 720; ++k) {
        for (int i = 0; i < 128; ++i)
            s.entities[2 * i].rotation.z = -30;
        const auto start = Clock::now();
        p.step(s);
        const double elapsed = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        if (k >= 120)
            ms.push_back(elapsed);
        if (p.contacts.size() != 128 || p.stats.angularSweepLimit || p.stats.angularSweeps != 128)
            throw std::runtime_error("angular benchmark missed an interaction");
    }
    std::sort(ms.begin(), ms.end());
    std::cout << "128 rotating sensors crossing spheres, 600 ticks. Median " << (ms[299] + ms[300]) * .5
              << " ms, p95 " << ms[569] << " ms per tick\n";
}

void benchmark() {
    Scene s;
    uint32_t id = 1;
    for (int x = -32; x < 32; ++x)
        for (int z = -16; z < 16; ++z)
            s.entities.push_back(body(id++, Body::Static, {float(x), -0.5f, float(z)}));
    for (int x = -24; x < 24; x += 3)
        for (int z = -12; z < 12; z += 3)
            s.entities.push_back(body(id++, Body::Dynamic, {float(x), 0.5f, float(z)}));
    Physics p;
    for (int i = 0; i < 240; ++i)
        p.step(s);
    using Clock = std::chrono::steady_clock;
    std::vector<double> ms(1200);
    for (auto& sample : ms) {
        auto begin = Clock::now();
        p.step(s);
        sample = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
    }
    require(p.contacts.size() == 128, "benchmark contact count");
    std::sort(ms.begin(), ms.end());
    std::cout << "128 resting boxes and 2048 tiles, 1200 ticks. Median " << (ms[599] + ms[600]) * 0.5
              << " ms, p95 " << ms[1139] << " ms per tick\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        freeFall();
        clockTests();
        fieldClock();
        planes();
        wallsAndContacts();
        sphereGeometry();
        momentum();
        restingContacts();
        stackReactions();
        kinematics();
        rayQueries();
        collisionFilters();
        sensorGeometry();
        passiveSensors();
        sensorCrossings();
        angularCrossings();
        angularControls();
        angularLimits();
        advancedSchemaAndForces();
        freeSpin();
        orientedContacts();
        rigidStacks();
        offsetStacks();
        rigidImpact();
        sweptContacts();
        rigidRuntime();
        numericalGeometry();
        if (argc == 2 && std::string_view(argv[1]) == "--benchmark") {
            benchmark();
            rigidBenchmark();
            angularBenchmark();
        }
        std::cout << checks << " physics checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Physics check failed: " << e.what() << '\n';
        return 1;
    }
}
