// Independent public-API checks for field trajectories, timing and inactive cost.
// The references below are closed-form solutions and polynomial quadrature.
#include "engine/fields.hpp"
#include "engine/runtime.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace meridian;
int checks = 0, failures = 0;
std::string context;

void check(bool ok, std::string_view name) {
    ++checks;
    if (!ok) {
        ++failures;
        std::cerr << "FAIL " << context << " " << name << '\n';
    }
}
void close(double value, double expected, double tolerance, std::string_view name) {
    const bool ok = std::abs(value - expected) <= tolerance;
    check(ok, name);
    if (!ok)
        std::cerr << "  measured " << value << " expected " << expected << " within " << tolerance << '\n';
}
template <class F> void rejects(F test, std::string_view name) {
    try {
        test();
        check(false, name);
    } catch (const std::invalid_argument&) {
        check(true, name);
    }
}
ForceField source(FieldKind kind, uint32_t id = 1) {
    ForceField f;
    f.id = id;
    f.kind = kind;
    f.feather = 0;
    return f;
}
Entity target(Vec3 p = {}) {
    Entity e;
    e.id = 11;
    e.body = Body::Dynamic;
    e.position = p;
    e.mask = 0; // Field membership is independent of collision acceptance.
    return e;
}
Scene fixture(Dimension mode, ForceField f, Entity e, int hz = 120) {
    Scene s;
    s.dimension = mode;
    s.physics.gravity = {};
    s.physics.damping = 0;
    s.physics.hz = hz;
    s.entities = {e};
    s.fields = {f};
    return s;
}
FieldSample sample(const ForceField& f, Dimension mode, const Entity& e, double t = 0, double dt = 1) {
    return sampleFields(std::span(&f, 1), mode, e, t, dt);
}

void support(Dimension mode) {
    const bool space = mode == Dimension::Space;
    auto f = source(FieldKind::Directional);
    f.direction = {3, 4, space ? 0.f : 100.f};
    f.center = {-2, 1, -5};
    f.radius = 6;
    f.feather = 2;
    f.mask = 0x40000000;
    f.strength = -20;
    f.accelerationLimit = 10;
    auto e = target({1, 5, space ? -5.f : 20.f});
    e.category = f.mask | 1;
    e.velocity = {0, 0, 3};
    e.angularVelocity = {4, 5, 6};
    auto s = fixture(mode, f, e);
    for (uint32_t i = 1; i < 7; ++i) {
        auto& b = s.entities.emplace_back(e);
        b.id += i;
        if (i == 1) {
            b.sensor = true;
            b.mass = 100;
        } else if (i == 2)
            b.category = 1;
        else if (i == 3)
            b.enabled = false;
        else
            b.body = i == 4 ? Body::Static : i == 5 ? Body::Kinematic : Body::None;
    }
    validate(s);
    const auto r = applyFields(s, 0, .5);
    check(r.bodies == 2 && r.contributions == 2 && r.limited == 2 && !r.aggregateLimits,
          "high bit, dynamic sensor and source cap before half feather");
    for (const auto& b : s.entities) {
        check(b.velocity == (b.id < 13 ? Vec3{-1.5f, -2, 3} : e.velocity),
              "eligibility and mass independence");
        check(b.position == e.position && b.angularVelocity == e.angularVelocity,
              "only linear velocity changes");
    }
    // Exactly on the rim, even with a hard edge, there is no contribution.
    f.feather = 0;
    e.position = {4, 1, -5};
    check(!sample(f, mode, e).contributions, "strict outer boundary");
    e.position.x = std::nextafter(4.f, 0.f);
    check(sample(f, mode, e).contributions == 1, "one stored coordinate inside boundary");
    e.position = {-2, 1, 20};
    check(sample(f, mode, e).contributions == (space ? 0u : 1u), "world depth versus visual layer");
    f.mask = 0;
    check(!sample(f, mode, target(f.center)).contributions, "empty source mask");
}

void waves(Dimension mode) {
    auto f = source(FieldKind::Directional);
    f.direction = {1, 0, 0};
    f.strength = 8;
    f.start = .125f;
    f.propagationSpeed = 8;
    f.rise = .5f;
    auto e = target({3, 4, mode == Dimension::Space ? 0.f : 99.f});
    // The front reaches this point at 0.75 s. Two-point Gaussian quadrature
    // is exact for the cubic on the clipped ramp. Add the plateau separately.
    for (double start : {0., .5, .75, .875, 1., 1.25})
        for (double dt : {.125, .25, .5, 1.}) {
            const double a = std::clamp(start, .75, 1.25);
            const double b = std::clamp(start + dt, .75, 1.25);
            auto ramp = [](double t) {
                const double x = 2 * (t - .75);
                return 3 * x * x - 2 * x * x * x;
            };
            const double m = (a + b) / 2, h = (b - a) / 2;
            const double area = h * (ramp(m - h / std::sqrt(3.)) + ramp(m + h / std::sqrt(3.))) +
                                std::clamp(start + dt - 1.25, 0., dt);
            const auto r = sample(f, mode, e, start, dt);
            close(r.deltaVelocity.x, 8 * area, 4e-7, "partial arrival and cubic rise");
            check(r.contributions == unsigned(area > 0), "arrival support");
        }
    f.rise = 0;
    close(sample(f, mode, e, .625, .25).deltaVelocity.x, 1, 0, "step reaches midpoint");
    f.propagationSpeed = 0;
    close(sample(f, mode, e, 0, .25).deltaVelocity.x, 1, 0, "instant propagation keeps start delay");
    f.start = 0;
    f.rise = 1000000;
    // At 1 kHz a cubic ramp this slow is nearly constant across a tick.
    close(sample(f, mode, e, 250000, .001).deltaVelocity.x, .00125, 2e-10, "long rise at millisecond scale");
}

void velocities(Dimension mode) {
    const bool space = mode == Dimension::Space;
    auto e = target({2, 0, 0});
    e.velocity = {5, -2, 1};
    auto flow = source(FieldKind::Vortex, 17);
    flow.direction = space ? Vec3{0, 3, 4} : Vec3{};
    flow.strength = -2;
    flow.response = 2;
    flow.speedLimit = 3;
    auto drag = flow;
    drag.id = 12;
    drag.strength = 0;
    drag.response = 3;
    auto thrust = source(FieldKind::Directional, 2);
    thrust.direction = {1, 0, 0};
    thrust.strength = 10;
    std::array list{flow, drag, thrust};
    // Frozen flow target (0,-2.4,1.8) in 3D or (0,-3) in XY. The combined
    // linear ODE has rate 5 and equilibrium (2, 2*target.y/5, 2*target.z/5).
    const auto r = sampleFields(list, mode, e, 1, .5);
    const double relaxation = 1 - std::exp(-2.5);
    close(r.deltaVelocity.x, -3 * relaxation, 3e-7, "combined drive and damping");
    close(r.deltaVelocity.y, (space ? 1.04 : .8) * relaxation, 2e-7, "signed capped swirl");
    close(r.deltaVelocity.z, space ? -.28 * relaxation : 0, 1e-7, "axial relaxation and planar lock");
    check(r.contributions == 3 && !r.limited && !r.aggregateLimit, "target speed cap is not a force limit");
    drag.accelerationLimit = 1;
    e.velocity = {3, 4, 0};
    const auto slow = sample(drag, mode, e);
    close(slow.deltaVelocity.y, 4 * std::expm1(-.2), 1e-7, "limited relaxation rate");
    check(slow.limited == 1, "source relaxation cap reported");
    drag.response = 1000;
    drag.accelerationLimit = 10000;
    check(sample(drag, mode, e).deltaVelocity == Vec3{-3, -4, 0}, "stiff relaxation without reversal");

    auto a = thrust, b = thrust;
    a.strength = b.strength = 9000;
    a.accelerationLimit = b.accelerationLimit = 10000;
    b.id = 3;
    b.direction = {0, 1, 0};
    auto s = fixture(mode, a, e);
    s.fields.push_back(b);
    const auto stats = applyFields(s, 0, .25);
    check(stats.aggregateLimits == 1 && !stats.limited, "combined cap reported separately");
    const auto v = s.entities[0].velocity;
    close(v.x - 3., 2500 / std::sqrt(2.), .0002, "combined cap preserves heading X");
    close(v.y - 4., 2500 / std::sqrt(2.), .0002, "combined cap preserves heading Y");
    s.fields[1].direction = {-1, 0, 0};
    const auto canceled = applyFields(s, 0, .25);
    check(canceled.bodies == 1 && canceled.contributions == 2 && !canceled.aggregateLimits &&
              s.entities[0].velocity == v,
          "opposing fields cancel before combined cap");
}

void limits(Dimension mode) {
    auto e = target();
    auto f = source(FieldKind::InverseSquare);
    f.strength = -1e12f;
    f.softening = .0001f;
    const auto origin = sample(f, mode, e);
    check(origin.contributions == 1 && !origin.limited && origin.deltaVelocity == Vec3{}, "finite core");
    e.position.x = f.softening;
    const auto near = sample(f, mode, e);
    check(near.limited == 1 && near.deltaVelocity == Vec3{100, 0, 0}, "repulsive source saturates outward");
    auto s = fixture(mode, f, e);
    auto invalid = e;
    invalid.id = 12;
    invalid.velocity.y = std::numeric_limits<float>::infinity();
    s.entities.push_back(invalid);
    rejects([&] { (void)applyFields(s, 0, .5); }, "nonfinite active target rejected");
    check(s.entities.front().velocity == e.velocity, "no partial updates");
    s.entities.pop_back();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    for (double dt : {0., -1., 1.001, nan})
        rejects([&] { sample(f, mode, e, 0, dt); }, "invalid duration");
    for (double t : {-1., nan, std::numeric_limits<double>::infinity()})
        rejects([&] { sample(f, mode, e, t); }, "invalid clock");
    auto bad = [&](ForceField x, std::string_view key) {
        x.enabled = false;
        rejects([&] { validateFields(std::span(&x, 1), mode); }, key);
    };
    auto x = f;
    x.softening = 0;
    bad(x, "zero softening");
    x = f;
    x.strength = std::numeric_limits<float>::quiet_NaN();
    bad(x, "nonfinite strength");
    x = f;
    x.mask = 0x80000000u;
    bad(x, "reserved layer");
    x = source(mode == Dimension::Space ? FieldKind::Vortex : FieldKind::Directional);
    x.direction = {0, 0, mode == Dimension::Space ? 0.f : 1.f};
    bad(x, "vanishing active axis");
    s.fields.push_back(f);
    rejects([&] { (void)applyFields(s, 0, .5); }, "duplicate source IDs");
    s.fields.clear();
    for (uint32_t id = 1; id <= 65; ++id)
        s.fields.push_back(source(FieldKind::Directional, id));
    rejects([&] { (void)applyFields(s, 0, .5); }, "too many sources");
    s.fields.pop_back();
    check(applyFields(s, 0, .5).contributions == 64, "64 simultaneous sources");
}

void inactiveCost() {
    // The timed region excludes scene construction and ordinary physics.
    // Aggregate several calls per reading to reduce clock quantization.
    for (int count : {0, 64}) {
        Scene small;
        small.entities.push_back(target());
        for (int id = count; id > 0; --id) {
            auto f = source(FieldKind::InverseSquare, uint32_t(id));
            f.enabled = false;
            small.fields.push_back(f);
        }
        Scene large = small;
        large.entities.resize(8192, target());
        for (uint32_t i = 0; i < large.entities.size(); ++i)
            large.entities[i].id = i + 1;
        auto batch = [](Scene& s) {
            const int calls = s.fields.empty() ? 8192 : 128;
            uint32_t work = 0;
            auto start = std::chrono::steady_clock::now();
            for (int i = 0; i < calls; ++i) {
                auto r = applyFields(s, i * .01, .01);
                work |= r.bodies | r.contributions | r.limited | r.aggregateLimits;
            }
            auto elapsed = std::chrono::steady_clock::now() - start;
            if (work)
                throw std::runtime_error("Disabled sources reported work");
            return std::chrono::duration<double, std::nano>(elapsed).count() / calls;
        };
        std::array<double, 101> a{}, b{};
        batch(small);
        batch(large);
        for (size_t i = 0; i < a.size(); ++i) {
            if (i % 2 == 0)
                a[i] = batch(small);
            b[i] = batch(large);
            if (i % 2)
                a[i] = batch(small);
        }
        std::sort(a.begin(), a.end());
        std::sort(b.begin(), b.end());
        std::cout << count << " disabled sources, ns/call median and p95 for 1 body " << a[50] << " " << a[95]
                  << ", for 8192 bodies " << b[50] << " " << b[95] << '\n';
        check(b[50] < 2 * a[50] + 200 && b[50] < (count ? 10000 : 200),
              "inactive median overhead on this host");
    }
}

void convergence(Dimension mode, bool continuous) {
    const bool space = mode == Dimension::Space;
    auto f = source(FieldKind::InverseSquare);
    f.softening = .5f;
    f.strength = float(std::pow(4.25, 1.5));
    const double w = std::sqrt(f.strength / std::pow(4.25, 1.5));
    const double energy = 2 * w * w - f.strength / std::sqrt(4.25);
    auto e = target({2, 0, space ? 0.f : 19.f});
    e.velocity = {0, float((space ? 1.2 : 2.) * w), space ? float(1.6 * w) : -7.f};
    // The 3D orbital basis is (1,0,0), (0,3/5,4/5). The same solution holds
    // in XY. The ideal specific angular momentum projected on its normal is 4w.
    double previous = 0;
    for (int hz : {20, 40, 80, 160}) {
        auto s = fixture(mode, f, e, hz);
        s.physics.continuous = continuous;
        validate(s);
        Physics solver;
        const auto& b = s.entities[0];
        double err = 0, drift = 0, momentum = 0;
        bool safe = true;
        for (int i = 1; i <= 2 * hz; ++i) {
            solver.step(s);
            const double theta = w * i / hz;
            const auto p = b.position, v = b.velocity;
            const double z = space ? p.z : 0., vz = space ? v.z : 0.;
            const double distance =
                std::hypot(p.x - 2 * std::cos(theta), p.y - (space ? 1.2 : 2.) * std::sin(theta),
                           z - (space ? 1.6 : 0.) * std::sin(theta));
            const double speed = std::hypot(v.x, v.y, vz), radius = std::hypot(p.x, p.y, z);
            const double h =
                p.x * (space ? .6 * v.y + .8 * vz : v.y) - v.x * (space ? .6 * p.y + .8 * z : p.y);
            const double specific = .5 * speed * speed - f.strength / std::hypot(radius, .5);
            err = std::max(err, distance);
            drift = std::max(drift, std::abs(specific - energy));
            momentum = std::max(momentum, std::abs(h - 4 * w));
            safe &= std::isfinite(distance + specific + h) && (space || (p.z == 19 && v.z == -7)) &&
                    solver.stats.fields.contributions == 1 && !solver.stats.fields.limited &&
                    !solver.stats.fields.aggregateLimits && !solver.stats.substepLimit;
        }
        check(safe, "finite orbit without caps or layer drift");
        close(err, 0, 3. / hz, "peak circular position error in m");
        close(drift, 0, 2. / (hz * hz), "peak specific energy error in m^2/s^2");
        close(momentum, 0, 2e-5, "peak specific angular momentum error in m^2/s");
        if (previous)
            close(previous / err, 2, .2, "first order position refinement");
        previous = err;
        std::cout << context << " orbit Hz " << hz << " peak position " << err << " energy " << drift
                  << " angular momentum " << momentum << '\n';
    }
    f.kind = FieldKind::Radial;
    f.softening = 2;
    for (int sign : {-1, 1}) {
        f.strength = float(8 * sign);
        previous = 0;
        // The entire path stays inside the core, where x'' = -4 sign x.
        const double exact = .25 * (sign > 0 ? std::cos(2.) : std::cosh(2.));
        for (int hz : {20, 40, 80, 160}) {
            auto s = fixture(mode, f, target({.25f, 0, 0}), hz);
            s.physics.continuous = continuous;
            Physics solver;
            for (int i = 0; i < hz; ++i)
                solver.step(s);
            const double err = std::abs(s.entities[0].position.x - exact);
            close(err, 0, 1. / hz, "radial oscillator or repeller at 1 s");
            if (previous)
                close(previous / err, 2, .2, "radial control refinement");
            previous = err;
        }
        std::cout << context << " radial sign " << sign << " at 160 Hz error " << previous << '\n';
    }
}

void scheduling(Dimension mode, bool continuous) {
    auto f = source(FieldKind::Directional);
    f.direction = {1, 0, 0};
    f.start = .125f;
    f.radius = 100;
    f.enabled = false;
    auto s = fixture(mode, f, target(), 4);
    s.physics.continuous = continuous;
    s.physics.gravity = {0, -4, 0};
    s.physics.damping = .5f;
    s.sampleTime = 99; // An unrelated authored playback clock.
    Runtime run;
    run.beforeStep = [](Scene& state, const Tick& tick) {
        if (!tick.index) {
            state.fields[0].enabled = true;
            state.fields[0].strength = 8;
            state.physics.hz = 8;
        }
    };
    run.step(s);
    const double speed = std::exp(-.125);
    const auto& b = s.entities[0];
    close(b.velocity.x, speed, 2e-7, "half-tick impulse before damping");
    close(b.velocity.y, -speed, 2e-7, "ordinary gravity retained");
    close(b.position.x, .25 * speed, 2e-7, "post-kick drift");
    check(run.time() == .25 && run.physics.time() == .25, "rate change deferred to next tick");
    run.step(s);
    close(b.velocity.x, (speed + 1) * std::exp(-.0625), 4e-7, "new rate used on second tick");
    check(run.time() == .375 && run.physics.time() == .375, "solver and runtime clocks agree");
}

void replay(Dimension mode, bool continuous) {
    auto f = source(FieldKind::InverseSquare, 16);
    f.strength = 3;
    auto s = fixture(mode, f, target({2, 1, -.5f}), 64);
    s.entities[0].velocity = {-1, 3, .5f};
    s.physics.continuous = continuous;
    auto v = source(FieldKind::Vortex, 12);
    v.direction = {1, 3, 5};
    v.strength = -.7f;
    v.propagationSpeed = 20;
    v.rise = .125f;
    auto a = source(FieldKind::Radial, 81);
    a.strength = -.3f;
    a.start = .125f;
    auto u = source(FieldKind::Directional, 8);
    u.strength = 1.5f;
    u.start = .375f;
    s.fields.insert(s.fields.end(), {v, a, u});
    validate(s);
    auto direct = s, permuted = s, framed = s;
    std::reverse(permuted.fields.begin(), permuted.fields.end());
    Physics solver, reordered;
    Runtime run;
    const auto same = [](const Scene& x, const Scene& y) {
        const auto& p = x.entities[0];
        const auto& q = y.entities[0];
        return p.position == q.position && p.velocity == q.velocity;
    };
    for (int frame = 0; frame < 8; ++frame) {
        for (int n = 0; n < 8; ++n)
            solver.step(direct);
        check(reordered.advance(permuted, .125) == 8 && run.advance(framed, .125) == 8, "catch-up count");
        check(same(direct, permuted) && same(direct, framed), "order and frame grouping preserve state");
    }
    check(solver.time() == 1 && reordered.time() == 1 && run.time() == 1, "clock after catch-up");
    run.reset();
    check(run.physics.time() == 0 && !run.physics.stats.fields.bodies, "reset clears field diagnostics");
    framed = s;
    for (int i = 0; i < 64; ++i)
        run.step(framed);
    check(same(direct, framed), "deterministic reset and replay");
    auto empty = s, disabled = s;
    empty.fields.clear();
    for (auto& source : disabled.fields)
        source.enabled = false;
    Physics p, q;
    for (int i = 0; i < 64; ++i) {
        p.step(empty);
        q.step(disabled);
    }
    const auto& work = q.stats.fields;
    check(!work.bodies && !work.contributions && !work.limited && !work.aggregateLimits &&
              same(empty, disabled) && !same(disabled, direct),
          "inactive trajectory identical to empty and distinct from active");
    // Enabling a source after an empty interval must use elapsed simulation time.
    empty.fields = {u};
    p.step(empty);
    check(p.stats.fields.contributions == 1, "clock advances when the field list is empty");
}

void impact(Dimension mode, bool rotating, int allowed) {
    auto f = source(FieldKind::Directional);
    f.direction = {1, 0, 0};
    f.strength = f.accelerationLimit = 120;
    auto e = target({-2, 0, mode == Dimension::Space ? 0.f : 7.f});
    e.mask = 1;
    e.collider = Collider::Sphere;
    e.size = {.1f, .1f, .1f};
    e.restitution = 0;
    auto s = fixture(mode, f, e, 4);
    s.physics.continuous = true;
    s.physics.maxSubsteps = allowed;
    for (int i = -1; i <= 1; ++i) {
        Entity wall;
        wall.id = uint32_t(21 + i);
        wall.body = Body::Static;
        wall.sensor = i != 0;
        wall.size = {.1f, 2, 2};
        wall.position.x = float(i);
        wall.restitution = 0;
        s.entities.push_back(wall);
    }
    // Continuous translation uses one analytic sweep. An isolated solid cube
    // turning 30 degrees requests ceil((pi/6) / 0.2) = 3 motion increments.
    if (rotating) {
        Entity cube;
        cube.id = 30;
        cube.body = Body::Kinematic;
        cube.mask = 0;
        cube.position.y = 20;
        cube.rotateBody = true;
        cube.angularVelocity.z = 120;
        s.entities.push_back(cube);
    }
    validate(s);
    Physics p;
    p.step(s);
    const int requested = rotating ? 3 : 1;
    check(p.stats.fields.contributions == 1 && p.stats.fields.bodies == 1 && !p.stats.fields.limited &&
              !p.stats.fields.aggregateLimits,
          "one field kick per tick with no clipping at the exact acceleration limit");
    check(p.stats.substeps == uint32_t(std::min(allowed, requested)), "motion increment count");
    check(p.stats.substepLimit == (requested > allowed), "substep limit only when motion is under-resolved");
    check(!p.stats.sweepLimit && p.stats.sweepEvents == 1, "single swept impact");
    check(p.contacts.size() == 2, "only reachable sensor and blocker");
    if (p.contacts.size() == 2) {
        const auto& near = p.contacts[0];
        const auto& stop = p.contacts[1];
        check(near.b == 20 && near.sensor && near.normalImpulse == 0, "front sensor adds no impulse");
        check(stop.b == 21 && !stop.sensor, "solid blocker");
        close(stop.normalImpulse, 30, 2e-5, "one field kick removed by inelastic impact in N s");
    }
    close(s.entities[0].velocity.x, 0, 1e-5, "rest after impact");
    close(s.entities[0].position.x, -.1, 1e-6, "no tunneling");
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc > 2 || (argc == 2 && std::string_view(argv[1]) != "--benchmark"))
            throw std::invalid_argument("Usage: test-qa-fields [--benchmark]");
        for (auto mode : {Dimension::Flat, Dimension::Layered, Dimension::Space}) {
            const std::string label = mode == Dimension::Flat      ? "2D"
                                      : mode == Dimension::Layered ? "2.5D"
                                                                   : "3D";
            context = label;
            support(mode);
            waves(mode);
            velocities(mode);
            limits(mode);
            context = label + " translation";
            impact(mode, false, 1);
            context = label + " rotation capped";
            impact(mode, true, 1);
            context = label + " rotation resolved";
            impact(mode, true, 4);
            for (bool continuous : {false, true}) {
                context = label + (continuous ? " continuous" : " discrete");
                convergence(mode, continuous);
                scheduling(mode, continuous);
                replay(mode, continuous);
            }
        }
        context = "optional benchmark";
        if (argc == 2)
            inactiveCost();
        std::cout << checks << " field QA checks and " << failures << " failures\n";
        return failures ? 1 : 0;
    } catch (const std::exception& e) {
        std::cerr << "Field QA stopped in " << context << " with " << e.what() << '\n';
        return 1;
    }
}
