// Public physics API only. References use discrete kick, drag and drift,
// conservation of impulse, and nearly static support over a finite interval.
#include "engine/physics.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <iostream>
#include <numbers>
#include <string_view>

namespace {
using namespace meridian;
enum class Path { Locked, Rigid, Swept };
constexpr double h = 1. / 64;
constexpr Vec3 start{.5f, -1, 5}, speed{4, -2, -7};
Dimension dim;
Path path;
int checks = 0, failures = 0;
double worstBalance = 0;

void expect(double got, double want, double tolerance, std::string_view what) {
    ++checks;
    if (!(std::abs(got - want) <= tolerance) && ++failures <= 16)
        std::cerr << "FAIL " << what << " dimension " << int(dim) << " path " << int(path) << " got " << got
                  << " expected " << want << " within " << tolerance << '\n';
}
void check(bool ok, std::string_view what) {
    expect(ok, 1, 0, what);
}
Scene world() {
    Scene s;
    s.dimension = dim;
    s.physics.gravity = {0, -16, 0};
    s.physics.hz = 64;
    s.physics.iterations = 64;
    s.physics.damping = s.physics.angularDamping = 0;
    s.physics.continuous = path == Path::Swept;
    return s;
}
Entity body(unsigned id, float scale, float mass = 1) {
    Entity e;
    e.id = id;
    e.body = Body::Dynamic;
    e.mass = mass;
    e.gravityScale = scale;
    e.friction = e.restitution = 0;
    e.rotateBody = path == Path::Rigid;
    return e;
}
double impulse(const Physics& p, unsigned a, unsigned b) {
    for (const auto& c : p.contacts)
        if (c.a == std::min(a, b) && c.b == std::max(a, b)) {
            check(!c.sensor && c.normalImpulse >= 0, "compressive solid contact");
            return c.normalImpulse;
        }
    return 0;
}

// v[k] = q (v[k-1] + h a). Sum the geometric series independently for
// position, including the current tick's kick in each displacement.
void flight(bool withField) {
    auto s = world();
    constexpr Vec3 gravity{8, -16, 4};
    s.physics.gravity = gravity;
    if (withField) {
        s.physics.damping = .75f;
        s.physics.angularDamping = 1.25f;
        ForceField f;
        f.id = 1;
        f.kind = FieldKind::Directional;
        f.direction = {1, 0, 0};
        f.strength = 6;
        f.radius = 128;
        s.fields.push_back(f);
    }
    for (float scale : {-10.f, -1.f, 0.f, .25f, 1.f, 10.f})
        for (bool sensor : {false, true}) {
            auto e = body(unsigned(s.entities.size() + 1), scale, sensor ? 8.f : 1.f);
            e.mask = 0;
            e.sensor = sensor;
            e.size = {2, 2, 2};
            e.collider = Collider::Sphere;
            e.position = start;
            e.velocity = speed;
            e.angularVelocity.z = 48;
            s.entities.push_back(e);
        }
    for (auto kind : {Body::Static, Body::None, Body::Kinematic, Body::Dynamic}) {
        auto e = body(unsigned(s.entities.size() + 1), -10);
        e.body = kind;
        e.enabled = kind != Body::Dynamic;
        e.mask = 0;
        e.position = start;
        e.velocity = speed;
        s.entities.push_back(e);
    }
    const auto initial = s.entities;
    Physics p;
    const double q = std::exp(-s.physics.damping * h);
    for (int n = 1; n <= 12; ++n) {
        p.step(s);
        const double qn = std::pow(q, n);
        const double sum = q == 1 ? n : q * (1 - qn) / (1 - q);
        const double integrated = q == 1 ? n * (n + 1) * .5 : q * (n - sum) / (1 - q);
        check(p.contacts.empty() && p.stats.fields.contributions == (withField ? 12u : 0u),
              "only enabled dynamic bodies receive the field");
        for (std::size_t i = 0; i < initial.size(); ++i) {
            const auto& e = s.entities.at(i);
            const auto& before = initial[i];
            check(e.gravityScale == before.gravityScale && e.mass == before.mass, "authored scale and mass");
            const bool mobile = before.enabled && before.body == Body::Dynamic;
            for (int k = 0; k < 3; ++k) {
                const bool active = k < 2 || dim == Dimension::Space;
                const double a = gravity[k] * before.gravityScale + (withField && k == 0 ? 6. : 0.);
                double v = speed[k], x = start[k];
                if (active && mobile) {
                    v = qn * speed[k] + h * a * sum;
                    x += h * speed[k] * sum + h * h * a * integrated;
                } else if (active && before.body == Body::Kinematic)
                    x += n * h * speed[k];
                expect(e.velocity[k], v, active && mobile ? 3e-5 : 0, "velocity with isolated gravity term");
                expect(e.position[k], x, active && mobile ? 1e-5 : 0,
                       "post-kick drift or preserved coordinate");
            }
            if (mobile && before.rotateBody)
                expect(e.angularVelocity.z, 48 * std::exp(-s.physics.angularDamping * n * h), 3e-5,
                       "gravity does not rescale spin drag");
        }
    }
}

void forces() {
    auto s = world();
    auto e = body(7, 0, 2);
    e.size = {2, 2, 2};
    e.collider = Collider::Sphere;
    s.entities.push_back(e);
    auto& item = s.entities.front();
    Physics p;
    double expected = 0;
    for (float scale : {0.f, -4.f, 1.f, 10.f}) {
        item.gravityScale = scale;
        check(p.applyForce(s, 7, {0, 12, 0}, .5f) && p.applyImpulse(s, 7, {0, -2, 0}),
              "force and impulse accepted");
        expected += (12 * .5 - 2) / 2;
        expect(item.velocity.y, expected, 1e-6, "inertial mass before gravity");
        if (item.rotateBody) {
            const double prior = item.angularVelocity.z;
            check(p.applyAngularImpulse(s, 7, {0, 0, .5f}), "angular impulse accepted");
            const double inertia = dim == Dimension::Space ? .8 : 1.;
            expect(item.angularVelocity.z - prior, .5 / inertia * 180 / std::numbers::pi, 2e-5,
                   "sphere or disk inertia");
        }
        p.step(s);
        expected -= 16 * scale * h;
        expect(item.velocity.y, expected, 1e-6, "edits take effect on the next tick");
    }
}

void floorResponse(float scale) {
    auto s = world();
    const float side = scale < 0 ? -1.f : 1.f;
    auto slab = body(1, -10), slider = body(2, scale, 2);
    slab.body = Body::Static;
    slab.position.y = -side;
    slab.size.x = 8;
    // In the rigid case only the slab enables rotation. Thus friction
    // changes the slider's translation without spinning it.
    slider.rotateBody = false;
    slider.velocity = {2, scale == 0 ? -.125f : 0, 0};
    slab.restitution = slider.restitution = 1;
    slab.friction = slider.friction = .5f;
    s.entities = {slider, slab};
    Physics p;
    p.step(s);
    // A scaled gravity kick alone should not bounce. At zero scale a
    // slow incoming body instead rebounds elastically with J=2 m v.
    const double j = scale == 0 ? .5 : .5 * std::abs(scale);
    expect(impulse(p, 1, 2), j, 2e-4, "normal impulse under restitution threshold");
    expect(s.entities[0].velocity.y, scale == 0 ? .125 : 0, 2e-4, "scaled rest or zero-gravity rebound");
    expect(s.entities[0].velocity.x, 2 - .5 * j / 2, 2e-4, "sliding friction follows normal load");
}

void supported(bool opposing, float side) {
    auto s = world();
    auto slab = body(31, -8);
    slab.body = Body::Static;
    slab.position.y = -side;
    s.entities = {slab, body(9, side * (opposing ? -1.f : .5f)), body(12, opposing ? side : 0, 2)};
    if (!opposing)
        s.entities.push_back(body(4, 2 * side));
    for (std::size_t i = 1; i < s.entities.size(); ++i)
        s.entities[i].position.y = side * float(i - 1);
    // Inner faces can lose contact briefly after a discrete upward drift.
    // Sum impulses over a second, including the actual final momentum.
    constexpr int ticks = 64;
    const auto initial = s.entities;
    Physics p;
    std::array<double, 4> transmitted{};
    for (int k = 0; k < ticks; ++k) {
        p.step(s);
        for (std::size_t i = 1; i < s.entities.size(); ++i)
            transmitted[i] += impulse(p, s.entities[i - 1].id, s.entities[i].id);
    }
    double weightKick = 0, momentum = 0;
    for (std::size_t i = s.entities.size() - 1; i > 0; --i) {
        const auto& e = s.entities[i];
        weightKick += initial[i].mass * side * initial[i].gravityScale * 16 * h;
        momentum += initial[i].mass * side * e.velocity.y;
        // The upper substack sees just its own gravity and the single
        // external supporting contact. Internal impulses must cancel.
        const double residual = transmitted[i] - ticks * weightKick - momentum;
        worstBalance = std::max(worstBalance, std::abs(residual));
        expect(residual, 0, .002, "substack impulse balance");
        expect(transmitted[i], ticks * weightKick, 2 * weightKick, "mean support load within two ticks");
        expect(e.position.y, side * double(i - 1), .03, "bounded stack displacement");
    }
}

void lift() {
    auto s = world();
    auto slab = body(31, 1), lower = body(9, -4), upper = body(12, 1, 2);
    slab.body = Body::Static;
    slab.position.y = -1;
    upper.position.y = 1;
    s.entities = {upper, slab, lower};
    Physics p;
    p.step(s);
    // Free velocities +1 and -1/4 m/s, masses 1 and 2 kg. Inelastic
    // compression carries both upward. The floor cannot pull them down.
    expect(impulse(p, 31, 9), 0, 2e-4, "unloaded floor after lift");
    expect(impulse(p, 12, 9), 5. / 6, 2e-4, "lifting impulse on upper mass");
    for (const auto& e : s.entities)
        if (e.body == Body::Dynamic)
            expect(e.velocity.y, 1. / 6, 2e-4, "opposing accelerations conserve momentum");
}

void compression() {
    auto s = world();
    auto lower = body(3, -2), upper = body(2, 2);
    upper.position.y = 1;
    lower.restitution = upper.restitution = 1;
    s.entities = {upper, lower};
    Physics p;
    p.step(s);
    // Gravity alone closes this pair at 1 m/s. Using just one body's
    // acceleration to suppress small rebounds would make them bounce.
    expect(impulse(p, 2, 3), .5, 2e-4, "relative-gravity compression impulse");
    for (const auto& e : s.entities)
        expect(e.velocity.y, 0, 2e-4, "opposite gravity kicks alone do not rebound");
}

void fast(float side) {
    auto s = world();
    s.physics.gravity = {0, -64, 0};
    s.physics.hz = 8;
    s.physics.maxSubsteps = 8;
    auto probe = body(1, -4 * side, 2);
    probe.collider = Collider::Sphere;
    probe.size = {.5f, .5f, .5f};
    s.entities.push_back(probe);
    Physics p;
    if (path != Path::Swept) {
        p.step(s);
        check(p.stats.substeps == 8 && p.stats.substepLimit, "adaptive travel uses scaled velocity");
        expect(s.entities[0].velocity.y, 32 * side, 1e-5, "one gravity kick across substeps");
        expect(s.entities[0].position.y, 4 * side, 1e-5, "sum of substep drifts");
        return;
    }
    for (unsigned id : {2u, 3u, 4u}) {
        auto wall = body(id, 10);
        wall.body = Body::Static;
        wall.size = {4, .125f, 4};
        wall.position.y = side * (id == 2 ? 2.f : id == 3 ? .75f : 2.75f);
        wall.sensor = id != 2;
        s.entities.push_back(wall);
    }
    p.step(s);
    // Stop a quarter-metre radius before the near side of the wall.
    expect(s.entities[0].position.y, side * (2 - .0625 - .25), 2e-5, "scaled swept impact position");
    expect(s.entities[0].velocity.y, 0, 1e-5, "inelastic swept stop");
    expect(impulse(p, 1, 2), 64, 2e-4, "swept momentum change");
    check(p.contacts.size() == 2 && p.contacts[1].a == 1 && p.contacts[1].b == 3 && p.contacts[1].sensor &&
              p.contacts[1].normalImpulse == 0 && !p.stats.sweepLimit,
          "only reachable sensor crossed without load");
}
} // namespace

int main() try {
    check(Entity{}.gravityScale == 1, "default gravity scale");
    for (auto d : {Dimension::Flat, Dimension::Layered, Dimension::Space}) {
        dim = d;
        for (auto solver : {Path::Locked, Path::Rigid, Path::Swept}) {
            path = solver;
            flight(false);
            flight(true);
            forces();
            for (float scale : {0.f, .25f, 4.f, -4.f})
                floorResponse(scale);
            for (float side : {1.f, -1.f}) {
                supported(false, side);
                supported(true, side);
                fast(side);
            }
            lift();
            compression();
        }
    }
    std::cout << "Peak substack impulse imbalance " << worstBalance << " N s\n"
              << checks << " gravity-scale QA checks and " << failures << " failures\n";
    return failures != 0;
} catch (const std::exception& e) {
    std::cerr << "FAIL gravity scale QA raised " << e.what() << '\n';
    return 1;
}
