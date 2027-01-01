// Allocation and geometry checks for the public sampler and renderer fast path.
// The optional benchmark times single CPU poses, excluding import and validation.
#include "rig-fixtures.hpp"
#include <algorithm>
#include <array>
#include <barrier>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <iomanip>
#include <limits>
#include <new>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <type_traits>
#include <vector>
#ifdef _WIN32
#include <malloc.h>
#endif

// Count ordinary and over-aligned C++ allocation calls in this executable,
// per thread. Snapshot the counters immediately around a sampling call.
namespace {
thread_local uint64_t allocations = 0, releases = 0;
}
void* operator new(std::size_t n) {
    ++allocations;
    if (void* p = std::malloc(n ? n : 1))
        return p;
    throw std::bad_alloc{};
}
void* operator new(std::size_t n, std::align_val_t alignment) {
    ++allocations;
#ifdef _WIN32
    if (void* p = _aligned_malloc(n ? n : 1, size_t(alignment)))
        return p;
#else
    void* p = nullptr;
    if (posix_memalign(&p, std::max(sizeof(void*), size_t(alignment)), n ? n : 1) == 0)
        return p;
#endif
    throw std::bad_alloc{};
}
void* operator new[](std::size_t n) {
    return ::operator new(n);
}
void* operator new[](std::size_t n, std::align_val_t a) {
    return ::operator new(n, a);
}
void operator delete(void* p) noexcept {
    releases += p != nullptr;
    std::free(p);
}
void operator delete(void* p, std::align_val_t) noexcept {
    releases += p != nullptr;
#ifdef _WIN32
    _aligned_free(p);
#else
    std::free(p);
#endif
}
void operator delete[](void* p) noexcept {
    ::operator delete(p);
}
void operator delete(void* p, std::size_t) noexcept {
    ::operator delete(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    ::operator delete(p);
}
void operator delete[](void* p, std::align_val_t a) noexcept {
    ::operator delete(p, a);
}
void operator delete(void* p, std::size_t, std::align_val_t a) noexcept {
    ::operator delete(p, a);
}
void operator delete[](void* p, std::size_t, std::align_val_t a) noexcept {
    ::operator delete(p, a);
}

namespace {
using namespace meridian;
using rigchecks::Builder;
using rigchecks::Floats;
using rigchecks::Json;
using rigchecks::Temp;
static_assert(std::is_nothrow_default_constructible_v<PoseWorkspace> &&
              std::is_nothrow_move_constructible_v<PoseWorkspace> &&
              std::is_nothrow_move_assignable_v<PoseWorkspace> &&
              !std::is_copy_constructible_v<PoseWorkspace> && !std::is_copy_assignable_v<PoseWorkspace>);

void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
template <class F> void reject(F f, const char* message) {
    try {
        f();
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error(message);
}
constexpr int bands = 80;
enum Clip { motion, tint, hidden, root, singular };
struct Layout {
    int vertices, joints, sign;
};
// Each independent triangle represents one cell of a regular XY chart.
// The mesh has a dense X morph, two nonzero normalized byte weights per
// vertex, sibling joints with different Y velocities, and a shared timeline.
Builder chart(Layout l) {
    check(l.vertices % (3 * bands) == 0 && l.joints >= 4 && bands % l.joints == 0, "Invalid test layout");
    Builder b(false);
    Floats position, normal, tangent, delta;
    std::vector<uint8_t> indices, weights;
    const int rows = l.vertices / (3 * bands);
    for (int i = 0; i < l.vertices; ++i) {
        const int row = i / (3 * bands), column = (i / 3) % bands;
        const float x = float(column + (i % 3 == 1)) / bands, y = float(row + (i % 3 == 2)) / rows;
        position.insert(position.end(), {x, y, 0});
        normal.insert(normal.end(), {0, 0, 1});
        tangent.insert(tangent.end(), {1, 0, 0, 1});
        delta.insert(delta.end(), {x * .25f, 0, 0});
        indices.insert(indices.end(), {uint8_t(column % l.joints), uint8_t((column + 1) % l.joints), 0, 0});
        weights.insert(weights.end(), {170, 85, 0, 0});
    }
    const auto positions = [&](const Floats& data, float xmax, float ymax) {
        const int id = b.floats(data, 3);
        b.doc["accessors"][id]["min"] = {0, 0, 0};
        b.doc["accessors"][id]["max"] = {xmax, ymax, 0};
        return id;
    };
    auto& attributes = b.prim()["attributes"];
    attributes["POSITION"] = positions(position, 1, 1);
    attributes["NORMAL"] = b.floats(normal, 3);
    attributes["TANGENT"] = b.floats(tangent, 4);
    attributes["JOINTS_0"] = b.bytes(indices);
    attributes["WEIGHTS_0"] = b.bytes(weights, true);
    b.prim()["targets"] = Json::array({{{"POSITION", positions(delta, .25f, 0)}}});
    b.doc["meshes"][0]["weights"] = {0};
    b.doc["nodes"][0]["skin"] = 0;
    b.doc["nodes"].push_back(Json::object());
    b.doc["scenes"][0]["nodes"] = {0, 1};
    b.track("Motion", 0, "weights", {0, 1}, {0, 1});
    const int timeline = b.doc["animations"][motion]["samplers"][0]["input"].get<int>();
    auto channel = [&](int index, const Json& target, int output) {
        auto& clip = b.doc["animations"][index];
        auto& samplers = clip["samplers"];
        clip["channels"].push_back({{"sampler", samplers.size()}, {"target", target}});
        samplers.push_back({{"input", timeline}, {"output", output}});
    };
    for (int j = 0; j < l.joints; ++j) {
        b.doc["nodes"].push_back(Json::object());
        b.doc["nodes"][1]["children"].push_back(j + 2);
        b.doc["skins"][0]["joints"].push_back(j + 2);
        const float speed = float(l.sign * j) / (l.joints - 1);
        channel(motion, {{"node", j + 2}, {"path", "translation"}}, b.floats({0, 0, 0, 0, speed, 0}, 3));
    }
    b.doc["extensionsUsed"] = {"KHR_animation_pointer"};
    b.doc["materials"] = Json::array({Json::object(), Json::object()});
    b.prim()["material"] = 0;
    const int colors = b.floats({0, 1, .25f, .5f, 1, 0, .25f, .75f}, 4);
    for (int c : {motion, tint, hidden}) {
        const auto path =
            "/materials/" + std::to_string(c == hidden ? 1 : 0) + "/pbrMetallicRoughness/baseColorFactor";
        Json target = {{"path", "pointer"}};
        target["extensions"]["KHR_animation_pointer"]["pointer"] = path;
        channel(c, target, colors);
    }
    b.track("Root", 1, "translation", {0, 1}, {0, 0, 0, l.sign * .125f, 0, 0});
    // A valid pair of opposite quaternions with zero cubic derivatives
    // interpolates to a zero quaternion exactly at the midpoint.
    b.track("Singular", 0, "weights", {0, 1}, {1, 0});
    b.track("", 1, "rotation", {0, 1},
            {0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0}, "CUBICSPLINE",
            singular);
    return b;
}

constexpr Animation play(int clip) {
    return {clip, 1, 0, false};
}

// All expected components lie within [-1.5,1.5]. Allow a few accumulated
// FP32 ulps from normalized weights, interpolation and matrix products.
bool nearValue(double actual, double expected) {
    return std::abs(actual - expected) <= 2e-6;
}
void verify(const Pose& p, Layout l, int clip, double u, bool render = false) {
    const bool bind = render && (clip == tint || clip == hidden);
    if (clip == root)
        check(p.baseColors.empty(), "Stale color after changing to root motion");
    else {
        check(p.baseColors.size() == 1, "Unexpected material count");
        const auto& c = p.baseColors.front();
        if (clip == hidden)
            check(c[3] < 0, "Hidden material tinted the active mesh");
        else
            check(nearValue(c[0], u) && nearValue(c[1], 1 - u) && nearValue(c[2], .25) &&
                      nearValue(c[3], .5 + .25 * u),
                  "Wrong animated material phase");
    }
    const double lift = clip == motion ? l.sign * u : 0, stretch = clip == motion ? .25 * u : 0;
    const double dx = clip == root ? l.sign * .125 * u : 0;
    const double low = lift / (3 * (l.joints - 1)), high = lift * (3 * l.joints - 5) / (3 * (l.joints - 1));
    check(nearValue(p.min.x, -.5 + dx) && nearValue(p.max.x, .5 + stretch + dx) &&
              nearValue(p.min.y, -.5 + std::min(low, high)) && nearValue(p.max.y, .5 + std::max(low, high)) &&
              nearValue(p.min.z, 0) && nearValue(p.max.z, 0),
          "Wrong pose bounds");
    if (bind) {
        check(p.vertices.empty(), "Renderer copied bind geometry");
        return;
    }
    check(p.vertices.size() == 1 && p.vertices.front().size() == size_t(l.vertices),
          "Changed chart topology");
    for (int i = 0; i < l.vertices; ++i) {
        const auto& v = p.vertices.front()[i];
        const int triangle = i / 3, col = triangle % bands, j = col % l.joints;
        const double x = double(col + (i % 3 == 1)) / bands;
        const double y = double(triangle / bands + (i % 3 == 2)) / (l.vertices / (3 * bands));
        // Independent barycentric blend, including the wrap to joint zero.
        const double velocity = double(2 * j + (j + 1) % l.joints) / (3 * (l.joints - 1));
        check(nearValue(v.position.x, x * (1 + stretch) - .5 + dx) &&
                  nearValue(v.position.y, y - .5 + velocity * lift) && nearValue(v.position.z, 0),
              "Stale transform, morph or joint palette");
        check(v.u == 0 && v.v == 0 && v.u1 == 0 && v.v1 == 0 && v.color == 0xffffffffu,
              "Chart retained another rig's attributes");
        check(nearValue(v.normal.z, -1) && nearValue(v.tangent.x, 1) && v.handedness == -1,
              "Changed chart tangent frame");
    }
}

void warm(const Model& m, Pose& out, PoseWorkspace& ws) {
    check(samplePose(m, play(motion), .375, out, ws) && ws.bytes() > 0, "Missing warmed state");
}
void steady(const Model& m, Layout l, Pose& out, PoseWorkspace& ws, Animation a, double seconds, double local,
            bool render) {
    const auto retained = ws.bytes(), before = allocations;
    const bool ok =
        render ? detail::sampleRenderPose(m, a, seconds, out, ws) : samplePose(m, a, seconds, out, ws);
    const auto used = allocations - before;
    check(ok, "Unexpected inactive clip");
    if (used)
        std::cerr << "Clip " << a.clip << " at " << seconds << " renderer " << render << " allocations "
                  << used << '\n';
    check(!used && ws.bytes() == retained, "Warmed pose allocated or changed workspace capacity");
    verify(out, l, a.clip, local, render);
}
constexpr Layout largeRig{1920, 80, 1}, smallRig{480, 4, -1};
void paths(const Model& a, const Model& b) {
    PoseWorkspace ws;
    Pose color, full;
    check(!ws.bytes(), "Default workspace retained storage");
    const auto before = allocations;
    check(!samplePose(a, {}, 0, full, ws) && !detail::sampleRenderPose(a, {}, 0, full, ws),
          "Rest pose reported motion");
    check(allocations == before && !ws.bytes(), "Rest path allocated");
    check(detail::sampleRenderPose(a, play(tint), 0, color, ws), "Missing renderer tint");
    for (int i = 0; i < 64; ++i) {
        const double u = (i * 37 % 64) / 64.;
        steady(a, largeRig, color, ws, play(i % 2 ? tint : hidden), u, u, true);
    }
    check(!ws.bytes(), "Color-only render created deformation storage");
    warm(a, full, ws);
    const auto bytes = ws.bytes();
    Pose other;
    warm(b, other, ws);
    check(ws.bytes() == bytes, "A smaller rig changed the high-water mark");
    // A real positive control for the allocation probe. Both overloads
    // receive the very same already populated Pose.
    const auto start = allocations;
    check(samplePose(a, play(motion), .125, full), "Missing fresh pose");
    const auto fresh = allocations - start;
    check(fresh > 0, "Allocation probe did not observe fresh temporary storage");
    for (int i = 0; i < 96; ++i) {
        const double u = (i * 73 % 128) / 128.;
        steady(a, largeRig, full, ws, play(motion), u, u, false);
        steady(b, smallRig, other, ws, {motion, -1, 1, false}, u, 1 - u, true);
        steady(a, largeRig, full, ws, play(root), 1 - u, 1 - u, true);
        steady(a, largeRig, color, ws, play(i % 2 ? hidden : tint), u, u, true);
        steady(a, largeRig, full, ws, play(i % 2 ? tint : hidden), u, u, false);
    }
    steady(a, largeRig, full, ws, {motion, -1, 0, true}, .125, .875, false);
    steady(a, largeRig, full, ws, {motion, 0, .375f, false}, 400, .375, true);
    steady(a, largeRig, full, ws, play(motion), 1, 1, true);
    steady(a, largeRig, full, ws, {motion, 1, 0, true}, 1, 0, true);
    steady(a, largeRig, full, ws, play(motion), -.25, 0, false);
    std::cout << "Retained " << bytes << " temporary bytes, fresh calls to new " << fresh
              << ", warmed changing phases 0\n";
}
void recovery(Temp& files, const Model& a) {
    PoseWorkspace ws;
    Pose p;
    warm(a, p, ws);
    const auto bytes = ws.bytes();
    const auto malformed = files.write(rigchecks::skin(false, true));
    reject([&] { (void)loadModel(malformed); }, "Invalid skin import succeeded");
    reject([&] { samplePose({}, play(motion), 0, p, ws); }, "Missing model rig accepted");
    reject([&] { detail::sampleRenderPose(a, play(999), 0, p, ws); }, "Missing clip accepted");
    reject([&] { samplePose(a, play(motion), std::numeric_limits<double>::infinity(), p, ws); },
           "Infinite time accepted");
    check(samplePose(a, play(singular), 0, p, ws), "Singular fixture must start valid");
    reject([&] { detail::sampleRenderPose(a, play(singular), .5, p, ws); },
           "Degenerate cubic rotation accepted");
    check(ws.bytes() >= bytes, "Failed sampling discarded warm storage");
    steady(a, largeRig, p, ws, play(root), .625, .625, true);
    steady(a, largeRig, p, ws, play(motion), .25, .25, false);
    std::cout
        << "Rejected malformed skin, missing rig, invalid clip, nonfinite time and singular interpolation\n";
}

void fallback(Temp& files, const Model& a) {
    Builder b(false);
    auto& attr = b.prim()["attributes"];
    attr["NORMAL"] = b.floats({0, 0, 1, 0, 0, 1, 0, 0, 1}, 3);
    attr["TANGENT"] = b.floats({1, 0, 0, -1, 1, 0, 0, -1, 1, 0, 0, -1}, 4);
    attr["TEXCOORD_0"] = b.floats({0, .5f, .25f, .5f, .5f, .5f}, 2);
    attr["TEXCOORD_1"] = b.floats({.75f, 1, .75f, .75f, .75f, .5f}, 2);
    attr["COLOR_0"] = b.bytes({17, 33, 49, 65, 18, 33, 49, 65, 19, 33, 49, 65}, true);
    b.prim()["targets"] = Json::array({{{"POSITION", b.sparse(1, {2, 0, 0})}}});
    b.doc["meshes"][0]["weights"] = {.75f};
    b.doc["nodes"][0]["weights"] = {.5f};
    b.track("Both", 0, "weights", {0, 1}, {0, 1});
    b.track("", 0, "translation", {0, 1}, {0, 0, 0, .75f, 0, 0}, "LINEAR", 0);
    b.track("", 0, "scale", {0, 1}, {1, 1, 1, 1, 1.5f, 1}, "LINEAR", 0);
    b.track("Default", 0, "translation", {0, 1}, {0, 0, 0, 0, .25f, 0});
    const auto sparse = files.load(std::move(b));
    check(sparse.size == Vec3{3, 2, .001f}, "Node default did not override mesh weight");
    PoseWorkspace ws;
    Pose out;
    warm(a, out, ws);
    for (double u : {1., 0., .75, .25, 0.}) {
        for (int clip : {0, 1}) {
            const auto before = allocations;
            check(samplePose(sparse, play(clip), u, out, ws), "Missing sparse pose");
            check(allocations == before, "Sparse track allocated below the high-water mark");
            check(out.vertices.size() == 1 && out.vertices[0].size() == 3 && out.baseColors.empty(),
                  "Sparse track retained an incompatible output");
            const double weight = clip ? .5 : u, dx = clip ? 0 : .25 * u, dy = clip ? .125 * u : 0;
            for (int i = 0; i < 3; ++i) {
                const auto& v = out.vertices[0][i];
                check(nearValue(v.position.x, (i == 1 ? (2 + 2 * weight) / 3 : 0) - .5 + dx) &&
                          nearValue(v.position.y, (i == 2 ? (clip ? 1 : 1 + .5 * u) : 0) - .5 + dy),
                      "Sparse default or same-node transform flag lost");
                check(v.u == .25f * i && v.v == .5f && v.u1 == .75f && v.v1 == 1 - .25f * i &&
                          v.color == 0x41312111u + uint32_t(i) && v.handedness == 1,
                      "Stale sparse vertex attributes");
            }
            check(nearValue(out.min.x, -.5 + dx) && nearValue(out.max.x, (2 + 2 * weight) / 3 - .5 + dx),
                  "Sparse bounds do not include the correct morph");
        }
        // Switch back through the zero-morph path using the same output.
        check(detail::sampleRenderPose(a, play(motion), 0, out, ws), "Missing bind chart");
        verify(out, largeRig, motion, 0, true);
    }
    std::cout << "Sparse node weight, explicit zero, authored defaults, UV sets and color reset passed\n";
}
void lifetime(Temp& files, const Model& a) {
    auto b = rigchecks::hierarchy();
    // Keep geometry tiny while pushing only hierarchy storage above 2 MiB.
    for (int i = 0; i < 32768; ++i)
        b.doc["nodes"].push_back(Json::object());
    Pose p;
    PoseWorkspace ws;
    {
        const auto heavy = files.load(std::move(b));
        check(samplePose(heavy, play(0), 1, p, ws), "Large node hierarchy failed");
        check(nearValue(p.vertices.at(0).at(0).position.x, 0.), "Large hierarchy translation");
    }
    const auto peak = ws.bytes();
    check(peak >= (2u << 20), "Large hierarchy did not exercise bulk temporary storage");
    PoseWorkspace moved(std::move(ws));
    check(!ws.bytes() && moved.bytes() == peak, "Move construction lost or shared storage");
    warm(a, p, ws);
    const auto before = releases;
    ws = std::move(moved);
    check(releases > before && !moved.bytes() && ws.bytes() == peak,
          "Move assignment failed to replace storage");
    // Swapping in a rig with more joints may grow the palette.
    warm(a, p, ws);
    check(ws.bytes() >= peak, "Smaller node set discarded large buffers");
    const auto retained = ws.bytes();
    const auto* saved = p.vertices[0].data();
    const auto previous = releases;
    ws.clear();
    check(!ws.bytes() && releases > previous && p.vertices[0].data() == saved,
          "Clear failed or destroyed output");
    verify(p, largeRig, motion, .375);
    ws.clear();
    warm(a, p, moved);
    warm(a, p, ws);
    check(ws.bytes() == moved.bytes() && ws.bytes() < peak,
          "Moved-from or cleared workspace did not restart");
    std::cout << "Retained after model release " << peak << ", before clear " << retained
              << ", after clear 0, after restart " << ws.bytes() << " bytes\n";
}

void concurrent(const Model& a) {
    std::array<PoseWorkspace, 2> work;
    std::array<Pose, 2> out;
    std::array<std::exception_ptr, 2> errors{};
    for (int i : {0, 1})
        warm(a, out[i], work[i]);
    std::barrier<> gate(2);
    auto lane = [&](int i) {
        gate.arrive_and_wait();
        try {
            for (int k = 0; k < 128; ++k) {
                const double u = ((k * 57 + i * 41) % 128) / 128.;
                const int clip = (k + i) % 3 ? motion : root;
                steady(a, largeRig, out[i], work[i], play(clip), u, u, i == 1);
            }
        } catch (...) {
            errors[i] = std::current_exception();
        }
    };
    std::thread worker(lane, 1);
    lane(0);
    worker.join();
    for (const auto& error : errors)
        if (error)
            std::rethrow_exception(error);
    std::cout << "Two independent callers sharing one immutable model, 256 warmed poses passed\n";
}

void benchmark(Temp& files, int vertices) {
    const Layout layout{vertices, 80, 1};
    const auto model = files.load(chart(layout));
    const auto a = play(motion);
    PoseWorkspace ws;
    std::array<Pose, 2> output;
    for (auto& p : output)
        warm(model, p, ws);
    const auto capacity = ws.bytes();
    // Each pair uses the identical phase. Balance both execution order and
    // output buffer affinity. Exclude eight warm-up pairs and all verification.
    using Clock = std::chrono::steady_clock;
    constexpr int runs = 120, skip = 8;
    std::array<std::array<double, runs>, 2> us{};
    std::array<uint64_t, 2> calls{};
    for (int k = 0; k < runs + skip; ++k) {
        const double t = (1 + (73 * k) % 256) / 256.;
        for (int order : {0, 1}) {
            const int reuse = (k + order) & 1;
            auto& p = output[reuse ^ ((k >> 1) & 1)];
            const auto before = allocations;
            const auto start = Clock::now();
            const bool ok = reuse ? samplePose(model, a, t, p, ws) : samplePose(model, a, t, p);
            const auto end = Clock::now();
            const auto allocationsUsed = allocations - before;
            check(ok, "Missing timed pose");
            if (k >= skip) {
                us[reuse][k - skip] = std::chrono::duration<double, std::micro>(end - start).count();
                calls[reuse] += allocationsUsed;
            }
        }
        for (auto& p : output)
            verify(p, layout, motion, t);
    }
    check(calls[0] > 0 && !calls[1] && ws.bytes() == capacity, "Benchmark allocation invariant failed");
    std::cout << std::fixed << std::setprecision(3) << "CPU pose benchmark, " << vertices
              << " vertices, 80 joints, 2 influences, dense morph and RGBA, " << runs
              << " paired single-pose observations, " << capacity << " retained temporary bytes\n";
    for (int mode : {0, 1}) {
        auto& series = us[mode];
        std::sort(series.begin(), series.end());
        const double median = .5 * (series[runs / 2 - 1] + series[runs / 2]);
        const double p95 = series[(95 * runs + 99) / 100 - 1]; // nearest rank
        std::cout << (mode ? "  workspace" : "  fresh") << " median " << median << " us, p95 " << p95
                  << " us, allocation calls per pose " << double(calls[mode]) / runs << '\n';
    }
}
} // namespace
int main(int argc, char** argv) {
    if (argc > 2 || (argc == 2 && std::string_view(argv[1]) != "--benchmark")) {
        std::cerr << "Usage: test-qa-pose-workspace [--benchmark]\n";
        return 2;
    }
    try {
        Temp files;
        const auto a = files.load(chart(largeRig)), b = files.load(chart(smallRig));
        paths(a, b);
        recovery(files, a);
        fallback(files, a);
        lifetime(files, a);
        concurrent(a);
        if (argc == 2)
            for (int n : {12000, 60000})
                benchmark(files, n);
        std::cout << "Independent pose workspace checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Pose workspace QA failed. " << e.what() << '\n';
        return 1;
    }
}
