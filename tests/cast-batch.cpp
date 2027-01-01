#include "engine/physics.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <new>
#include <random>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
// Ordinary replaceable C++ allocations on this thread only.
thread_local std::size_t requests = 0;
} // namespace
void* operator new(std::size_t bytes) {
    if (auto* memory = std::malloc(bytes ? bytes : 1)) {
        ++requests;
        return memory;
    }
    throw std::bad_alloc{};
}
void* operator new[](std::size_t bytes) {
    return ::operator new(bytes);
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

namespace {
using namespace meridian;
using Hit = std::optional<SphereCastHit>;
using Query = SphereCastQuery;
constexpr float inf = std::numeric_limits<float>::infinity();
constexpr float nanValue = std::numeric_limits<float>::quiet_NaN();
constexpr Vec3 right{1, 0, 0};
constexpr Hit sentinel = SphereCastHit{999999, {1, 2, 3}, {4, 5, 6}, {0, 1, 0}, 19, true, false};
std::size_t checks = 0;

void require(bool pass, const char* message) {
    ++checks;
    if (!pass)
        throw std::runtime_error(message);
}
bool identical(float a, float b) {
    return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b);
}
bool identical(Vec3 a, Vec3 b) {
    return identical(a.x, b.x) && identical(a.y, b.y) && identical(a.z, b.z);
}
bool identical(const Hit& a, const Hit& b) {
    if (!a || !b)
        return !a && !b;
    return a->id == b->id && identical(a->point, b->point) && identical(a->center, b->center) &&
           identical(a->normal, b->normal) && identical(a->distance, b->distance) && a->sensor == b->sensor &&
           a->initialOverlap == b->initialOverlap;
}

Hit single(const Physics& p, const Scene& s, const Query& q) {
    return p.sphereCast(s, q.origin, q.direction, q.maxDistance, q.radius, q.filter);
}
void compare(const Physics& p, const Scene& s, std::span<const Query> queries) {
    std::vector<Hit> output(queries.size() + 2, sentinel);
    auto hits = std::span(output).subspan(1, queries.size());
    const auto before = requests;
    p.sphereCastBatch(s, queries, hits);
    require(requests == before, "matching spans must not allocate");
    require(identical(output.front(), sentinel) && identical(output.back(), sentinel), "output sentinels");
    for (std::size_t i = 0; i < queries.size(); ++i)
        require(identical(hits[i], single(p, s, queries[i])), "result differs from scalar call");
}

void contract() {
    Scene s;
    Physics p;
    s.entities.resize(3);
    for (auto& e : s.entities) {
        e.body = Body::Static;
        e.position = {5, 0, 0};
        e.size = {2, 2, 2};
        e.rotateBody = true;
        e.rotation.z = 180;
    }
    s.entities[0].id = 7;
    s.entities[1].id = 2;
    s.entities[1].body = Body::Kinematic;
    s.entities[1].sensor = true;
    s.entities[2].id = 9;
    s.entities[2].position.x = 11;
    s.entities[2].collider = Collider::Sphere;
    p.step(s);
    const double time = p.time();
    const auto count = p.contacts.size();
    require(count == 1 && p.contacts.front().sensor, "sensor setup");
    const Query ray{{}, right, 4, 0};
    Query sphere{{}, right, 3.5f, .5f};
    Query solids = sphere, ignored = ray;
    solids.filter.includeSensors = false;
    ignored.filter.ignore = 2;
    const std::array<Query, 9> inputs{ray,
                                      {},
                                      sphere,
                                      solids,
                                      ignored,
                                      {{5, 0, 0}, right, 0, .25f},
                                      {{}, right, std::nextafter(3.5f, 0.f), .5f},
                                      {{}, right, inf, nanValue},
                                      {{}, right, 4, -0.f}};
    std::array<Hit, inputs.size()> hits;
    hits.fill(sentinel);
    const auto before = requests;
    p.sphereCastBatch(s, inputs, hits);
    require(requests == before, "first call allocations");
    require(hits[0] && hits[0]->id == 2 && hits[0]->distance == 4 && hits[0]->sensor, "lower ID ray tie");
    require(!hits[1] && !hits[6] && !hits[7], "invalid queries and misses clear old values");
    require(hits[2] && hits[2]->id == 2 && hits[2]->center == Vec3{3.5f, 0, 0} &&
                hits[2]->point == Vec3{4, 0, 0} && hits[2]->normal == Vec3{-1, 0, 0},
            "surface and center");
    require(hits[3] && hits[4] && hits[3]->id == 7 && hits[4]->id == 7, "independent query filters");
    require(hits[5] && hits[5]->initialOverlap && hits[5]->distance == 0, "initial overlap at zero range");
    require(identical(hits[8], hits[0]), "negative zero ray parity");
    compare(p, s, inputs);
    std::reverse(s.entities.begin(), s.entities.end());
    compare(p, s, inputs);
    // A transform change is visible immediately even without another step.
    s.entities[1].position.x = 5.5f;
    p.sphereCastBatch(s, inputs, hits);
    require(hits[2] && hits[2]->id == 7, "live scene transform");
    require(p.time() == time && p.contacts.size() == count && p.contacts.front().sensor &&
                p.stats.substeps == 1,
            "queries must preserve solver state");
    s.entities.clear();
    p.sphereCastBatch(s, inputs, hits);
    require(std::none_of(hits.begin(), hits.end(), [](const Hit& h) { return bool(h); }),
            "empty scene clears outputs");
    p.sphereCastBatch(s, {}, {});
    const auto bad = [&](std::size_t in, std::size_t out) {
        hits.fill(sentinel);
        bool rejected = false;
        try {
            p.sphereCastBatch(s, std::span(inputs).first(in), std::span(hits).first(out));
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        require(rejected, "mismatched lengths");
        for (const auto& h : hits)
            require(identical(h, sentinel), "mismatch changed caller output");
    };
    bad(0, 1);
    bad(1, 0);
    bad(8, 9);
    bad(9, 8);
}

void boundaries(Dimension dim) {
    Physics p;
    Scene s;
    s.dimension = dim;
    auto& e = s.entities.emplace_back();
    e.id = 8;
    e.body = Body::Static;
    e.collider = Collider::Sphere;
    e.size = {2, 2, 2};
    const float z = dim == Dimension::Space ? 0.f : 42.f;
    std::array<Query, 10> pattern{
        Query{{-39.81640625f, 36.72265625f, z}, {9797, 396, 0}, 38.30078125f, 37.30078125f},
        Query{{-1.9375f, -1.375f, z}, {2977464, 5582745, 0}, 2.125f, .0625f},
        Query{{-4.9375f, -.328125f, z}, {220, 21, 0}, 3.453125f, .5f},
        Query{{-3, 0, z}, {0x1p-149f, 0, 0}, inf, .125f},
        Query{{-3, 0, z}, {1, 0, nanValue}, inf, 0},
        Query{{-3, 0, z}, right, 2, 0},
        Query{{}, right, -1, .25f},
        Query{{}, right, 1, -.25f},
        Query{{}, right, inf, inf},
        Query{{nanValue, 0, 0}, right, 1, 0}};
    std::vector<Query> q(4099);
    for (std::size_t i = 0; i < q.size(); ++i)
        q[i] = pattern[i % pattern.size()];
    for (auto n : {0, 1, 2, 15, 31, 32, 33, 63, 64, 65, 95, 96, 97, 257, 4097})
        compare(p, s, std::span(q).subspan(1, n));
    for (auto sample : {pattern[0], pattern[5], Query{}}) {
        std::fill(q.begin(), q.end(), sample);
        compare(p, s, std::span(q).first(99));
    }
    q[31] = pattern[5];
    q[64] = pattern[0];
    compare(p, s, std::span(q).first(97));
}

void varied(Dimension dim) {
    std::mt19937 random(13817);
    const auto value = [&]() { return float(int(random() % 1024) - 512) / 16; };
    Scene s;
    s.dimension = dim;
    for (uint32_t i = 0; i < 93; ++i) {
        auto& e = s.entities.emplace_back();
        e.id = i + 1;
        e.position = {value(), value(), value()};
        e.size = {1 + std::abs(value()) / 4, 1 + std::abs(value()) / 4, 1 + std::abs(value()) / 4};
        e.rotation = {value(), value(), value()};
        e.body = i % 11 ? Body::Dynamic : Body::None;
        e.enabled = i % 13 != 0;
        e.rotateBody = i % 3 != 0;
        e.sensor = i % 5 == 0;
        e.collider = i % 4 == 0 ? Collider::Sphere : Collider::Box;
        e.category = 1u << (i % 31);
        e.mask = i % 7 ? allCategories : 2;
    }
    Physics p;
    std::vector<Query> probes(513);
    for (std::size_t i = 0; i < probes.size(); ++i) {
        auto& q = probes[i];
        q.direction = {value(), value(), value()};
        const auto& t = s.entities[i % s.entities.size()].position;
        q.origin = {t.x - q.direction.x, t.y - q.direction.y, t.z - q.direction.z};
        q.maxDistance = i % 7 ? inf : 1;
        q.radius = i % 3 ? std::abs(value()) / 8 : 0;
        q.filter.includeSensors = i % 5 != 0;
        q.filter.includeSolids = i % 13 != 0;
        q.filter.category = i % 2 ? 2 : 4;
        q.filter.mask = i % 3 ? allCategories : 0x55555555u;
        q.filter.ignore = i % 17 == 0 ? uint32_t(i % s.entities.size() + 1) : 0;
    }
    compare(p, s, probes);
    std::reverse(probes.begin(), probes.end());
    compare(p, s, probes);
}

// Same scene, build and probes for both paths. Alternate which path goes
// first. Only query execution and the writes to caller storage are timed.
void benchmark(std::string_view name, std::size_t entities, std::size_t stride, bool rotated) {
    constexpr std::size_t count = 32, warmups = 12, pairs = 96;
    Scene s;
    s.dimension = Dimension::Space;
    s.entities.resize(entities);
    for (std::size_t i = 0; i < entities; ++i) {
        auto& e = s.entities[i];
        e.id = uint32_t(i + 1);
        if (i % stride)
            continue;
        const auto slot = i / stride;
        e.body = Body::Static;
        e.position = {3.f * float(slot % 64), 0, 3.f * float(slot / 64)};
        e.sensor = slot % 7 == 0;
        e.collider = slot % 4 == 0 ? Collider::Sphere : Collider::Box;
        e.rotateBody = rotated;
        e.rotation = {13, float(slot % 90), -19};
    }
    const auto bodies = entities / stride;
    std::array<Query, count> queries{};
    for (std::size_t i = 0; i < count; ++i) {
        auto& q = queries[i];
        q.origin = s.entities[((i * 137) % bodies) * stride].position;
        q.origin.y = 5;
        if (i % 8 == 3 || i % 8 == 6)
            q.origin.x += 1.5f; // Pass between bodies.
        q.direction = {0, -3, 0};
        q.maxDistance = 8;
        q.radius = i % 2 ? .375f : 0;
        q.filter.includeSensors = i % 5 != 0;
    }
    Physics p;
    std::array<Hit, count> scalarHits{}, batchHits{};
    std::array<double, pairs> scalar{}, batch{}, ratio{};
    const auto run = [&](bool grouped) {
        using Clock = std::chrono::steady_clock;
        const auto start = Clock::now();
        if (grouped)
            p.sphereCastBatch(s, queries, batchHits);
        else
            for (std::size_t i = 0; i < count; ++i)
                scalarHits[i] = single(p, s, queries[i]);
        return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
    };

    std::size_t faster = 0, matched = 0, hitCount = 0;
    const auto before = requests;
    for (std::size_t i = 0; i < warmups + pairs; ++i) {
        const bool batchFirst = i % 2 != 0;
        const double first = run(batchFirst), second = run(!batchFirst);
        const double a = batchFirst ? second : first, b = batchFirst ? first : second;
        for (std::size_t j = 0; j < count; ++j) {
            require(identical(scalarHits[j], batchHits[j]), "benchmark output changed");
            if (i >= warmups) {
                ++matched;
                hitCount += batchHits[j].has_value();
            }
        }
        if (i < warmups)
            continue;
        require(a > 0 && b > 0, "timer did not resolve a query group");
        scalar[i - warmups] = a;
        batch[i - warmups] = b;
        ratio[i - warmups] = b / a;
        faster += b < a;
    }
    const auto allocations = requests - before;
    require(!allocations, "benchmark calls allocated");
    require(hitCount > 0 && hitCount < matched, "benchmark must include hits and misses");
    const auto summary = [](auto& times) {
        std::sort(times.begin(), times.end());
        const auto n = times.size();
        return std::array{(times[n / 2 - 1] + times[n / 2]) * .5, times[(95 * n + 99) / 100 - 1]};
    };
    const auto a = summary(scalar), b = summary(batch), r = summary(ratio);
    std::cout << name << ',' << entities << ',' << bodies << ',' << count << ',' << warmups << ',' << pairs
              << ',' << a[0] << ',' << a[1] << ',' << b[0] << ',' << b[1] << ',' << r[0] << ',' << r[1] << ','
              << faster << ',' << hitCount << ',' << matched << ',' << allocations << '\n';
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc > 2 || (argc == 2 && std::string_view(argv[1]) != "--bench"))
            throw std::invalid_argument("Expected no arguments or --bench");
        contract();
        for (auto dim : {Dimension::Flat, Dimension::Layered, Dimension::Space}) {
            boundaries(dim);
            varied(dim);
        }
        if (argc == 1) {
            std::cout << checks << " batch cast checks passed\n";
            return 0;
        }
        std::cout
            << std::fixed << std::setprecision(5)
            << "workload,entities,bodies,queries,warmup_pairs,pairs,scalar_median_us,scalar_p95_us,"
               "batch_median_us,batch_p95_us,paired_batch_over_scalar_median,paired_batch_over_scalar_p95,"
               "batch_faster_pairs,hits,identical_results,ordinary_new_calls\n";
        benchmark("sparse_mixed", 32768, 4096, false);
        benchmark("dense_mixed", 4096, 1, false);
        benchmark("dense_rotated_mixed", 4096, 1, true);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Batch cast failure after " << checks << " checks: " << e.what() << '\n';
        return 1;
    }
}
