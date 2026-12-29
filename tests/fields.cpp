#include "engine/fields.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace {
using namespace meridian;

int checks = 0;
void require(bool pass, const char* message) {
    ++checks;
    if (!pass)
        throw std::runtime_error(message);
}
void near(double actual, double expected, const char* message, double tolerance = 2e-6) {
    if (!(std::abs(actual - expected) <= tolerance))
        std::cerr << message << " expected " << expected << " measured " << actual << '\n';
    require(std::abs(actual - expected) <= tolerance, message);
}
void invalid(auto&& call, const char* message) {
    try {
        call();
    } catch (const std::invalid_argument&) {
        require(true, message);
        return;
    }
    require(false, message);
}

ForceField field(FieldKind kind, float strength) {
    ForceField f;
    f.id = 1;
    f.kind = kind;
    f.strength = strength;
    return f;
}
Entity body(Vec3 position = {}) {
    Entity e;
    e.id = 1;
    e.body = Body::Dynamic;
    e.position = position;
    return e;
}
constexpr std::array dimensions{Dimension::Flat, Dimension::Layered, Dimension::Space};
FieldSample sample(const ForceField& f, const Entity& e, Dimension dim = Dimension::Space, double t = 0,
                   double dt = 1) {
    return sampleFields({&f, 1}, dim, e, t, dt);
}

void validation() {
    const ForceField valid = field(FieldKind::Directional, 12);
    auto reject = [&](auto mutate) {
        auto f = valid;
        mutate(f);
        invalid([&] { validateFields({&f, 1}, Dimension::Space); }, "invalid field accepted");
    };
    constexpr float inf = std::numeric_limits<float>::infinity();
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    reject([](auto& f) { f.id = 0; });
    reject([](auto& f) { f.id = 0x80000000u; });
    reject([](auto& f) { f.mask = 0x80000000u; });
    reject([](auto& f) { f.kind = FieldKind(99); });
    reject([](auto& f) { f.direction = {}; });
    reject([&](auto& f) { f.center.y = nan; });
    reject([&](auto& f) { f.direction.x = inf; });
    reject([](auto& f) { f.radius = 0; });
    reject([](auto& f) { f.feather = -1; });
    reject([](auto& f) { f.feather = f.radius + 1; });
    reject([](auto& f) { f.softening = 0; });
    reject([](auto& f) { f.strength = -2e12f; });
    reject([](auto& f) { f.accelerationLimit = 0; });
    reject([](auto& f) { f.accelerationLimit = maxFieldAcceleration + 1; });
    reject([](auto& f) { f.response = 1001; });
    reject([](auto& f) { f.speedLimit = 0; });
    reject([](auto& f) { f.start = -.1f; });
    reject([](auto& f) { f.rise = -1; });
    reject([](auto& f) { f.propagationSpeed = -1; });
    reject([&](auto& f) {
        f.enabled = false;
        f.strength = nan;
    });
    ForceField vertical = valid;
    vertical.direction = {0, 0, -1};
    invalid([&] { (void)sample(vertical, body(), Dimension::Layered); }, "zero projected direction");
    vertical.kind = FieldKind::Vortex;
    vertical.direction = {};
    invalid([&] { (void)sample(vertical, body()); }, "zero vortex axis");
    require(sample(vertical, body(), Dimension::Flat).contributions == 1, "planar axis is fixed");
    invalid([&] { (void)sample(valid, body(), Dimension(-1)); }, "dimension");
    for (double dt : {0., -1., 1.01, double(inf), double(nan)})
        invalid([&] { (void)sample(valid, body(), Dimension::Space, 0, dt); }, "invalid tick");
    for (double t : {-1., double(inf), double(nan)})
        invalid([&] { (void)sample(valid, body(), Dimension::Space, t); }, "invalid start");
    Scene scene;
    scene.fields = {valid, valid};
    scene.fields.back().enabled = false;
    scene.entities = {body(), body()};
    scene.entities.back().id = 2;
    invalid([&] { (void)applyFields(scene, 0, .25); }, "duplicate disabled ID");
    scene.fields.resize(1);
    scene.entities.back().velocity.z = nan;
    invalid([&] { (void)applyFields(scene, 0, .25); }, "bad target velocity");
    require(scene.entities.front().velocity == Vec3{}, "partially applied invalid batch");
    scene.fields.resize(maxFields + 1);
    for (std::size_t i = 0; i < scene.fields.size(); ++i)
        scene.fields[i].id = uint32_t(i + 1);
    invalid([&] { validateFields(scene.fields, Dimension::Space); }, "too many fields");
    scene.fields.pop_back();
    scene.fields.back().id = 0x7fffffffu;
    validateFields(scene.fields, Dimension::Space);
    require(sampleFields(scene.fields, Dimension::Space, body(), 0, 1).contributions == maxFields,
            "maximum field count");
}

void geometry() {
    for (auto dim : dimensions) {
        auto f = field(FieldKind::InverseSquare, 125);
        f.center = {4, 1, -3};
        f.softening = 3;
        auto e = body({8, 1, dim == Dimension::Space ? -3.f : 900.f});
        e.mass = 500;
        near(sample(f, e, dim).deltaVelocity.x, -4, "softened attraction");
        f.strength = -125;
        near(sample(f, e, dim).deltaVelocity.x, 4, "softened repulsion");
        e.mass = .0001f;
        near(sample(f, e, dim).deltaVelocity.x, 4, "mass independence");
        f.kind = FieldKind::Radial;
        f.strength = 15;
        near(sample(f, e, dim).deltaVelocity.x, -15, "radial plateau");
        e.position.x = 5;
        near(sample(f, e, dim).deltaVelocity.x, -5, "linear core");
        e.position.x = 4;
        for (auto kind : {FieldKind::Radial, FieldKind::InverseSquare}) {
            f.kind = kind;
            const auto zero = sample(f, e, dim);
            require(zero.deltaVelocity == Vec3{} && zero.contributions == 1 && zero.limited == 0,
                    "center is finite and directionless");
        }
        f.kind = FieldKind::Directional;
        f.direction = {3, 4, dim == Dimension::Space ? 0.f : 400.f};
        near(sample(f, e, dim).deltaVelocity.y, 12, "normalized direction");
        near(sample(f, e, dim).deltaVelocity.z, 0, "planar projection");
        f.direction = {0, -1e-30f, 0};
        near(sample(f, e, dim).deltaVelocity.y, -15, "tiny nonzero axis");
        f.radius = 6;
        f.feather = 2;
        e.position.x = 9.5f;
        near(sample(f, e, dim).deltaVelocity.y, -15 * .15625, "quarter smoothstep");
        e.position.x = 8;
        near(sample(f, e, dim).deltaVelocity.y, -15, "full inner face");
        e.position.x = 10;
        require(!sample(f, e, dim).contributions, "outer face excluded");
        f.feather = 0;
        require(!sample(f, e, dim).contributions, "hard outer face excluded");
        e.position.x = 9.5f;
        near(sample(f, e, dim).deltaVelocity.y, -15, "hard inner edge");
    }
    auto f = field(FieldKind::InverseSquare, 2);
    f.softening = .0001f;
    near(sample(f, body({0, 0, 1})).deltaVelocity.z, -2, "inverse square at one metre");
    near(sample(f, body({0, 0, 2})).deltaVelocity.z, -.5, "inverse square at two metres");
}

void activation() {
    auto f = field(FieldKind::Directional, 64);
    f.start = .25f;
    f.propagationSpeed = 4;
    f.rise = .5f;
    const auto e = body({2, 0, 0});
    const auto kick = [&](double t, double dt) { return sample(f, e, Dimension::Space, t, dt); };
    // Arrival at 0.75 s. The first half of a unit smoothstep integrates to 3/32.
    require(kick(.25, .5).contributions == 0, "front arriving at tick end");
    near(kick(.5, .5).deltaVelocity.y, -3, "first half of rise");
    near(kick(1, .5).deltaVelocity.y, -29, "rise and plateau");
    near(kick(.5, 1).deltaVelocity.y, -32, "full rise and plateau");
    near(kick(1.25, .5).deltaVelocity.y, -32, "settled field");
    f.rise = 0;
    near(kick(.5, .5).deltaVelocity.y, -16, "front crosses mid-tick");
    f.propagationSpeed = 0;
    near(kick(0, .5).deltaVelocity.y, -16, "uniform onset");
    f.start = 1;
    require(!kick(119. / 120, 1. / 120).contributions, "tick-edge activation");
    f.rise = 1e6f;
    near(kick(500001, .001).deltaVelocity.y, -.032, "small tick in a long ramp", 1e-8);
    near(kick(1e12, .001).deltaVelocity.y, -.064, "long-running plateau", 1e-8);
}

void filtering() {
    Scene s;
    s.dimension = Dimension::Layered;
    auto f = field(FieldKind::Directional, 10);
    f.mask = 0x40000000u;
    auto e = body({0, 0, -900});
    e.category = f.mask | 2;
    e.mask = 0;
    e.velocity.z = 17;
    e.angularVelocity = {2, 3, 4};
    s.entities.assign(7, e);
    for (std::size_t i = 0; i < s.entities.size(); ++i)
        s.entities[i].id = uint32_t(i + 1);
    s.entities[1].sensor = true;
    s.entities[2].category = 2;
    s.entities[3].body = Body::None;
    s.entities[4].body = Body::Static;
    s.entities[5].body = Body::Kinematic;
    s.entities[6].enabled = false;
    require(!applyFields(s, 0, .5).bodies, "empty path");
    s.fields = {f};
    s.fields[0].enabled = false;
    require(!applyFields(s, 0, .5).bodies, "disabled path");
    s.fields[0].enabled = true;
    s.fields[0].mask = 0;
    require(!applyFields(s, 0, .5).bodies, "zero mask");
    s.fields[0] = f;
    s.fields[0].strength = 0;
    require(!applyFields(s, 0, .5).bodies, "zero strength");
    s.fields[0] = f;
    const auto stats = applyFields(s, 0, .5);
    require(stats.bodies == 2 && stats.contributions == 2 && !stats.limited && !stats.aggregateLimits,
            "target accounting");
    for (std::size_t i = 0; i < s.entities.size(); ++i) {
        const auto& target = s.entities[i];
        require(target.velocity == Vec3{0, i < 2 ? -5.f : 0.f, 17}, "layer, body or sensor eligibility");
        require(target.position == e.position && target.angularVelocity == e.angularVelocity,
                "position or angular state changed");
    }
}

void vortex() {
    for (auto dim : dimensions) {
        auto f = field(FieldKind::Vortex, 2);
        f.direction = dim == Dimension::Space ? Vec3{0, 0, 9} : Vec3{4, 3, -7};
        f.response = 2;
        f.speedLimit = 5;
        auto e = body({3, 0, 0});
        e.velocity = {1, -1, 4};
        const double k = 1 - std::exp(-1.);
        const auto result = sample(f, e, dim, 0, .5);
        near(result.deltaVelocity.x, -k, "radial relaxation");
        near(result.deltaVelocity.y, 6 * k, "speed-capped vortex");
        near(result.deltaVelocity.z, dim == Dimension::Space ? -4 * k : 0, "axial relaxation");
        require(result.limited == 0, "speed cap counted as acceleration clipping");
        f.strength = -2;
        near(sample(f, e, dim, 0, .5).deltaVelocity.y, -4 * k, "reverse circulation");
        f.strength = 0;
        near(sample(f, e, dim, 0, .5).deltaVelocity.y, k, "stationary medium relaxes velocity");
        f.strength = 2;
        f.response = 1000;
        f.accelerationLimit = 5;
        e.velocity = {};
        const auto stiff = sample(f, e, dim);
        near(stiff.deltaVelocity.y, 5 * k, "acceleration-limited vortex");
        require(stiff.limited == 1, "vortex acceleration cap not reported");
    }
    auto f = field(FieldKind::Vortex, 2);
    f.direction = {0, 3, 4};
    const auto kick = sample(f, body({2, 0, 0}), Dimension::Space, 0, .5);
    near(kick.deltaVelocity.y, 3.2 * (1 - std::exp(-1.)), "tilted axis y");
    near(kick.deltaVelocity.z, -2.4 * (1 - std::exp(-1.)), "tilted axis z");
}

void overlap() {
    Scene s;
    auto a = field(FieldKind::Vortex, 2);
    a.direction = {0, 0, 1};
    a.response = 400;
    a.accelerationLimit = maxFieldAcceleration;
    auto b = a;
    b.id = 2;
    b.strength = -5;
    b.response = 100;
    auto c = field(FieldKind::Directional, -10);
    c.id = 3;
    s.fields = {a, b, c};
    Entity e = body({1, 0, 0});
    e.velocity.y = 3;
    // dv/dt = 400(2-v) + 100(-5-v) + 10. The equilibrium is 0.62 m/s.
    const auto once = sampleFields(s.fields, s.dimension, e, 0, 1);
    near(once.deltaVelocity.y, .62 - 3, "common-state relaxation");
    do {
        const auto p = sampleFields(s.fields, s.dimension, e, 0, 1);
        require(p.deltaVelocity == once.deltaVelocity && p.contributions == 3 && !p.limited,
                "document ordering changed result");
    } while (std::next_permutation(s.fields.begin(), s.fields.end(),
                                   [](const auto& x, const auto& y) { return x.id < y.id; }));
    c.strength = 1e12f;
    c.accelerationLimit = 8000;
    s.fields = {c, c};
    s.fields[1].id = 9;
    s.fields[1].direction = {1, 0, 0};
    s.entities = {body()};
    const auto combined = applyFields(s, 0, .25);
    require(combined.bodies == 1 && combined.contributions == 2 && combined.limited == 2 &&
                combined.aggregateLimits == 1,
            "combined or per-source limit accounting");
    const auto v = s.entities[0].velocity;
    near(v.x, 2500 / std::sqrt(2.), "combined bound x", .0002);
    near(v.y, -v.x, "combined bound preserves direction");
    s.fields[1].direction = {0, 1, 0};
    const auto cancelled = applyFields(s, 0, .25);
    require(cancelled.bodies == 1 && cancelled.contributions == 2 && cancelled.limited == 2 &&
                !cancelled.aggregateLimits && s.entities[0].velocity == v,
            "equal opposite contributions");
    auto singular = field(FieldKind::InverseSquare, 1e12f);
    singular.softening = .0001f;
    singular.accelerationLimit = 10;
    const auto bounded = sample(singular, body({.0001f, 0, 0}));
    require(bounded.limited == 1 && bounded.deltaVelocity.x == -10, "bounded near-center attraction");
    auto diagonal = field(FieldKind::Directional, maxFieldAcceleration);
    diagonal.direction = {1, 1, 1};
    diagonal.accelerationLimit = maxFieldAcceleration;
    const auto exact = sample(diagonal, body());
    require(!exact.limited && !exact.aggregateLimit, "normalization noise reported as clipping");
    diagonal.strength = std::nextafter(maxFieldAcceleration, std::numeric_limits<float>::infinity());
    const auto above = sample(diagonal, body());
    require(above.limited == 1 && !above.aggregateLimit, "one-float excess should clip at source only");
}

double orbit(int hz) {
    // With r=4 m, softening=3 m and mu=125 m³/s² the circular frequency
    // is exactly 1 rad/s. Use a kick followed by the solver's free drift.
    Scene s;
    auto f = field(FieldKind::InverseSquare, 125);
    f.softening = 3;
    s.fields = {f};
    s.entities = {body({4, 0, 0})};
    auto& e = s.entities[0];
    e.velocity.y = 4;
    const double dt = 1. / hz;
    double peakMomentumError = 0;
    for (int i = 0; i < 3 * hz; ++i) {
        const auto stats = applyFields(s, i * dt, dt);
        if (stats.contributions != 1 || stats.limited)
            throw std::runtime_error("inactive or clipped orbit");
        for (int j = 0; j < 2; ++j)
            e.position[j] += float(e.velocity[j] * dt);
        const double h = double(e.position.x) * e.velocity.y - double(e.position.y) * e.velocity.x;
        peakMomentumError = std::max(peakMomentumError, std::abs(h / 16 - 1));
    }
    const double error = std::hypot(e.position.x - 4 * std::cos(3.), e.position.y - 4 * std::sin(3.));
    require(peakMomentumError < 1e-5, "central angular momentum drift");
    std::cout << "Orbit " << hz << " Hz, position error " << error
              << " m, peak relative angular momentum error " << peakMomentumError << '\n';
    return error;
}

void benchmark() {
    using Clock = std::chrono::steady_clock;
    Scene s;
    for (int i = 0; i < 16; ++i) {
        auto f = field(FieldKind(i % 4), i & 1 ? -10.f : 10.f);
        f.id = uint32_t(i + 1);
        f.center = {float(i % 3), 0, 0};
        f.direction = {1, -1, 1};
        s.fields.push_back(f);
    }
    for (int i = 0; i < 256; ++i) {
        auto e = body({float(i % 16 - 8) * .4f, float(i / 16 - 8) * .4f, 0});
        e.id = uint32_t(i + 1);
        s.entities.push_back(e);
    }
    std::array<double, 400> ms;
    uint32_t minimum = 4096;
    for (int i = -80; i < int(ms.size()); ++i) {
        for (auto& e : s.entities)
            e.velocity = {};
        const auto start = Clock::now();
        const auto stats = applyFields(s, 1, 1. / 120);
        const auto end = Clock::now();
        minimum = std::min(minimum, stats.contributions);
        if (i >= 0)
            ms[i] = std::chrono::duration<double, std::milli>(end - start).count();
    }
    require(minimum == 4096, "incomplete field benchmark");
    std::sort(ms.begin(), ms.end());
    std::cout << "Field update only, 256 bodies times 16 fields, median " << .5 * (ms[199] + ms[200])
              << " ms, p95 " << ms[379] << " ms\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        std::cout << std::setprecision(8);
        validation();
        geometry();
        activation();
        filtering();
        vortex();
        overlap();
        const double e60 = orbit(60), e120 = orbit(120), e240 = orbit(240);
        require(e60 < .2 && e120 < .6 * e60 && e240 < .6 * e120, "orbit failed to converge");
        if (argc == 2 && std::string_view(argv[1]) == "--benchmark")
            benchmark();
        std::cout << checks << " field checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Field test failed after " << checks << " checks. " << e.what() << '\n';
        return 1;
    }
}
