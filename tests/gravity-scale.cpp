#include "engine/physics.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>

namespace {
using namespace meridian;
enum class Solver { Locked, Rotating, Continuous };
int checks = 0;

void require(bool ok, const char* what) {
    ++checks;
    if (!ok)
        throw std::runtime_error(what);
}
void near(double actual, double expected, const char* what, double tolerance = 2e-6) {
    const bool ok = std::abs(actual - expected) <= tolerance;
    if (!ok)
        std::cerr << what << " measured " << actual << ", expected " << expected << '\n';
    require(ok, what);
}
Scene world(Dimension dim, Solver solver) {
    Scene s;
    s.dimension = dim;
    s.physics.gravity = {0, -16, 0};
    s.physics.hz = 64;
    s.physics.damping = s.physics.angularDamping = 0;
    s.physics.iterations = 32;
    s.physics.continuous = solver == Solver::Continuous;
    return s;
}
Entity& add(Scene& s, Solver solver, Body body, float scale) {
    auto& e = s.entities.emplace_back();
    e.id = uint32_t(s.entities.size());
    e.body = body;
    e.gravityScale = scale;
    e.rotateBody = solver != Solver::Locked;
    e.friction = e.restitution = 0;
    return e;
}

// Change scale without resetting the solver. A capped local field adds
// 8 m/s² along X independently of the global acceleration and body mass.
void editBetweenTicks(Dimension dim, Solver solver) {
    Scene s = world(dim, solver);
    s.physics.gravity = {4, -16, 8};
    s.physics.damping = .75f;
    auto& field = s.fields.emplace_back();
    field.id = 1;
    field.kind = FieldKind::Directional;
    field.radius = 64;
    field.direction = {1, 0, 0};
    field.strength = 48;
    field.accelerationLimit = 8;
    for (Body kind :
         {Body::Dynamic, Body::Dynamic, Body::Static, Body::Kinematic, Body::None, Body::Dynamic}) {
        auto& e = add(s, solver, kind, -10);
        e.position = {float(e.id) * 6, 0, 3};
        e.velocity = {1, -2, 3};
        e.mass = float(e.id);
    }
    s.entities[0].locked = true;
    s.entities[1].sensor = true;
    s.entities[5].enabled = false;
    Physics p;
    for (float scale : {1.f, -10.f, 0.f, .25f, 10.f, -.5f, 0.f, 1.f}) {
        s.entities[0].gravityScale = scale;
        s.entities[1].gravityScale = -scale;
        const auto before = s.entities;
        p.step(s);
        require(p.stats.fields.bodies == 2 && p.stats.fields.limited == 2, "field accounting");
        for (size_t j = 0; j < before.size(); ++j) {
            const auto& e = s.entities[j];
            require(e.gravityScale == before[j].gravityScale, "step changed an authored scale");
            for (int i = 0; i < 3; ++i) {
                const bool active = i < 2 || dim == Dimension::Space;
                double v = before[j].velocity[i];
                if (active && j < 2) {
                    const double fieldAcceleration = i == 0 ? 8 : 0;
                    const double a = fieldAcceleration + s.physics.gravity[i] * e.gravityScale;
                    v = (v + a / 64) * std::exp(-.75 / 64);
                }
                const double drift = active && (j < 2 || e.body == Body::Kinematic) ? v / 64 : 0;
                near(e.velocity[i], v, "scaled acceleration, field and drag");
                near(e.position[i], before[j].position[i] + drift, "active axes and prescribed motion");
            }
        }
    }
}

// One binary32 product rounds to 1. Its exact binary64 value is 1 - 2^-46.
// Cancellation with the initial velocity exposes premature float rounding.
void precision(Dimension dim, Solver solver) {
    Scene s = world(dim, solver);
    s.physics.gravity = {1 + 0x1p-23f, 0, 0};
    add(s, solver, Body::Dynamic, 1 - 0x1p-23f).velocity.x = -1.f / 64;
    Physics p;
    p.step(s);
    if (solver == Solver::Locked)
        near(s.entities[0].velocity.x, 0, "locked precision", 0x1p-52);
    else
        near(s.entities[0].velocity.x, -0x1p-52, "rigid gravity product rounded early", 0);
}

// Two independent stacks in one scene, with opposite directions of weight.
// Each carries an upper box through two lighter or weightless layers.
// Neither chain may use the other's anchoring direction or pull on a support.
void stacks(Dimension dim, Solver solver, int axis, bool neutral) {
    Scene s = world(dim, solver);
    s.physics.gravity = {};
    s.physics.gravity[axis] = -16;
    const int lateral = axis == 0 ? 1 : 0;
    for (float sign : {-1.f, 1.f})
        for (int i = 0; i < 4; ++i) {
            const float scale = neutral ? (i == 3 ? 2.f : 0.f) : (i == 3 ? 8.f : 1.f);
            auto& e = add(s, solver, i ? Body::Dynamic : Body::Static, scale * sign);
            e.position[axis] = sign * i;
            e.position[lateral] = sign * 4;
            e.restitution = 1; // A resting load must not bounce off a lighter layer.
            if (!i)
                e.gravityScale = -10 * sign; // Prescribed supports have no weight.
        }
    Physics p;
    for (int tick = 0; tick < 16; ++tick) {
        if (tick == 8)
            std::reverse(s.entities.begin(), s.entities.end());
        p.step(s);
        require(p.contacts.size() == 6, "two three-interface stacks");
        for (const auto& c : p.contacts) {
            require(c.b == c.a + 1 && c.a != 4 && !c.sensor, "adjacent layers only");
            const double supported = neutral ? 2 : 10 - (c.a - 1) % 4;
            near(c.normalImpulse, supported / 4, "transmitted support impulse");
        }
        for (const auto& e : s.entities) {
            const double sign = e.id <= 4 ? -1 : 1;
            near(e.position[axis], sign * ((e.id - 1) % 4), "stack position", 5e-6);
            near(e.velocity[axis], 0, "stack at rest");
        }
    }
}

void compression(Dimension dim, Solver solver, float sign) {
    // Opposed kicks of +1.5 and -1.5 N s. The 1.25 m/s closing speed
    // exceeds the rebound cutoff for either individual acceleration.
    Scene s = world(dim, solver);
    auto& a = add(s, solver, Body::Dynamic, -2 * sign);
    a.mass = 3;
    a.restitution = 1;
    auto& b = add(s, solver, Body::Dynamic, 3 * sign);
    b.mass = 2;
    b.restitution = 1;
    b.position.y = sign;
    Physics p;
    p.step(s);
    require(p.contacts.size() == 1, "free compression contact");
    near(p.contacts[0].normalImpulse, 1.5, "free compression impulse");
    for (const auto& e : s.entities)
        near(e.velocity.y, 0, "no gravity-only separation");
}

void neutralImpact(Dimension dim) {
    // A true incoming velocity must rebound even with a weighted body
    // elsewhere in the world and a contact tangent at the tick boundary.
    Scene s = world(dim, Solver::Locked);
    add(s, Solver::Locked, Body::Static, 1).restitution = 1;
    auto& slider = add(s, Solver::Locked, Body::Dynamic, 0);
    slider.position.y = 1;
    slider.velocity.y = -.125f;
    add(s, Solver::Locked, Body::Dynamic, 2).position.x = 10;
    Physics p;
    p.step(s);
    near(s.entities[1].velocity.y, .125, "stationary wall reflects incoming neutral body");
    near(p.contacts.at(0).normalImpulse, .25, "elastic impulse on neutral body");

    // Now launch the neutral body by a gravity kick transferred on the
    // first substep. A finite gap before the second substep makes the wall
    // collision a genuine impact. A remote mover selects two substeps.
    s = world(dim, Solver::Locked);
    add(s, Solver::Locked, Body::Static, 1).restitution = 1;
    constexpr float gap = 3.f / 2048;
    auto& lower = add(s, Solver::Locked, Body::Dynamic, 0);
    lower.position.y = 1 + gap;
    lower.mass = 3;
    add(s, Solver::Locked, Body::Dynamic, 2).position.y = 2 + gap;
    auto& driver = add(s, Solver::Locked, Body::Kinematic, 10);
    driver.position.x = 10;
    driver.velocity.x = 40;
    p.step(s);
    require(p.stats.substeps == 2 && p.contacts.size() == 2, "two-stage transfer and rebound");
    // The 1 kg and 3 kg bodies initially share -0.5 N s. The 3 kg body
    // strikes the wall at -0.125 m/s, then both share +0.25 N s.
    near(p.contacts[0].normalImpulse, .75, "free flight terminates a pressure chain");
    near(s.entities[1].velocity.y, .0625, "outgoing neutral speed");
    near(s.entities[2].velocity.y, .0625, "outgoing upper speed");
}

void slidingSphere(Dimension dim, Solver solver, float sign) {
    Scene s = world(dim, solver);
    auto& base = add(s, solver, Body::Static, -10 * sign);
    base.position.y = -sign;
    base.size.x = 8;
    base.friction = 1;
    auto& e = add(s, solver, Body::Dynamic, 2 * sign);
    e.collider = Collider::Sphere;
    e.velocity.x = 4;
    e.mass = 2;
    e.restitution = e.friction = 1;
    Physics p;
    p.step(s);
    require(p.contacts.size() == 1, "rolling contact");
    near(p.contacts[0].normalImpulse, 1, "normal impulse from scaled weight");
    near(e.velocity.y, 0, "no gravity-only rebound");
    near(e.velocity.x, 3.5, "sliding friction");
    // Jt = 1 N s, radius = 0.5 m. A solid sphere has I = .2 kg m²
    // and a planar disk has I = .25 kg m² at this mass and radius.
    const double spin = solver == Solver::Locked ? 0 : dim == Dimension::Space ? 2.5 : 2;
    near(e.angularVelocity.z, -sign * spin * 180 / std::numbers::pi, "friction torque", 2e-5);
}

void sensorReversal(Dimension dim, float sign) {
    Scene s = world(dim, Solver::Continuous);
    s.physics.gravity.y = -512;
    auto& wall = add(s, Solver::Continuous, Body::Static, 10);
    wall.size.y = .0625f;
    wall.position.y = .5f * sign;
    auto& sensor = add(s, Solver::Continuous, Body::Dynamic, -8 * sign);
    sensor.sensor = true;
    sensor.collider = Collider::Sphere;
    sensor.size = {.125f, .125f, .125f};
    Physics p;
    for (int i = 0; i < 3; ++i) {
        if (i == 1)
            sensor.gravityScale = 8 * sign;
        p.step(s);
        near(sensor.velocity.y, (1 - i) * 64 * sign, "sensor reversal velocity");
        near(sensor.position.y, i == 2 ? 0 : sign, "sensor path");
        require(p.stats.sweepEvents == 0 && !p.stats.sweepLimit, "unblocked sensor sweep");
        require(p.contacts.size() == (i == 1 ? 0u : 1u), "swept sensor contact count");
        if (i != 1)
            require(p.contacts[0].sensor && p.contacts[0].normalImpulse == 0, "sensor reaction");
    }
}
} // namespace

int main() try {
    require(Entity{}.gravityScale == 1, "default gravity scale");
    for (auto dim : {Dimension::Flat, Dimension::Layered, Dimension::Space}) {
        neutralImpact(dim);
        for (auto solver : {Solver::Locked, Solver::Rotating, Solver::Continuous}) {
            editBetweenTicks(dim, solver);
            precision(dim, solver);
            for (int axis = 0; axis < (dim == Dimension::Space ? 3 : 2); ++axis)
                for (bool neutral : {false, true})
                    stacks(dim, solver, axis, neutral);
            for (float sign : {-1.f, 1.f}) {
                compression(dim, solver, sign);
                slidingSphere(dim, solver, sign);
            }
        }
        for (float sign : {-1.f, 1.f})
            sensorReversal(dim, sign);
    }
    std::cout << checks << " gravity scale checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "Gravity scale check " << checks << " failed with " << error.what() << '\n';
    return 1;
}
