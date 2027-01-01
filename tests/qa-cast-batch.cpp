// Independent batch acceptance. Check known geometry as well as exact scalar
// equivalence. The allocation counter only observes this thread's replaceable
// C++ allocation functions. Scene setup, scalar references and I/O run outside it.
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
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>
#ifdef _MSC_VER
#include <malloc.h>
#endif

namespace {
struct Cost {
    std::size_t calls = 0, bytes = 0;
};
thread_local Cost* counter = nullptr;
void* count(void* p, std::size_t bytes) {
    if (!p)
        throw std::bad_alloc{};
    if (counter) {
        ++counter->calls;
        counter->bytes += bytes;
    }
    return p;
}
void freeAligned(void* p) noexcept {
#ifdef _MSC_VER
    _aligned_free(p);
#else
    std::free(p);
#endif
}
template <class F> Cost measured(F call) {
    Cost result;
    struct Restore {
        Cost* old;
        ~Restore() { counter = old; }
    } guard{std::exchange(counter, &result)};
    call();
    return result;
}
} // namespace

void* operator new(std::size_t n) {
    return count(std::malloc(n ? n : 1), n);
}
void* operator new[](std::size_t n) {
    return ::operator new(n);
}
void* operator new(std::size_t n, std::align_val_t a) {
    const auto align = std::max(std::size_t(a), sizeof(void*));
#ifdef _MSC_VER
    void* p = _aligned_malloc(n ? n : 1, align);
#else
    void* p = nullptr;
    if (::posix_memalign(&p, align, n ? n : 1) != 0)
        throw std::bad_alloc{};
#endif
    return count(p, n);
}
void* operator new[](std::size_t n, std::align_val_t a) {
    return ::operator new(n, a);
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
    freeAligned(p);
}
void operator delete[](void* p, std::align_val_t) noexcept {
    freeAligned(p);
}
void operator delete(void* p, std::size_t, std::align_val_t) noexcept {
    freeAligned(p);
}
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept {
    freeAligned(p);
}

namespace {
using namespace meridian;
using U = std::uint32_t;
using Query = SphereCastQuery;
using Result = std::optional<SphereCastHit>;
using Inputs = std::span<const Query>;
using Outputs = std::span<Result>;
constexpr float inf = std::numeric_limits<float>::infinity();
constexpr float nanValue = std::numeric_limits<float>::quiet_NaN();
constexpr Vec3 right{1, 0, 0}, left{-1, 0, 0};
const Result poison = SphereCastHit{0xfedcba98u, {1, -2, 3}, {4, 5, -6}, {-0.f, 0, -1}, 123, true, true};
std::size_t calls = 0, lanes = 0, checks = 0, failures = 0;
Cost total;
void check(bool ok, std::string_view why, std::size_t lane = 0) {
    ++checks;
    if (!ok && ++failures <= 16)
        std::cerr << "FAIL batch " << calls << " lane " << lane << " " << why << '\n';
}
void calibrate() {
    const auto c = measured([] {
        void* p = ::operator new(7);
        void* a = ::operator new[](13, std::align_val_t{64});
        ::operator delete(p);
        ::operator delete[](a, std::align_val_t{64});
    });
    check(c.calls == 2 && c.bytes == 20 && !counter && !measured([] {}).calls,
          "allocation calibration and empty measurement");
}
bool same(float a, float b) {
    return std::bit_cast<U>(a) == std::bit_cast<U>(b);
}
bool same(Vec3 a, Vec3 b) {
    return same(a.x, b.x) && same(a.y, b.y) && same(a.z, b.z);
}
bool same(const Query& a, const Query& b) {
    const auto& x = a.filter;
    const auto& y = b.filter;
    return same(a.origin, b.origin) && same(a.direction, b.direction) && same(a.maxDistance, b.maxDistance) &&
           same(a.radius, b.radius) && x.category == y.category && x.mask == y.mask && x.ignore == y.ignore &&
           x.includeSensors == y.includeSensors && x.includeSolids == y.includeSolids;
}
bool same(const Result& a, const Result& b) {
    if (!a || !b)
        return bool(a) == bool(b);
    return a->id == b->id && a->sensor == b->sensor && a->initialOverlap == b->initialOverlap &&
           same(a->center, b->center) && same(a->point, b->point) && same(a->normal, b->normal) &&
           same(a->distance, b->distance);
}
void batch(const Physics& p, const Scene& s, Inputs input, Outputs out) {
    // Snapshot inputs first. No scalar warm-up before the initial call.
    std::vector<Query> saved;
    if (!input.empty())
        saved.assign(input.begin(), input.end());
    const auto c = measured([&] { p.sphereCastBatch(s, input, out); });
    ++calls;
    lanes += input.size();
    total.calls += c.calls;
    total.bytes += c.bytes;
    check(!c.calls && !c.bytes, "valid call allocated");
    for (std::size_t i = 0; i < saved.size(); ++i) {
        const auto& q = saved[i];
        check(same(input[i], q), "query or filter changed", i);
        const auto reference = p.sphereCast(s, q.origin, q.direction, q.maxDistance, q.radius, q.filter);
        check(same(out[i], reference), "result differs from scalar bits, order or presence", i);
    }
}
Entity body(U id, Vec3 pos, Collider shape = Collider::Box) {
    Entity e;
    e.id = id;
    e.position = pos;
    e.collider = shape;
    e.size = {2, 2, 2};
    e.body = Body::Static;
    return e;
}
Scene pairScene(Dimension dim) {
    Scene s;
    s.dimension = dim;
    const float z = dim == Dimension::Space ? 0.f : -71.f;
    auto box = body(41, {0, 0, z}), sphere = body(7, {0, 7, z}, Collider::Sphere);
    box.category = 2;
    box.mask = 4;
    sphere.sensor = true;
    sphere.body = Body::Kinematic;
    sphere.category = 8;
    sphere.mask = 16;
    sphere.size = {2, 4, dim == Dimension::Space ? 6.f : .25f};
    s.entities = {sphere, box};
    return s;
}
void known(const Result& h, U id, float distance, Vec3 center, Vec3 point, Vec3 normal, bool sensor = false) {
    check(h && h->id == id && h->distance == distance && h->sensor == sensor &&
              h->initialOverlap == (distance == 0) && h->center == center && h->point == point &&
              h->normal == normal,
          "analytic hit geometry and flags");
}
void geometry(const Physics& p, Dimension dim) {
    const auto s = pairScene(dim);
    const float z = dim == Dimension::Space ? 0.f : 43.f;
    const Vec3 edge{-5, 1.75f, z}, chord{-5, 8.5f, z};
    // The last few lanes straddle the old scalar tangent and endpoint cases.
    const Vec3 grazing{-1.9375f, 5.625f, z}, scaled{2977464, 5582745, 0}, start{-3.375f, -.546875f, z};
    const std::array<Query, 17> q{{{edge, {7, 0, 0}, 3, 1.25f},
                                   {edge, right, std::nextafter(3.f, 0.f), 1.25f},
                                   {chord, right, 3, 1.5f, {16, 8, true, 0, false}},
                                   {chord, right, 3, 1.5f, {16, 8, false, 0, true}},
                                   {chord, right, 3, 1.5f, {4, 8}},
                                   {chord, right, 3, 1.5f, {16, 2}},
                                   {chord, right, 3, 1.5f, {16, 8, true, 7}},
                                   {{0, 0, z}, right, 0, .25f},
                                   {{0, 0, z}, right, 0, 0},
                                   {{-5, 0, z}, right, 4, 0, {4, 2, false}},
                                   {edge, right, 10, 0},
                                   {{-5, 0, z}, {1, 0, nanValue}, 5, .5f},
                                   {grazing, scaled, 2.125f, .0625f},
                                   {grazing, scaled, 10, std::nextafter(.0625f, 0.f)},
                                   {start, {24, 7, 0}, 1.953125f, .5f},
                                   {start, {24, 7, 0}, std::nextafter(1.953125f, 0.f), .5f},
                                   {edge, right, 3, 1.25f}}};
    std::array<Result, q.size()> h;
    h.fill(poison);
    batch(p, s, q, h);
    // Offset 3/4 on a 5/4 radius leaves 1 metre along the approach.
    known(h[0], 41, 3, {-2, 1.75f, z}, {-1, 1, z}, {-.8f, .6f, 0});
    // The 1 m target and 1.5 m probe form a 3:4:5 chord.
    known(h[2], 7, 3, {-2, 8.5f, z}, {-.8f, 7.6f, z}, {-.8f, .6f, 0}, true);
    for (int i : {1, 3, 4, 5, 6, 10, 13, 15})
        check(!h[i], "miss clears poisoned slot", i);
    known(h[7], 41, 0, {0, 0, z}, {1, 0, z}, right);
    known(h[8], 41, 0, {0, 0, z}, {0, 0, z}, left);
    known(h[9], 41, 4, {-1, 0, z}, {-1, 0, z}, left);
    if (dim == Dimension::Space)
        check(!h[11], "invalid Z in space");
    else
        known(h[11], 41, 3.5f, {-1.5f, 0, z}, {-1, 0, z}, left);
    known(h[12], 7, 2.125f, {-.9375f, 7.5f, z}, {-15.f / 17, 127.f / 17, z}, {-15.f / 17, 8.f / 17, 0}, true);
    known(h[14], 41, 1.953125f, {-1.5f, 0, z}, {-1, 0, z}, left);
    check(same(h[0], h.back()), "repeated queries remain in position");
}

Query variant(U i) {
    // Vary origin even among neighboring hits. This detects duplicated rows
    // across block boundaries without relying on scene iteration order.
    Query q{{-8 - float(i % 65536) / 8192.f, -0.f, 0}, {1, 0, 0}, inf, .5f};
    switch (i % 19) {
    case 0:
        break;
    case 1:
        q.direction = left;
        break;
    case 2:
        q.radius = 0;
        break;
    case 3:
        q.radius = nanValue;
        break;
    case 4:
        q.origin.y = 7;
        q.filter.includeSolids = false;
        break;
    case 5:
        q.direction = {};
        break;
    case 6:
        q.direction.x = std::numeric_limits<float>::denorm_min();
        break;
    case 7:
        q.radius = -1;
        break;
    case 8:
        q.filter.mask = 0;
        break;
    case 9:
        q.maxDistance = nanValue;
        break;
    case 10:
        q.direction.y = inf;
        break;
    case 11:
        q.origin = {0, 7, -0.f};
        q.maxDistance = 0;
        break;
    case 12:
        q.origin.z = inf;
        break;
    case 13:
        q.direction.x = std::numeric_limits<float>::max();
        break;
    case 14:
        q.maxDistance = -1;
        break;
    case 15:
        q.radius = inf;
        break;
    case 16:
        q.filter.ignore = 41;
        break;
    case 17:
        q.filter.includeSensors = q.filter.includeSolids = false;
        break;
    case 18:
        q.origin.y = 1.5f;
        break;
    }
    return q;
}

void lengths(const Physics& p) {
    const auto s = pairScene(Dimension::Space);
    batch(p, s, {}, {});
    const Query defaults;
    check(defaults.origin == Vec3{} && defaults.direction == Vec3{} && defaults.maxDistance == 0 &&
              defaults.radius == 0 && defaults.filter.category == allCategories &&
              defaults.filter.mask == allCategories && defaults.filter.includeSolids &&
              defaults.filter.includeSensors && defaults.filter.ignore == 0,
          "default query");
    for (const U n : {0u,   1u,   2u,   3u,   4u,   5u,    7u,    8u,    9u,    15u,   16u,
                      17u,  31u,  32u,  33u,  63u,  64u,   65u,   127u,  128u,  129u,  255u,
                      256u, 257u, 511u, 512u, 513u, 1023u, 1024u, 1025u, 4097u, 65537u}) {
        std::vector<Query> all(n + 2);
        std::vector<Result> written(n + 4, poison);
        for (U i = 0; i < n; ++i)
            all[i + 1] = variant(i);
        if (n > 1)
            all[n] = Query{{-3, 7, 0}, right, 1.5f, .5f};
        const auto in = Inputs(all).subspan(1, n);
        const auto out = Outputs(written).subspan(3, n);
        batch(p, s, in, out);
        check(same(all.front(), defaults) && same(all.back(), defaults), "input guards changed");
        check(same(written[0], poison) && same(written[1], poison) && same(written[2], poison) &&
                  same(written.back(), poison),
              "output escaped its span");
        if (n > 1)
            known(out.back(), 7, 1.5f, {-1.5f, 7, 0}, {-1, 7, 0}, left, true);
    }
}

void mismatches(const Physics& p, const Scene& s) {
    std::array<Query, 65> input;
    input.fill(Query{{-5, 0, 0}, right, 10, .5f});
    const auto saved = input;
    std::array<Result, 67> output;
    output.fill(poison);
    for (std::size_t i = 2; i < output.size(); i += 3)
        output[i].reset();
    const auto original = output;
    for (const auto& [m, n] : {std::pair{0, 1}, std::pair{1, 0}, std::pair{64, 65}, std::pair{65, 64}}) {
        bool rejected = false;
        try {
            p.sphereCastBatch(s, Inputs(input).first(m), Outputs(output).subspan(1, n));
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        check(rejected, "different lengths must throw invalid_argument");
        for (std::size_t i = 0; i < input.size(); ++i)
            check(same(input[i], saved[i]), "mismatch changed input", i);
        for (std::size_t i = 0; i < output.size(); ++i)
            check(same(output[i], original[i]), "write before rejection", i);
    }
}

void liveEdits(const Physics& p) {
    auto s = pairScene(Dimension::Space);
    auto& box = s.entities[1];
    std::array<Query, 33> q;
    q.fill(Query{{-5, 0, 0}, right, 20, .5f});
    std::array<Result, 33> h;
    auto run = [&] { batch(p, s, q, h); };
    run();
    known(h[0], 41, 3.5f, {-1.5f, 0, 0}, {-1, 0, 0}, left);
    box.position.x = 3;
    box.size.x = 4;
    run();
    known(h[0], 41, 5.5f, {.5f, 0, 0}, {1, 0, 0}, left);
    box.rotateBody = true;
    box.rotation.z = 90;
    run();
    known(h[0], 41, 6.5f, {1.5f, 0, 0}, {2, 0, 0}, left);
    box.enabled = false;
    run();
    check(std::none_of(h.begin(), h.end(), [](const auto& r) { return bool(r); }),
          "stale hit after disabling");
    box.enabled = true;
    box.sensor = true;
    run();
    known(h[0], 41, 6.5f, {1.5f, 0, 0}, {2, 0, 0}, left, true);
    box.sensor = false;
    box.rotateBody = false;
    box.size.x = 2;
    s.entities[0].position = box.position;
    run();
    known(h[0], 7, 6.5f, {1.5f, 0, 0}, {2, 0, 0}, left, true);
    std::reverse(s.entities.begin(), s.entities.end());
    s.entities.reserve(129);
    run();
    known(h[0], 7, 6.5f, {1.5f, 0, 0}, {2, 0, 0}, left, true);
    for (auto& v : q)
        v.filter.ignore = 7;
    run();
    known(h[0], 41, 6.5f, {1.5f, 0, 0}, {2, 0, 0}, left);
    s.entities[0].mask = 0;
    run();
    check(!h[0], "mask edit clears hit");
    for (auto& v : q)
        v.filter.ignore = 0;
    run();
    s.entities.clear();
    run();
    check(std::none_of(h.begin(), h.end(), [](const auto& r) { return bool(r); }),
          "empty scene clears all slots");
}

void mixedScenes(const Physics& p) {
    // Change the occupied axes, entity count and input order while reusing
    // the same scene object and the same query and output storage.
    Scene s;
    std::array<Query, 65> q;
    std::array<Result, 65> h;
    for (auto dim : {Dimension::Space, Dimension::Flat, Dimension::Layered}) {
        s.dimension = dim;
        for (U n : {7u, 8u, 9u, 63u, 64u, 65u, 129u, 257u}) {
            s.entities.clear();
            for (U i = 0; i < n; ++i) {
                auto e = body(1000 + (89 * i) % 1021, {3.f * (i % 13), 2.f * (i / 13), float(i % 5)},
                              i % 3 == 2 ? Collider::Sphere : Collider::Box);
                e.body = i % 3 == 0 ? Body::Static : (i % 3 == 1 ? Body::Dynamic : Body::Kinematic);
                e.size = {1.5f, 2, .75f};
                e.rotateBody = i % 4 != 1;
                e.rotation = {float(i % 77), -float(i % 109), float((i * 59) % 360)};
                e.sensor = i % 5 == 3;
                e.category = 1u << (i % 4);
                e.mask = i % 5 == 2 ? 9u : allCategories;
                s.entities.push_back(e);
            }
            for (U i = 0; i < q.size(); ++i) {
                const auto& e = s.entities[(i * 37) % n];
                auto start = e.position;
                start.x -= 2.5f;
                start.y += .125f;
                if (dim != Dimension::Space)
                    start.z = -13;
                q[i] = Query{start, {3, 0, 0}, i % 5 == 4 ? 1.f : 8.f, i % 3 ? .25f : 0.f};
                q[i].filter.ignore = i % 7 == 5 ? e.id : 0;
                q[i].filter.category = i % 2 ? 1u : 2u;
                q[i].filter.mask = i % 4 ? allCategories : 8u;
                q[i].filter.includeSensors = i % 6 != 2;
                q[i].filter.includeSolids = i % 7 != 3;
            }
            // Disabled and visual geometry over the same positions must
            // not steal a tie even with a smaller entity ID.
            auto hidden = s.entities.front();
            hidden.id = 2;
            hidden.enabled = false;
            s.entities.push_back(hidden);
            hidden.id = 1;
            hidden.enabled = true;
            hidden.body = Body::None;
            s.entities.push_back(hidden);
            batch(p, s, q, h);
            const auto before = h;
            std::reverse(s.entities.begin(), s.entities.end());
            std::reverse(q.begin(), q.end());
            batch(p, s, q, h);
            for (std::size_t i = 0; i < h.size(); ++i)
                check(same(h[i], before[h.size() - 1 - i]), "lane or collider permutation changed result", i);
        }
    }
}

bool sameState(const Physics& p, const Physics& ref) {
    const auto& a = p.stats;
    const auto& b = ref.stats;
    if (p.time() != ref.time() || p.contacts.size() != ref.contacts.size() || a.substeps != b.substeps ||
        a.sweepEvents != b.sweepEvents || a.angularSweeps != b.angularSweeps ||
        a.substepLimit != b.substepLimit || a.sweepLimit != b.sweepLimit || a.spinLimit != b.spinLimit ||
        a.angularSweepLimit != b.angularSweepLimit || a.fields.bodies != b.fields.bodies ||
        a.fields.contributions != b.fields.contributions || a.fields.limited != b.fields.limited ||
        a.fields.aggregateLimits != b.fields.aggregateLimits)
        return false;
    return std::equal(
        p.contacts.begin(), p.contacts.end(), ref.contacts.begin(), [](const Contact& x, const Contact& y) {
            return x.a == y.a && x.b == y.b && x.sensor == y.sensor && x.pointCount == y.pointCount &&
                   same(x.depth, y.depth) && same(x.point, y.point) && same(x.normal, y.normal) &&
                   same(x.normalImpulse, y.normalImpulse);
        });
}
void continuity() {
    Scene s;
    s.physics.hz = 64;
    s.physics.gravity = {0, -8, 0};
    s.physics.damping = 0;
    s.sampleTime = 1.25;
    auto base = body(7, {0, -1, 0}), load = body(8, {0, 1, 0}), trigger = body(9, {0, 2, 0});
    load.body = Body::Dynamic;
    trigger.sensor = true;
    s.entities = {base, load, trigger};
    ForceField f;
    f.id = 1;
    f.kind = FieldKind::Directional;
    f.strength = 8;
    f.accelerationLimit = 2;
    s.fields.push_back(f);
    Physics p;
    check(p.advance(s, 1.5 / 64) == 1 && p.stats.fields.limited == 1 && p.contacts.size() == 2,
          "nonempty solver history");
    Physics control = p;
    Scene other = s;
    const auto saved = serializeScene(s);
    const std::array<Query, 4> q{{{},
                                  {{0, 5, 0}, {0, -1, 0}, 10, .5f},
                                  {{0, 5, 0}, {0, -1, 0}, 10, .5f, {allCategories, allCategories, false}},
                                  {{0, 5, 0}, {0, -1, 0}, 10, 0}}};
    std::array<Result, q.size()> h;
    h.fill(poison);
    batch(p, s, q, h);
    check(!h[0], "default zero-direction query");
    known(h[1], 9, 1.5f, {0, 3.5f, 0}, {0, 3, 0}, {0, 1, 0}, true);
    known(h[2], 8, 2.5f, {0, 2.5f, 0}, {0, 2, 0}, {0, 1, 0});
    known(h[3], 9, 2, {0, 3, 0}, {0, 3, 0}, {0, 1, 0}, true);
    check(sameState(p, control) && serializeScene(s) == saved && s.sampleTime == other.sampleTime,
          "valid batch changed scene or solver state");
    mismatches(p, s);
    check(sameState(p, control) && serializeScene(s) == saved && s.sampleTime == other.sampleTime,
          "rejected batch changed scene or solver state");
    check(p.advance(s, .5 / 64) == 1 && control.advance(other, .5 / 64) == 1 && sameState(p, control) &&
              serializeScene(s) == serializeScene(other),
          "pending fractional tick and next solver state");
}
} // namespace

int main() try {
    calibrate();
    const Physics p;
    for (auto dim : {Dimension::Space, Dimension::Flat, Dimension::Layered})
        geometry(p, dim);
    lengths(p);
    liveEdits(p);
    mixedScenes(p);
    continuity();
    std::cout << calls << " valid batches and " << lanes << " queries, " << total.calls
              << " C++ allocations requesting " << total.bytes << " bytes\n"
              << checks << " batch cast QA checks and " << failures << " failures\n";
    return failures != 0;
} catch (const std::exception& e) {
    std::cerr << "FAIL batch " << calls << " raised " << e.what() << '\n';
    return 1;
}
