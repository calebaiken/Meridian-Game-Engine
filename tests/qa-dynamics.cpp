// Independent mechanics checks. Only public scene, runtime and physics interfaces are used.
#include "engine/runtime.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>

namespace {
using namespace meridian;
constexpr double rad = std::numbers::pi / 180;
int failures = 0, checks = 0;

void check(bool ok, std::string_view label) {
    ++checks;
    if (!ok) {
        std::cerr << "FAIL " << label << '\n';
        ++failures;
    }
}
void near(double got, double expected, double tolerance, std::string_view label) {
    ++checks;
    if (!(std::abs(got - expected) <= tolerance)) {
        std::cerr << "FAIL " << label << " measured " << got << " expected " << expected << " within "
                  << tolerance << '\n';
        ++failures;
    }
}
Entity make(uint32_t id, Body type, Vec3 position, Vec3 size = {1, 1, 1}) {
    Entity e;
    e.id = id;
    e.body = type;
    e.position = position;
    e.size = size;
    e.restitution = e.friction = 0;
    return e;
}
Scene lab() {
    Scene s;
    s.physics.gravity = {};
    s.physics.damping = s.physics.angularDamping = 0;
    return s;
}

// Reference calculations intentionally use neither the engine's orientation
// basis nor the narrow phase. Rotations are successive Cartesian plane turns.
struct Vector {
    double x, y, z;
    Vector operator+(Vector b) const { return {x + b.x, y + b.y, z + b.z}; }
    Vector operator-(Vector b) const { return {x - b.x, y - b.y, z - b.z}; }
    Vector operator*(double k) const { return {x * k, y * k, z * k}; }
    Vec3 save() const { return {float(x), float(y), float(z)}; }
};
Vector read(Vec3 v) {
    return {v.x, v.y, v.z};
}
double dot(Vector a, Vector b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
Vector cross(Vector a, Vector b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double norm(Vector a) {
    return std::sqrt(dot(a, a));
}
Vector rotate(Vector v, Vec3 angles) {
    auto turn = [](double& x, double& y, double angle) {
        const auto c = std::cos(angle * rad), s = std::sin(angle * rad);
        const auto oldX = x;
        x = c * oldX - s * y;
        y = s * oldX + c * y;
    };
    turn(v.x, v.y, angles.z);
    turn(v.y, v.z, angles.x);
    turn(v.z, v.x, angles.y);
    return v;
}
void symmetricTop() {
    // For a free symmetric top L is constant. The body symmetry axis precesses
    // about L at |L| / I_perp, and omega.axis remains constant.
    const Vector axis{0, 0, 1};
    constexpr double along = 2. / 3, across = 5. / 3;
    const Vec3 initial{120, -160, 215};
    const Vector w0 = read(initial) * rad;
    auto momentum = [&](Vector w, Vector k) { return w * across + k * ((along - across) * dot(k, w)); };
    const auto L = momentum(w0, axis);
    const auto n = L * (1 / norm(L));
    const double phase = norm(L) / across; // one second
    const Vector fixed = n * dot(n, axis);
    const Vector exactAxis = fixed + (axis - fixed) * std::cos(phase) + cross(n, axis) * std::sin(phase);
    const Vector exactW = L * (1 / across) + exactAxis * ((1 - along / across) * w0.z);
    double previous = 0;
    for (int hz : {60, 120, 240}) {
        auto s = lab();
        s.physics.hz = hz;
        auto& b = s.entities.emplace_back(make(1, Body::Dynamic, {}, {2, 2, 4}));
        b.rotateBody = true;
        b.angularVelocity = initial;
        validate(s);
        Physics p;
        bool refined = false;
        for (int i = 0; i < hz; ++i) {
            p.step(s);
            refined |= p.stats.substeps != 1 || p.stats.spinLimit;
        }
        check(!refined, "uniform symmetric top step size");
        const auto k = rotate(axis, b.rotation), w = read(b.angularVelocity) * rad;
        const auto endL = momentum(w, k);
        const double error = norm(k - exactAxis);
        std::cout << "Free top " << hz << " Hz, axis error " << error << ", angular speed vector error "
                  << norm(w - exactW) << " rad/s\n";
        near(norm(endL - L) / norm(L), 0, 2e-5, "symmetric top angular momentum");
        near(dot(endL, w) / dot(L, w0), 1, 2e-5, "symmetric top energy");
        near(norm(w - exactW), 0, 40. / (hz * hz), "precessing angular velocity");
        if (previous)
            check(error < .32 * previous, "symmetric top second order convergence");
        previous = error;
    }
}

void glancingSpheres() {
    // A reaches B on the X line at t = 1/240 s. Tangential slip has components
    // in Y and Z. A solid sphere's contact response is isotropic in that plane.
    for (float mu : {.02f, .5f}) {
        auto s = lab();
        s.physics.continuous = true;
        s.entities = {make(9, Body::Dynamic, {-1, -.0625f, .03125f}, {.5f, .5f, .5f}),
                      make(2, Body::Dynamic, {})};
        auto& a = s.entities[0];
        auto& b = s.entities[1];
        a.mass = 1.5f;
        b.mass = 2.25f;
        a.restitution = .75f;
        a.collider = b.collider = Collider::Sphere;
        a.rotateBody = b.rotateBody = true;
        a.friction = b.friction = mu;
        a.velocity = {60, 15, -7.5f};
        a.angularVelocity.z = 120;
        b.angularVelocity.y = 90;
        validate(s);
        constexpr Vector n{1, 0, 0};
        const Vector ra = n * .25, rb = n * -.5;
        const double ia = .4 * a.mass * dot(ra, ra), ib = .4 * b.mass * dot(rb, rb);
        const double inverseMass = 1. / a.mass + 1. / b.mass;
        auto va = [&] { return read(a.velocity); };
        auto vb = [&] { return read(b.velocity); };
        auto wa = [&] { return read(a.angularVelocity) * rad; };
        auto wb = [&] { return read(b.angularVelocity) * rad; };
        auto momentum = [&] { return va() * a.mass + vb() * b.mass; };
        auto spin = [&] {
            return cross(read(a.position), va() * a.mass) + cross(read(b.position), vb() * b.mass) +
                   wa() * ia + wb() * ib;
        };
        auto energy = [&] {
            return .5 * (a.mass * dot(va(), va()) + b.mass * dot(vb(), vb()) + ia * dot(wa(), wa()) +
                         ib * dot(wb(), wb()));
        };
        const auto P = momentum(), L = spin(), startB = vb();
        const double E = energy();
        const auto relative = va() + cross(wa(), ra) - vb() - cross(wb(), rb);
        const double close = dot(relative, n);
        const auto slip = relative - n * close;
        const double jn = (1 + a.restitution) * close / inverseMass;
        const double tangentResponse = 3.5 * inverseMass;
        const double jt = std::min(mu * jn, norm(slip) / tangentResponse);
        const auto expectedJ = n * jn + slip * (jt / norm(slip));
        const double loss =
            .5 * jn * close * (1 - a.restitution) + jt * norm(slip) - .5 * jt * jt * tangentResponse;
        Physics p;
        p.step(s);
        check(p.stats.sweepEvents == 1 && p.contacts.size() == 1, "one glancing sphere collision");
        near(norm((vb() - startB) * b.mass - expectedJ), 0, 1e-5, "sphere normal and tangent impulses");
        near(norm(momentum() - P), 0, 1e-5, "sphere linear momentum");
        near(norm(spin() - L), 0, 1e-5, "sphere spin and orbital angular momentum");
        near((E - energy() - loss) / E, 0, 2e-6, "sphere sliding or sticking dissipation");
    }
}

void cornerImpact() {
    // The trajectory intersects only the positive corner's spherical offset.
    // Solve the ray vs. that sphere directly in world space, starting with
    // the rounded scene data. There is no slab partition in this oracle.
    auto s = lab();
    s.physics.continuous = true;
    s.physics.maxSubsteps = 1;
    s.entities = {make(1, Body::Static, {2, -3, 4}, {2, 2, 2}), make(2, Body::Dynamic, {}, {.5f, .5f, .5f})};
    auto& box = s.entities.front();
    auto& ball = s.entities.back();
    box.rotateBody = true;
    box.rotation = {31, -42, 27};
    ball.collider = Collider::Sphere;
    ball.position = (read(box.position) + rotate({11.5, 1.15, 1.10}, box.rotation)).save();
    ball.velocity = rotate({-6000, 0, 0}, box.rotation).save();
    ball.restitution = .75f;
    validate(s);
    const auto corner = read(box.position) + rotate({1, 1, 1}, box.rotation);
    const auto p = read(ball.position), v = read(ball.velocity), q = p - corner;
    const auto a = dot(v, v), b = dot(q, v), c = dot(q, q) - .25 * .25;
    const auto t = (-b - std::sqrt(b * b - a * c)) / a;
    const auto n = (q + v * t) * 4;
    const auto endV = v - n * ((1 + ball.restitution) * dot(n, v));
    const auto endP = p + v * t + endV * (1. / s.physics.hz - t);
    Runtime run;
    int entries = 0, exits = 0;
    run.onContact = [&](Scene&, const ContactEvent& event) {
        if (event.phase == ContactPhase::Enter && event.tick == 0)
            ++entries;
        if (event.phase == ContactPhase::Exit && event.tick == 1)
            ++exits;
    };
    run.step(s);
    check(run.physics.stats.sweepEvents == 1 && run.contactCount() == 1, "single 3D corner impact");
    if (run.contactCount() == 1) {
        const auto& hit = run.physics.contacts.front();
        near(norm(read(hit.point) - corner), 0, 1e-6, "swept 3D corner point");
        near(norm(read(hit.normal) - n), 0, 1e-6, "swept 3D corner normal");
        near(hit.normalImpulse, norm(endV - v), .001, "swept 3D corner impulse");
    }
    near(norm(read(ball.velocity) - endV), 0, .001, "swept 3D corner rebound");
    near(norm(read(ball.position) - endP), 0, 1e-5, "swept 3D remaining travel");
    run.step(s);
    check(entries == 1 && exits == 1, "transient corner contact lifecycle");
}

void octagonalPatch() {
    // Two identical squares, centered with a relative 45 degree turn, have
    // an octagonal intersection. Symmetry fixes the centroid.
    auto s = lab();
    s.entities = {make(1, Body::Static, {0, -.5f, 0}, {2, 1, 2}),
                  make(2, Body::Dynamic, {0, .45f, 0}, {2, 1, 2})};
    auto& box = s.entities[1];
    box.rotateBody = true;
    box.rotation.y = 45;
    validate(s);
    Physics p;
    p.step(s);
    check(p.contacts.size() == 1, "overlapping rotated squares");
    if (p.contacts.size() == 1) {
        const auto& patch = p.contacts.front();
        check(patch.pointCount == 8, "eight vertices in clipped face");
        near(norm(read(patch.point) - Vector{0, -.025, 0}), 0, 1e-6, "octagon centroid");
        near(patch.normal.y, 1, 1e-6, "octagon normal");
        near(patch.depth, .05, 1e-6, "octagon penetration");
    }
    near(box.position.y, .5, 1e-6, "octagon separation");
    near(norm(read(box.velocity)) + norm(read(box.angularVelocity)), 0, 1e-6, "no correction energy");
}

void supportedLoad() {
    // An unconventional gravity direction and unequal masses ensure this is
    // a load balance check, independent of a particular vertical ordering.
    auto s = lab();
    s.physics.gravity = {-10, 0, 0};
    s.entities.push_back(make(1, Body::Static, {-.5f, 0, 0}, {1, 10, 10}));
    constexpr float masses[]{1, 2, 3, 5, 8};
    for (int k = 0; k < 5; ++k) {
        auto& b = s.entities.emplace_back(make(k + 2, Body::Dynamic, {k + .5f, 0, 0}));
        b.rotateBody = true;
        b.mass = masses[k];
    }
    std::reverse(s.entities.begin(), s.entities.end());
    validate(s);
    Physics p;
    for (int i = 0; i < 120; ++i)
        p.step(s);
    check(p.contacts.size() == 5, "five loaded interfaces");
    double weight = 0;
    for (int k = 4; k >= 0; --k) {
        weight += 10 * masses[k];
        const auto& box = s.entities[4 - k];
        near(box.position.x, k + .5, 1e-5, "unequal stack position");
        near(norm(read(box.velocity)), 0, 1e-5, "unequal stack speed");
        if (p.contacts.size() == 5)
            near(p.contacts[k].normalImpulse, weight / s.physics.hz, 1e-5, "transmitted stack load");
    }
}

enum class Surface { Single, Tiles, Step };
Entity track(Surface floor, Dimension mode, bool rotate, float friction) {
    auto s = lab();
    s.dimension = mode;
    s.physics.continuous = true;
    s.physics.gravity.y = -9.81f;
    if (floor == Surface::Single)
        s.entities.push_back(make(1, Body::Static, {0, -.5f, 0}, {12, 1, 4}));
    else {
        s.entities.push_back(make(1, Body::Static, {-3, -.5f, 0}, {6, 1, 4}));
        s.entities.push_back(make(2, Body::Static, {3, floor == Surface::Step ? 0.f : -.5f, 0}, {6, 1, 4}));
    }
    auto& b = s.entities.emplace_back(make(3, Body::Dynamic, {-1.5f, .5f, 0}));
    b.velocity.x = 6;
    b.rotateBody = rotate;
    for (auto& e : s.entities)
        e.friction = friction;
    validate(s);
    Physics p;
    bool limited = false;
    for (int k = 0; k < 60; ++k) {
        p.step(s);
        limited |= p.stats.sweepLimit || p.stats.substepLimit || p.stats.spinLimit;
    }
    check(!limited, "CCD track stayed within solver budgets");
    return b;
}
void tiledFloors() {
    for (auto mode : {Dimension::Flat, Dimension::Layered, Dimension::Space}) {
        std::string dim = mode == Dimension::Flat ? "2D" : mode == Dimension::Layered ? "2.5D" : "3D";
        const auto obstacle = track(Surface::Step, mode, false, 0);
        near(obstacle.position.x, -.5, 2e-5, dim + " raised tile blocks horizontal motion");
        near(obstacle.velocity.x, 0, 2e-5, dim + " raised tile stops the box");
        for (const auto [rotate, friction] : {std::pair{false, 0.f}, {true, 0.f}, {false, .25f}}) {
            const auto reference = track(Surface::Single, mode, rotate, friction);
            const auto actual = track(Surface::Tiles, mode, rotate, friction);
            auto label = dim + (rotate ? " free spin" : " locked") + (friction ? " sliding" : " smooth");
            // A sliding locked box loses mu*g*t of horizontal speed. With zero
            // friction the floor cannot supply any horizontal impulse.
            near(reference.velocity.x, 6 - friction * 9.81 * .5, 3e-5, label + " reference velocity");
            near(actual.velocity.x, reference.velocity.x, 3e-5, label + " speed across flush seam");
            near(actual.position.x, reference.position.x, 3e-5, label + " travel across flush seam");
            near(actual.position.y, .5, 3e-5, label + " stable height across flush seam");
            if (rotate)
                near(actual.rotation.z, 0, 1e-3, label + " no seam torque");
        }
    }
}
void shallowRays() {
    auto s = lab();
    s.entities.push_back(make(1, Body::Static, {1000, 0, 0}));
    Physics p;
    for (bool rotated : {false, true}) {
        s.entities[0].rotateBody = rotated;
        const std::string label = rotated ? "oriented slab" : "axis-aligned slab";
        // At x = 999.5 the ray is about 0.1 mm inside the upper edge.
        auto hit = p.raycast(s, {0, .5004f, 0}, {1, -5e-7f, 0}, 2000);
        check(hit.has_value(), label + " shallow ray intersects");
        if (hit) {
            near(hit->distance, 999.5, 2e-4, label + " shallow ray distance");
            near(hit->normal.x, -1, 1e-6, label + " shallow ray normal");
        }
        check(!p.raycast(s, {0, .5006f, 0}, {1, -5e-7f, 0}, 2000), label + " ray passes above");
        check(!p.raycast(s, {0, .5004f, 0}, {1, 0, 0}, 2000), label + " parallel ray outside");
        check(!p.raycast(s, {}, {}, 2000), label + " zero direction rejected");
        for (float scale : {1e-7f, 1.f, 1e7f}) {
            auto axial = p.raycast(s, {}, {scale, 0, 0}, 2000);
            check(axial.has_value(), label + (scale < 1 ? " tiny direction" : " unit or large direction"));
            if (axial)
                near(axial->distance, 999.5, 2e-4, label + " scaled distance");
        }
    }
}
// Optional accuracy targets for iterative friction and the angular splitting
// approximation. Keep these separate from the API and collision regressions.
void accuracyTargets() {
    for (double degrees : {0., 22.5, 45.}) {
        auto s = lab();
        s.physics.gravity.y = -9.81f;
        s.physics.iterations = 64;
        s.entities = {make(1, Body::Static, {0, -.5f, 0}, {16, 1, 16}), make(2, Body::Dynamic, {0, .5f, 0})};
        auto& cube = s.entities[1];
        cube.rotateBody = true;
        cube.friction = s.entities[0].friction = .25f;
        Vector forward{std::cos(degrees * rad), 0, std::sin(degrees * rad)};
        cube.velocity = (forward * 6).save();
        Physics p;
        for (int k = 0; k < 60; ++k)
            p.step(s);
        const auto expected = forward * (6 - .25 * 9.81 * .5);
        near(norm(read(cube.velocity) - expected), 0, .005,
             "isotropic sliding at " + std::to_string(degrees));
    }
    for (float fraction : {0.f, .5f, 1.f}) {
        auto s = lab();
        s.physics.continuous = true;
        s.entities = {make(1, Body::Dynamic, {-.75f - .5f * fraction, .75f, 0}, {.5f, .5f, .5f}),
                      make(2, Body::Dynamic, {}, {1, 2, 1})};
        auto& ball = s.entities[0];
        auto& box = s.entities[1];
        ball.collider = Collider::Sphere;
        ball.restitution = 1;
        ball.velocity.x = 60;
        ball.rotateBody = box.rotateBody = true;
        box.mass = 2;
        Physics p;
        p.step(s);
        // The strike is about a principal axis. Initially stationary, the box
        // should rotate at the new rate for the fraction after impact only.
        check(p.contacts.size() == 1 && box.angularVelocity.z < 0, "single torque-producing impact");
        const auto expected = box.angularVelocity.z * (1 - fraction) / s.physics.hz;
        near(box.rotation.z, expected, .01,
             "rotation after impact at tick fraction " + std::to_string(fraction));
    }
}
} // namespace

int main(int argc, char** argv) {
    symmetricTop();
    glancingSpheres();
    cornerImpact();
    octagonalPatch();
    supportedLoad();
    tiledFloors();
    shallowRays();
    if (argc == 2 && std::string_view(argv[1]) == "--accuracy")
        accuracyTargets();
    std::cout << checks << " mechanics checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
