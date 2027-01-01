// Deterministic solver-state and storage regression. Compile the same source
// with the prior engine and pass --baseline to observe its allocation costs.
// The old solver must still satisfy every numerical and replay assertion.
#include "engine/physics.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <numbers>
#include <stdexcept>
#include <string_view>
#include <utility>
#ifdef _MSC_VER
#include <malloc.h>
#endif

// Only the measured thread's replaceable C++ allocations are counted.
// Requested payload excludes allocator overhead, capacity already held,
// malloc calls internal to libraries and memory on other threads.
namespace {
struct Cost {
    std::uint64_t calls = 0, bytes = 0, largest = 0, aligned = 0;
};
thread_local Cost* recording = nullptr;
void* counted(void* p, std::size_t n, bool aligned = false) {
    if (!p)
        throw std::bad_alloc{};
    if (recording) {
        ++recording->calls;
        recording->bytes += n;
        recording->largest = std::max(recording->largest, std::uint64_t(n));
        recording->aligned += aligned;
    }
    return p;
}
void* alignedStorage(std::size_t n, std::align_val_t requested) {
    const auto alignment = std::max(std::size_t(requested), sizeof(void*));
#ifdef _MSC_VER
    void* p = _aligned_malloc(n ? n : 1, alignment);
#else
    void* p = nullptr;
    if (::posix_memalign(&p, alignment, n ? n : 1) != 0)
        throw std::bad_alloc{};
#endif
    return counted(p, n, true);
}
void releaseAligned(void* p) noexcept {
#ifdef _MSC_VER
    _aligned_free(p);
#else
    std::free(p);
#endif
}
template <class F> Cost measure(F run) {
    Cost cost;
    struct Restore {
        Cost* previous;
        ~Restore() { recording = previous; }
    } guard{std::exchange(recording, &cost)};
    run();
    return cost;
}
} // namespace
void* operator new(std::size_t n) {
    return counted(std::malloc(n ? n : 1), n);
}
void* operator new[](std::size_t n) {
    return ::operator new(n);
}
void* operator new(std::size_t n, std::align_val_t a) {
    return alignedStorage(n, a);
}
void* operator new[](std::size_t n, std::align_val_t a) {
    return alignedStorage(n, a);
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete[](void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}
void operator delete(void* p, std::align_val_t) noexcept {
    releaseAligned(p);
}
void operator delete[](void* p, std::align_val_t) noexcept {
    releaseAligned(p);
}
void operator delete(void* p, std::size_t, std::align_val_t) noexcept {
    releaseAligned(p);
}
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept {
    releaseAligned(p);
}

namespace {
using namespace meridian;
using U = std::uint32_t;
constexpr int ticks = 64;
constexpr std::size_t extras = 8192;
constexpr double period = 1. / 64;
constexpr std::array<U, 9> ids{53, 6, 88, 13, 2, 156, 17, 89, 41};
constexpr std::array<float, 9> masses{1, 1, 2, 4, 1, 4, 2, 1, 2};
constexpr U trigger = 29;
int checks = 0, failures = 0;
bool baseline = false;
std::string_view context;
double peakLoadError = 0;
double peakRigidSpeed = 0, peakRigidSpin = 0;

void check(bool ok, std::string_view what) {
    ++checks;
    if (!ok && ++failures <= 12)
        std::cerr << "FAIL " << context << " " << what << '\n';
}
void storage(bool ok, std::string_view what) {
    if (!baseline)
        check(ok, what);
}
void calibration() {
    context = "allocation counter";
    const auto cost = measure([] {
        void* p = ::operator new(31);
        void* q = ::operator new[](17);
        void* r = ::operator new(97, std::align_val_t{64});
        void* s = ::operator new[](13, std::align_val_t{32});
        ::operator delete(p);
        ::operator delete[](q);
        ::operator delete(r, std::align_val_t{64});
        ::operator delete[](s, std::align_val_t{32});
    });
    check(cost.calls == 4 && cost.bytes == 158 && cost.largest == 97 && cost.aligned == 2,
          "ordinary, array and over-aligned requested bytes");
    check(!recording && !measure([] {}).calls, "empty measurement has no observer allocation");
}

// Compare fields, including the signs of floating-point zero, without
// reading padding, entity pointers or allocator-dependent capacities.
U bits(float v) {
    return std::bit_cast<U>(v);
}
bool same(Vec3 a, Vec3 b) {
    return bits(a.x) == bits(b.x) && bits(a.y) == bits(b.y) && bits(a.z) == bits(b.z);
}
bool same(const Entity& a, const Entity& b) {
    return a.id == b.id && same(a.position, b.position) && same(a.velocity, b.velocity) &&
           same(a.rotation, b.rotation) && same(a.angularVelocity, b.angularVelocity);
}
bool same(const Contact& a, const Contact& b) {
    return a.a == b.a && a.b == b.b && same(a.normal, b.normal) && bits(a.depth) == bits(b.depth) &&
           same(a.point, b.point) && a.pointCount == b.pointCount &&
           bits(a.normalImpulse) == bits(b.normalImpulse) && a.sensor == b.sensor;
}
bool same(const PhysicsStats& a, const PhysicsStats& b) {
    return a.substeps == b.substeps && a.sweepEvents == b.sweepEvents && a.substepLimit == b.substepLimit &&
           a.sweepLimit == b.sweepLimit && a.spinLimit == b.spinLimit && a.angularSweeps == b.angularSweeps &&
           a.angularSweepLimit == b.angularSweepLimit && a.fields.bodies == b.fields.bodies &&
           a.fields.contributions == b.fields.contributions && a.fields.limited == b.fields.limited &&
           a.fields.aggregateLimits == b.fields.aggregateLimits;
}
bool same(const Physics& a, const Physics& b) {
    return a.time() == b.time() && same(a.stats, b.stats) && a.contacts.size() == b.contacts.size() &&
           std::equal(a.contacts.begin(), a.contacts.end(), b.contacts.begin(),
                      [](const Contact& x, const Contact& y) { return same(x, y); });
}
bool equalTail(const Scene& compact, const Scene& padded) {
    return compact.entities.size() <= padded.entities.size() &&
           std::equal(compact.entities.rbegin(), compact.entities.rend(), padded.entities.rbegin(),
                      [](const Entity& a, const Entity& b) { return same(a, b); });
}
// Stable text comparison between builds on the same toolchain. The
// independent assertions below compare actual states rather than hashes.
struct Trace {
    std::uint64_t value = 14695981039346656037ull;
    void add(std::uint64_t v) { value = (value ^ v) * 1099511628211ull; }
    void add(Vec3 v) {
        add(bits(v.x));
        add(bits(v.y));
        add(bits(v.z));
    }
    void record(const Physics& p, const Scene& s, std::size_t skip = 0) {
        add(std::bit_cast<std::uint64_t>(p.time()));
        add(p.stats.substeps);
        add(p.stats.sweepEvents);
        add(p.stats.angularSweeps);
        add(p.stats.sweepLimit);
        add(p.stats.substepLimit);
        add(p.stats.angularSweepLimit);
        add(p.stats.spinLimit);
        add(p.stats.fields.bodies);
        add(p.stats.fields.contributions);
        add(p.stats.fields.limited);
        add(p.stats.fields.aggregateLimits);
        add(s.entities.size() - skip);
        for (std::size_t i = skip; i < s.entities.size(); ++i) {
            const auto& e = s.entities[i];
            add(e.id);
            add(e.position);
            add(e.velocity);
            add(e.rotation);
            add(e.angularVelocity);
        }
        add(p.contacts.size());
        for (const auto& c : p.contacts) {
            add(c.a);
            add(c.b);
            add(c.normal);
            add(c.point);
            add(c.pointCount);
            add(bits(c.depth));
            add(bits(c.normalImpulse));
            add(c.sensor);
        }
    }
};

enum class Path { Locked, Rigid, Continuous };
Scene world(Dimension dim = Dimension::Space) {
    Scene s;
    s.dimension = dim;
    s.physics.hz = 64;
    s.physics.gravity = {0, -16, 0};
    s.physics.damping = s.physics.angularDamping = 0;
    s.physics.iterations = 8;
    s.physics.maxSubsteps = 16;
    return s;
}
Entity body(U id, Body kind, Vec3 position) {
    Entity e;
    e.id = id;
    e.body = kind;
    e.position = position;
    e.restitution = e.friction = 0;
    return e;
}
void inactive(Scene& s) {
    s.entities.reserve(extras + 12);
    for (U i = 0; i < extras; ++i) {
        auto& e = s.entities.emplace_back();
        e.id = 1000 + i;
        e.enabled = (i % 4) != 0;
        e.body = e.enabled ? Body::None : Body::Dynamic;
        e.rotateBody = true;
        e.angularVelocity.z = 120;
        e.velocity = {5, -12, 3};
        e.position = {float(i % 83), .5f, 0};
    }
}
Scene stack(Path path, bool fast, bool padded = false, Dimension dim = Dimension::Space) {
    auto s = world(dim);
    if (padded)
        inactive(s);
    s.physics.continuous = path == Path::Continuous;
    // Neither IDs nor the input order follow the physical load chain.
    for (int i : {8, 0, 4, 6, 1, 2, 7, 3, 5}) {
        auto e = body(ids[i], i ? Body::Dynamic : Body::Static, {0, float(i) - .5f, 0});
        e.mass = masses[i];
        if (!i)
            e.size = {4, 1, 4};
        e.rotateBody = path != Path::Locked;
        s.entities.push_back(e);
    }
    auto sensor = body(trigger, Body::Static, {0, 4, 0});
    sensor.size = {2, 8, 2};
    sensor.sensor = true;
    s.entities.push_back(sensor);
    if (fast) {
        // Travel 7 m per tick on a separate track. ceil(7/0.45)=16.
        // At 16 substeps both travel and the gravity drift are dyadic.
        auto runner = body(271, Body::Kinematic, {128, 12, 0});
        runner.velocity.x = 448;
        s.entities.push_back(runner);
    }
    return s;
}

struct Interface {
    U a, b;
    float up, load, height;
    bool sensor;
};
std::array<Interface, 16> expected() {
    std::array<Interface, 16> out{};
    float above = 0;
    for (int i = 8; i > 0; --i) {
        // With g=16 m/s², dt=1/64 s and no drag, each kg adds exactly
        // 1/4 N s at every interface below it, once per complete tick.
        above += masses[i];
        const auto top = ids[i], bottom = ids[i - 1];
        out[i - 1] = {std::min(top, bottom), std::max(top, bottom), bottom < top ? 1.f : -1.f,
                      above * .25f,          float(i - 1),          false};
        out[8 + i - 1] = {std::min(top, trigger), std::max(top, trigger), 0, 0, 0, true};
    }
    std::sort(out.begin(), out.end(),
              [](const Interface& a, const Interface& b) { return a.a == b.a ? a.b < b.b : a.a < b.a; });
    return out;
}
bool atRest(const Entity& e, Path path) {
    if (path == Path::Locked)
        return e.velocity == Vec3{} && e.angularVelocity == Vec3{};
    // Clipping the broad floor to the box gives the rigid contact arms a
    // roundoff-scale asymmetry. Allow eight double epsilons of one gravity
    // kick, also expressed as angular speed at a half-metre lever arm.
    constexpr double speedLimit = 8 * std::numeric_limits<double>::epsilon() * (16 * period);
    constexpr double spinLimit = speedLimit / .5 * (180 / std::numbers::pi);
    const double speed = std::abs(double(e.velocity.y));
    const double spin = std::hypot(double(e.angularVelocity.x), double(e.angularVelocity.z));
    peakRigidSpeed = std::max(peakRigidSpeed, speed);
    peakRigidSpin = std::max(peakRigidSpin, spin);
    return e.velocity.x == 0 && e.velocity.z == 0 && e.angularVelocity.y == 0 && speed <= speedLimit &&
           spin <= spinLimit;
}
void verifyStack(const Physics& p, const Scene& s, Path path, bool fast, int completed) {
    static const auto want = expected();
    PhysicsStats stats;
    stats.substeps = fast ? 16u : 1u;
    check(p.time() == completed * period && same(p.stats, stats), "time, substep count and solver limits");
    check(p.contacts.size() == want.size(), "exactly eight solid and eight sensor pairs");
    if (p.contacts.size() != want.size())
        return;
    const U points = path == Path::Locked ? 1u : (s.dimension == Dimension::Space ? 4u : 2u);
    for (std::size_t i = 0; i < want.size(); ++i) {
        const auto& w = want[i];
        const auto& c = p.contacts[i];
        check(c.a == w.a && c.b == w.b && c.sensor == w.sensor, "sorted interface identity and type");
        const auto error = std::abs(double(c.normalImpulse) - w.load);
        peakLoadError = std::max(peakLoadError, error);
        check(error <= (w.sensor ? 0. : 2e-6), "transmitted impulse and unloaded sensor");
        if (!w.sensor)
            check(c.normal == Vec3{0, w.up, 0} && c.pointCount == points &&
                      std::abs(c.point.y - w.height) < .005f && c.depth >= 0 && c.depth < .005f,
                  "normal direction, manifold and interface height");
    }
    for (int i = 1; i <= 8; ++i) {
        const auto bodyIt =
            std::find_if(s.entities.begin(), s.entities.end(), [&](const auto& e) { return e.id == ids[i]; });
        check(bodyIt != s.entities.end() && bodyIt->position == Vec3{0, float(i) - .5f, 0} &&
                  bodyIt->rotation == Vec3{} && atRest(*bodyIt, path),
              "stationary mass remains at rest");
    }
    if (fast)
        check(s.entities.back().position == Vec3{float(128 + 7 * completed), 12, 0},
              "independent kinematic displacement");
}
void add(Cost& a, Cost b) {
    a.calls += b.calls;
    a.bytes += b.bytes;
    a.largest = std::max(a.largest, b.largest);
    a.aligned += b.aligned;
}
void row(std::string_view label, const Scene& s, const Physics& p, Cost first, Cost warm,
         const Trace& trace) {
    std::cout << label << ' ' << s.entities.size() << ' ' << p.stats.substeps << ' ' << p.contacts.size()
              << ' ' << first.calls << ' ' << first.bytes << ' ' << first.largest << ' ' << warm.calls << ' '
              << warm.bytes << ' ' << warm.largest << ' ' << std::hex << trace.value << std::dec << '\n';
    storage(!warm.calls && !warm.bytes, "warm step allocated");
}
void profiles(std::string_view label, Path path, bool fast, Dimension dim) {
    context = label;
    auto s = stack(path, fast, false, dim), padded = stack(path, fast, true, dim);
    Physics p, q;
    const auto first = measure([&] { p.step(s); });
    const auto paddedFirst = measure([&] { q.step(padded); });
    storage(first.calls == paddedFirst.calls && first.bytes == paddedFirst.bytes &&
                first.largest == paddedFirst.largest,
            "inactive prefix increased cold solver storage");
    Trace trace, paddedTrace;
    Cost warm{}, paddedWarm{};
    for (int i = 0; i <= ticks; ++i) {
        if (i) {
            add(warm, measure([&] { p.step(s); }));
            add(paddedWarm, measure([&] { q.step(padded); }));
        }
        verifyStack(p, s, path, fast, i + 1);
        check(same(p, q) && equalTail(s, padded), "bitwise identity after adding inactive entities");
        trace.record(p, s);
        paddedTrace.record(q, padded, extras);
    }
    check(trace.value == paddedTrace.value, "entire compact and inactive-heavy traces agree");
    bool unmodified = true;
    for (std::size_t i = 0; i < extras; ++i) {
        const auto& e = padded.entities[i];
        unmodified &= e.id == 1000 + i && e.position == Vec3{float(i % 83), .5f, 0} &&
                      e.velocity == Vec3{5, -12, 3} && e.rotation == Vec3{} &&
                      e.angularVelocity == Vec3{0, 0, 120};
    }
    check(unmodified, "all disabled and visual objects unchanged");
    row(label, s, p, first, warm, trace);
    row("  +inactive", padded, q, paddedFirst, paddedWarm, paddedTrace);
    // Force scene vector destruction and replace it with a compact one.
    // No proxy address from the old scene may survive the public reset.
    q.reset();
    padded = stack(path, fast, false, dim);
    const auto resume = measure([&] { q.step(padded); });
    storage(!resume.calls, "reset lost reusable capacity");
    verifyStack(q, padded, path, fast, 1);
}

void noMobile(bool statics, bool continuous) {
    context =
        statics ? (continuous ? "static-ccd" : "static-rotated") : (continuous ? "visual-ccd" : "visual");
    auto s = world();
    inactive(s);
    s.physics.continuous = continuous;
    if (statics) {
        auto a = body(7, Body::Static, {});
        a.rotateBody = true;
        a.rotation.z = 22;
        a.angularVelocity.z = 90;
        auto b = body(9, Body::Static, {.25f, 0, 0});
        b.sensor = true;
        s.entities.push_back(a);
        s.entities.push_back(b);
    }
    Physics p;
    const auto before = s;
    const auto first = measure([&] { p.step(s); });
    const auto warm = measure([&] {
        for (int i = 0; i < ticks; ++i)
            p.step(s);
    });
    Trace trace;
    trace.record(p, s);
    row(context, s, p, first, warm, trace);
    storage(!first.calls && !first.bytes, "allocations without mobile physics");
    PhysicsStats stats;
    stats.substeps = 1;
    check(p.contacts.empty() && same(p.stats, stats) && p.time() == (ticks + 1) * period &&
              equalTail(s, before),
          "static and inactive ticks leave poses intact and advance time");
    if (statics) {
        const auto hits = p.overlaps(s, 7);
        const auto ray = p.raycast(s, {-3, 0, 0}, {1, 0, 0}, 10);
        check(hits.size() == 1 && hits[0].a == 7 && hits[0].b == 9 && hits[0].sensor && ray && ray->id == 7,
              "explicit geometry queries survive automatic static-pair suppression");
    }
}

void activation() {
    context = "incremental activation";
    constexpr U count = 256;
    auto s = world();
    s.entities.reserve(count);
    // Isolate proxy growth from contact growth. Only the first body moves,
    // along a track parallel to the stationary row at a 4 m separation.
    for (U i = 0; i < count; ++i)
        s.entities.push_back(body(i + 1, i ? Body::None : Body::Kinematic, {float(2 * i), i ? 4.f : 0.f, 0}));
    s.entities[0].velocity.x = 32;
    Physics p;
    const auto first = measure([&] { p.step(s); });
    Cost growth, shrink;
    Trace trace;
    for (U i = 1; i < count; ++i) {
        s.entities[i].body = Body::Static;
        add(growth, measure([&] { p.step(s); }));
        check(p.contacts.empty() && p.stats.substeps == 2 && s.entities[0].position.x == (i + 1) * .5f,
              "new proxies did not disturb kinematic travel");
        trace.record(p, s);
    }
    for (U i = count - 1; i > 0; --i) {
        s.entities[i].body = Body::None;
        add(shrink, measure([&] { p.step(s); }));
        check(p.contacts.empty() && s.entities[0].position.x == (2 * count - i) * .5f,
              "removed proxies cannot leave contacts");
    }
    // Bound cumulative requested payload independently of the ABI's proxy size.
    // A tight reserve on every activation would allocate 255 times.
    storage(first.calls == 1 && first.bytes > 0 && growth.calls <= 15 &&
                growth.bytes <= 4 * count * first.bytes && !shrink.calls,
            "amortized growth followed by allocation-free deactivation");
    check(p.time() == (2 * count - 1) * period, "activation clock");
    std::cout << "Activation to " << count << " colliders, initial calls/bytes " << first.calls << '/'
              << first.bytes << ", growth " << growth.calls << '/' << growth.bytes << ", shrink "
              << shrink.calls << '/' << shrink.bytes << ", trace " << std::hex << trace.value << std::dec
              << '\n';
}

void copyAndRestart(Path path) {
    context = "copy and restart";
    auto s = stack(path, true);
    Physics source;
    for (int i = 0; i < 3; ++i)
        source.step(s);
    check(source.advance(s, period / 2) == 0, "half tick retained");
    Physics assigned;
    {
        auto unrelated = stack(path == Path::Locked ? Path::Rigid : Path::Locked, false);
        assigned.step(unrelated);
    }
    Physics copied(source);
    assigned = source;
    check(same(source, copied) && same(copied, assigned) && !source.contacts.empty() &&
              source.contacts.data() != copied.contacts.data() &&
              assigned.contacts.data() != copied.contacts.data(),
          "copy owns an independent ordered contact list and clock");
    auto a = s, b = s;
    source.reset();
    check(source.time() == 0 && source.contacts.empty() && same(source.stats, PhysicsStats{}),
          "reset clears the public result");
    check(copied.advance(a, period / 2) == 1 && assigned.advance(b, period / 2) == 1,
          "copy constructor and assignment both preserve the pending fraction");
    verifyStack(copied, a, path, true, 4);
    check(same(copied, assigned) && equalTail(a, b), "copies resume identically after the original is reset");
    auto fresh = stack(path, true);
    check(source.advance(fresh, period / 2) == 0 && source.advance(fresh, period / 2) == 1,
          "reset discarded the previous half tick");
    verifyStack(source, fresh, path, true, 1);
    check(s.entities.back().position.x == 149, "new ticks never write through retired scene addresses");
}

void onlyTrigger() {
    context = "sole mobile sensor";
    for (bool continuous : {false, true}) {
        auto s = world(Dimension::Layered);
        s.physics.continuous = continuous;
        auto moving = body(90, Body::Kinematic, {0, 0, 12});
        moving.sensor = moving.rotateBody = true;
        moving.angularVelocity.z = 64;
        s.entities = {body(3, Body::Static, {}), moving};
        auto& field = s.fields.emplace_back();
        field.id = 1;
        field.kind = FieldKind::Directional;
        field.direction = {1, 0, 0};
        field.strength = 8;
        Physics p;
        p.step(s);
        check(p.contacts.size() == 1 && p.contacts[0].sensor && !p.contacts[0].normalImpulse &&
                  std::abs(s.entities.back().rotation.z - 1) < 1e-5f && !p.stats.fields.bodies,
              "stationary kinematic trigger still turns and reports contact");
        auto& e = s.entities.back();
        e.body = Body::Dynamic;
        e.angularVelocity = {};
        p.step(s);
        check(p.stats.fields.bodies == 1 && p.stats.fields.contributions == 1 && p.contacts.size() == 1 &&
                  p.contacts[0].sensor && e.velocity == Vec3{.125f, -.25f, 0} &&
                  e.position == Vec3{1.f / 512, -1.f / 256, 12},
              "dynamic sensor is kicked before drift and keeps its layer");
        e.enabled = false;
        const auto snapshot = p;
        field.id = 0;
        bool rejected = false;
        try {
            p.step(s);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        check(rejected && same(p, snapshot), "no-mobile path cannot bypass invalid field preflight");
        field.id = 1;
        p.step(s);
        check(p.time() == 3 * period && p.contacts.empty() && !p.stats.fields.bodies && p.stats.substeps == 1,
              "removing the last mobile clears prior sensor history");
    }
}

void swept() {
    context = "swept";
    auto s = world();
    s.physics.continuous = true;
    s.physics.gravity = {};
    auto ball = body(31, Body::Dynamic, {-2, 0, 0});
    ball.collider = Collider::Sphere;
    ball.size = {.5f, .5f, .5f};
    ball.velocity.x = 256;
    ball.restitution = 1;
    auto wall = body(6, Body::Static, {});
    wall.size = {.5f, 2, 2};
    auto gate = body(4, Body::Static, {-1.25f, 0, 0});
    gate.size = {.125f, 2, 2};
    gate.sensor = true;
    s.entities = {ball, wall, gate};
    Physics p;
    Cost first{}, warm{};
    Trace trace;
    for (int i = 0; i <= ticks; ++i) {
        s.entities[0] = ball;
        add(i ? warm : first, measure([&] { p.step(s); }));
        trace.record(p, s);
        // The center travels 1.5 m before impact, then 2.5 m back.
        // Two passes through the sensor must merge without bearing load.
        check(p.stats.sweepEvents == 1 && !p.stats.sweepLimit && p.contacts.size() == 2 &&
                  p.contacts[0].a == 4 && p.contacts[0].b == 31 && p.contacts[0].sensor &&
                  p.contacts[0].normalImpulse == 0 && p.contacts[1].a == 6 && p.contacts[1].b == 31 &&
                  !p.contacts[1].sensor && p.contacts[1].normalImpulse == 512,
              "sorted duplicate crossings and elastic rebound");
        check(std::abs(s.entities[0].position.x + 3) < 2e-6f && s.entities[0].velocity.x == -256,
              "swept body reaches its analytic endpoint");
    }
    row(context, s, p, first, warm, trace);
}

void histories() {
    context = "changing topology";
    Physics reused;
    Trace trace;
    for (Dimension dim : {Dimension::Flat, Dimension::Space, Dimension::Layered}) {
        // Repeatedly change storage size, solver, entity addresses and
        // contact graph. Feed the control only compact, fresh scenes.
        {
            auto large = stack(Path::Locked, true, true);
            reused.step(large);
        }
        reused.reset();
        auto s = world(dim);
        auto floor = body(11, Body::Static, {0, -.5f, 0});
        floor.size = {32, 1, 12};
        floor.friction = .75f;
        auto slider = body(3, Body::Dynamic, {0, .51f, 0});
        slider.rotateBody = true;
        slider.friction = .5f;
        slider.velocity = {1.75f, -1, 0};
        slider.rotation.z = 13;
        slider.angularVelocity.z = 45;
        s.entities = {slider, floor};
        auto control = s;
        Physics fresh;
        bool slid = false;
        for (int i = 0; i < ticks; ++i) {
            if (i == 4 || i == 24) {
                auto gate = body(U(100 + i), Body::Static, {0, 1, 0});
                gate.sensor = true;
                gate.size = {16, 4, 4};
                s.entities.push_back(gate);
                control.entities.push_back(gate);
            }
            if (i == 15 || i == 41) {
                s.entities.pop_back();
                control.entities.pop_back();
            }
            // Relocate storage on one side only, before stepping.
            s = Scene(s);
            fresh.step(control);
            reused.step(s);
            check(same(reused, fresh) && equalTail(control, s),
                  "bitwise rigid state, contacts and friction trace");
            const auto& e = s.entities.front();
            slid |= !reused.contacts.empty() && e.velocity.x != 1.75f && e.angularVelocity.z != 45;
            trace.record(reused, s);
        }
        check(slid, "friction fixture exercises tangential and angular response");
    }
    std::cout << "Changing scene trace " << std::hex << trace.value << std::dec << '\n';
}
} // namespace

int main(int argc, char** argv) {
    baseline = argc == 2 && std::string_view(argv[1]) == "--baseline";
    if (argc != 1 && !baseline) {
        std::cerr << "Usage: test-qa-physics-storage [--baseline]\n";
        return 2;
    }
    try {
        calibration();
        std::cout << (baseline ? "Baseline, storage gates disabled" : "Storage gates enforced")
                  << ", cold first step and " << ticks << " further steps, requested C++ allocation bytes\n"
                  << "case entities substeps contacts cold_calls cold_bytes cold_max warm_calls warm_bytes "
                     "warm_max trace\n";
        profiles("locked", Path::Locked, false, Dimension::Space);
        profiles("locked-16", Path::Locked, true, Dimension::Flat);
        profiles("rigid", Path::Rigid, false, Dimension::Space);
        profiles("rigid-16", Path::Rigid, true, Dimension::Layered);
        profiles("rigid-ccd", Path::Continuous, false, Dimension::Space);
        for (bool continuous : {false, true}) {
            noMobile(false, continuous);
            noMobile(true, continuous);
        }
        swept();
        activation();
        copyAndRestart(Path::Locked);
        copyAndRestart(Path::Rigid);
        onlyTrigger();
        histories();
    } catch (const std::exception& e) {
        ++failures;
        std::cerr << "FAIL " << context << " raised " << e.what() << '\n';
    }
    std::cout << "Peak support impulse error " << peakLoadError << " N s\n"
              << "Peak rigid rest residuals " << peakRigidSpeed << " m/s and " << peakRigidSpin << " deg/s\n"
              << checks << " storage QA checks and " << failures << " failures\n";
    return failures != 0;
}
