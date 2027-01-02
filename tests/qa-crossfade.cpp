// CPU crossfade references in scene seconds and authored GLB space.
#include "crossfade-fixtures.hpp"
#include <cstdlib>
#include <cstring>
#include <new>
#include <numbers>
#ifdef _WIN32
#include <malloc.h>
#endif

// Count ordinary and over-aligned C++ allocations only inside individual
// calls. No dependency on a particular temporary buffer representation.
namespace {
thread_local uint64_t allocations = 0;
}
void* operator new(size_t n) {
    ++allocations;
    if (auto p = std::malloc(n ? n : 1))
        return p;
    throw std::bad_alloc{};
}
void* operator new(size_t n, std::align_val_t a) {
    ++allocations;
#ifdef _WIN32
    if (auto p = _aligned_malloc(n ? n : 1, size_t(a)))
#else
    void* p = nullptr;
    if (posix_memalign(&p, std::max(sizeof(void*), size_t(a)), n ? n : 1) == 0)
#endif
        return p;
    throw std::bad_alloc{};
}
void* operator new[](size_t n) {
    return ::operator new(n);
}
void* operator new[](size_t n, std::align_val_t a) {
    return ::operator new(n, a);
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::align_val_t) noexcept {
#ifdef _WIN32
    _aligned_free(p);
#else
    std::free(p);
#endif
}
void operator delete(void* p, size_t) noexcept {
    ::operator delete(p);
}
void operator delete[](void* p) noexcept {
    ::operator delete(p);
}
void operator delete[](void* p, size_t) noexcept {
    ::operator delete(p);
}
void operator delete(void* p, size_t, std::align_val_t a) noexcept {
    ::operator delete(p, a);
}
void operator delete[](void* p, std::align_val_t a) noexcept {
    ::operator delete(p, a);
}
void operator delete[](void* p, size_t, std::align_val_t a) noexcept {
    ::operator delete(p, a);
}

namespace {
using namespace meridian;
using rigchecks::Builder;
using rigchecks::expect;
using rigchecks::Json;
using rigchecks::Temp;
using Color = std::array<double, 4>;
int endpoints = 0, warmed = 0;
double maximumError = 0, timeUnderTest = 0;

double ease(double t) {
    return t * t * (3 - 2 * t);
}
double mix(double a, double b, double w) {
    return a * (1 - w) + b * w;
}
void compare(double actual, double reference, const char* label, double tolerance = 7e-7) {
    maximumError = std::max(maximumError, std::abs(actual - reference));
    rigchecks::close(actual, reference, label, tolerance);
}
void color(const Pose& out, int part, Color a, Color b, double w) {
    for (int i = 0; i < 4; ++i)
        compare(out.baseColors.at(part)[i], mix(a[i], b[i], w), "Linear RGBA");
}
void identical(const Pose& a, const Pose& b) {
    // The public vertex contains 14 floats and one packed color without padding.
    static_assert(sizeof(Vertex) == 60 && sizeof(Vec3) == 12);
    expect(!std::memcmp(&a.min, &b.min, sizeof(Vec3)) && !std::memcmp(&a.max, &b.max, sizeof(Vec3)) &&
               a.vertices.size() == b.vertices.size() && a.baseColors.size() == b.baseColors.size(),
           "Endpoint topology or bounds changed");
    for (size_t i = 0; i < a.vertices.size(); ++i) {
        const auto& x = a.vertices[i];
        const auto& y = b.vertices[i];
        expect(!x.empty() && x.size() == y.size() &&
                   !std::memcmp(x.data(), y.data(), x.size() * sizeof(Vertex)),
               "Endpoint vertex bits changed");
    }
    for (size_t i = 0; i < a.baseColors.size(); ++i)
        expect(!std::memcmp(a.baseColors[i].data(), b.baseColors[i].data(), 4 * sizeof(float)),
               "Endpoint factor bits changed");
    ++endpoints;
}
void endpoint(const Model& m, Animation a, double t, const Pose& out) {
    const double elapsed = t - a.transitionStart;
    if (elapsed > 0 && elapsed < a.transitionDuration)
        return;
    const bool second = elapsed >= a.transitionDuration;
    const Animation single{second ? a.nextClip : a.clip, a.speed, second ? a.nextOffset : a.offset, a.loop};
    Pose direct;
    expect(samplePose(m, single, second ? elapsed : t, direct), "Standalone clip missing");
    identical(out, direct);
}

// Use Euclidean division for this dyadic clock corpus. The excluded loop
// endpoint may be approached closely enough to round to it on a float clock.
double clockAt(double t, int clip, bool loop) {
    const double duration = clip ? 1 : 2;
    if (!loop)
        return float(std::clamp(t, 0., duration));
    const float u = float(t - std::floor(t / duration) * duration);
    return u == duration ? 0 : u;
}
void clocks(const Model& m) {
    const auto clips = animationClips(m);
    expect(clips.size() == 2 && clips[0].name == "West" && clips[1].name == "East" &&
               clips[0].duration == 2 && clips[1].duration == 1 && m.size == Vec3{2, 2, .001f},
           "Shared GLB layout");
    Pose p;
    PoseWorkspace scratch;
    const Animation cases[] = {
        {0, 1, .125f, false, 1, .5f, 1, .25f},  {1, -2, .75f, true, 0, .5f, 1, -.125f},
        {0, 0, 1.75f, true, 1, .5f, 1, -.5f},   {0, 1.5f, -1.25f, false, 1, .5f, 1, -.25f},
        {0, 1, 0, true, 0, .5f, 1, -.5f},       {1, 1, 0, true, 1, .5f, 1, .5f},
        {0, -1, 1.5f, false, 1, .5f, 0, .875f}, {1, 1, 0, true, 0, 65536, .00390625f, .125f}};
    for (const auto& a : cases) {
        const double s = a.transitionStart, d = a.transitionDuration;
        for (double t : {s + d * .75, s - 1., s + d, s, std::nextafter(s, 0.), s + d * .25, 2., -1.,
                         s + d * .5, std::nextafter(1., 0.), s + d * .125, 1099511627776.25, s + d * .75}) {
            timeUnderTest = t;
            expect(samplePose(m, a, t, p, scratch), "Transition missing");
            const double w = d ? ease(std::clamp((t - s) / d, 0., 1.)) : double(t >= s);
            const double u = clockAt(t * a.speed + a.offset, a.clip, a.loop);
            const double v = clockAt((t - s) * a.speed + a.nextOffset, a.nextClip, a.loop);
            const auto x = [](int id, double q) { return id ? .5 - .25 * q : -.5 + .25 * q; };
            const auto rgba = [](int id, double q) {
                return id ? Color{0, .375 + .5 * q, 1, 1} : Color{1, .125 + .125 * q, 0, 1};
            };
            const double dx = mix(x(a.clip, u), x(a.nextClip, v), w);
            compare(p.min.x, dx - .5, "Clock lower bound");
            compare(p.max.x, dx + .5, "Clock upper bound");
            compare(p.vertices.at(0).at(1).position.x, dx + .5, "Clock vertex");
            color(p, 0, rgba(a.clip, u), rgba(a.nextClip, v), w);
            endpoint(m, a, t, p);
        }
    }
}

Builder articulated() {
    auto b = rigchecks::skin();
    b.doc.erase("animations");
    auto& attrs = b.prim()["attributes"];
    attrs["NORMAL"] = b.floats({0, 0, 1, 0, 0, 1, 0, 0, 1}, 3);
    attrs["TANGENT"] = b.floats({1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1}, 4);
    const int x = b.sparse(1, {.5f, 0, 0}), y = b.sparse(2, {0, 1, 0});
    b.prim()["targets"] = Json::array({{{"POSITION", x}}, {{"POSITION", y}}});
    b.doc["nodes"][0]["weights"] = {.5, .25};
    b.doc["meshes"][0]["weights"] = {.125, .875}; // Node defaults take precedence.
    constexpr float q = .8660254038f;
    b.track("From", 2, "rotation", {0, 1}, {0, 0, q, .5f, 0, 0, q, .5f});
    b.track("", 0, "weights", {0, 1}, {0, 1, 1, 0}, "LINEAR", 0);
    b.track("", 1, "translation", {0, .5f, 1}, {1, 0, 0, 1.5f, .75f, 0, 2, 1, 0}, "STEP", 0);
    b.track("To", 2, "rotation", {0, 1}, {0, 0, -q, .5f, 0, 0, -q, .5f});
    b.track("", 2, "translation", {0, 1}, {3, 0, 0, 5, -.25f, .0005f}, "LINEAR", 1);
    b.track("", 1, "scale", {0, 1}, {0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0, 2, .5f, 1, 0, 0, 0}, "CUBICSPLINE",
            1);
    // Valid antipodal cubic keys with zero slopes have a singular midpoint.
    b.track("Singular", 2, "rotation", {0, 1},
            {0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0}, "CUBICSPLINE");
    return b;
}

// The shortest path between +120 and -120 degrees passes through 180.
// Solve the two rotated joint arms in the plane. Their inverse bind origins
// are x=3 and x=4. Node-default morph weights produce a 2.25 m rest span.
void geometry(const Pose& p, double u, double v, double w, bool same = false) {
    constexpr double tolerance = 8e-6; // Cascaded FP32 quaternion, palette, and normalized skin arithmetic.
    const double h = same ? 0 : w;
    const double angle = (1 + h) * 2 * std::numbers::pi / 3, c = std::cos(angle), s = std::sin(angle);
    const auto step = [](double t, double mid) { return t < .5 ? 0. : t < 1 ? mid : 1.; };
    const double dx = mix(step(u, .5), same ? step(v, .5) : 0., w);
    const double dy = mix(step(u, .75), same ? step(v, .75) : 0., w);
    const double stretch = h * ease(v);
    const double px = 2 + .5 * mix(u, same ? v : .5, w), py = 2 + mix(1 - u, same ? 1 - v : .25, w);
    double minX = 100, minY = 100, maxX = -100, maxY = -100;
    expect(p.baseColors.empty() && p.vertices.size() == 1 && p.vertices.front().size() == 3,
           "Skinned topology");
    for (int i = 0; i < 3; ++i) {
        const double x = i == 1 ? px : 0, y = i == 2 ? py : 0, child = i == 0 ? 0 : i == 1 ? 1 : 191. / 255;
        // Relative to the parent pivot. Blend motion first, then skin at
        // the morphed point. The product of scale and weight is observable.
        const double rx = x - 3 + child * (dx + stretch * (x - 4));
        const double ry = y + child * (dy - .5 * stretch * y);
        const double nx = (3 + 2 * v * h + c * rx - s * ry) / 2.25 - .5;
        const double ny = (-.25 * v * h + s * rx + c * ry) / 2.25 - .5;
        minX = std::min(minX, nx);
        maxX = std::max(maxX, nx);
        minY = std::min(minY, ny);
        maxY = std::max(maxY, ny);
        const auto& vertex = p.vertices[0][i];
        compare(vertex.position.x, nx, "Skin x", tolerance);
        compare(vertex.position.y, ny, "Skin y", tolerance);
        compare(vertex.position.z, -.5 * v * h, "Reflected z", tolerance);
        compare(vertex.tangent.x, c, "Arc tangent x", tolerance);
        compare(vertex.tangent.y, s, "Arc tangent y", tolerance);
        compare(vertex.normal.z, -1, "Reflected normal", tolerance);
        expect(vertex.handedness == -1, "Handedness");
    }
    compare(p.min.x, minX, "Skin minimum x", tolerance);
    compare(p.max.x, maxX, "Skin maximum x", tolerance);
    compare(p.min.y, minY, "Skin minimum y", tolerance);
    compare(p.max.y, maxY, "Skin maximum y", tolerance);
}

// Disjoint materials. Parts 0 and 2 share index 1, part 1 uses index 0,
// and part 3 must stay at the unanimated sentinel regardless of pose reuse.
Builder palette() {
    auto b = crossfade::triangle();
    const auto source = b.prim();
    auto& parts = b.doc["meshes"][0]["primitives"];
    parts = Json::array();
    for (int id : {1, 0, 1, 2}) {
        parts.push_back(source);
        parts.back()["material"] = id;
    }
    auto& materials = b.doc["materials"];
    materials[0]["alphaMode"] = "BLEND";
    materials[0]["pbrMetallicRoughness"]["baseColorFactor"] = {.125, .25, .375, .5};
    materials[1]["alphaMode"] = "BLEND";
    materials[1]["pbrMetallicRoughness"]["baseColorFactor"] = {.875, .625, .5, .25};
    materials[2] = Json::object();
    const int input = b.doc["animations"][1]["samplers"][0]["input"].get<int>();
    b.doc["animations"].push_back({{"name", "Primary"}});
    b.doc["animations"].push_back({{"name", "Secondary"}});
    crossfade::tint(b, 2, 0, input, {1, 0, .25f, 0, 0, .5f, .25f, 1});
    crossfade::tint(b, 3, 1, input, {0, .875f, 1, .25f, .5f, .875f, 0, .75f});
    b.track("Unpainted", 0, "translation", {0, 1}, {1, 0, 0, 1, 0, 0});
    return b;
}

void factors(const Pose& p, double t, bool moving, bool render) {
    const double w = ease(t), x = moving ? (-.5 + .25 * t) * (1 - w) : 0;
    const Color primary = moving ? Color{1, .125 + .125 * t, 0, 1} : Color{1 - t, .5 * t, .25, t};
    expect(p.baseColors.size() == 4 && p.baseColors.at(3)[3] < 0, "Unaffected material changed");
    color(p, 1, primary, {.125, .25, .375, .5}, w);
    for (int part : {0, 2})
        color(p, part, {.875, .625, .5, .25}, {.5 * t, .875, 1 - t, .25 + .5 * t}, w);
    compare(p.min.x, x - .5, "Palette minimum");
    compare(p.max.x, x + .5, "Palette maximum");
    if (render && !moving)
        expect(p.vertices.empty(), "Pure color generated vertices");
    else {
        expect(p.vertices.size() == 4, "Missing moving or full-pose parts");
        for (const auto& part : p.vertices)
            compare(part.at(2).position.x, x - .5, "Palette geometry");
    }
}
void steady(const Model& m, const Animation& a, double t, Pose& p, PoseWorkspace& scratch, bool render) {
    const auto retained = scratch.bytes(), before = allocations;
    const bool ok = render ? detail::sampleRenderPose(m, a, t, p, scratch) : samplePose(m, a, t, p, scratch);
    const auto used = allocations - before;
    expect(ok && used == 0 && scratch.bytes() == retained, "Warmed sample allocated or lost workspace");
    ++warmed;
}
void skins(const Model& m) {
    const Animation forward{0, 1, 0, false, 1, 0, 1, 0}, reverse{1, 1, 0, false, 0, 0, 1, 0},
        overlap{0, 1, 0, true, 0, 0, 1, .5f};
    Pose p;
    PoseWorkspace scratch;
    expect(m.size == Vec3{2.25f, 2.25f, .001f}, "Unexpected skinned rest bounds");
    const auto before = allocations;
    expect(samplePose(m, overlap, .25, p, scratch) && scratch.bytes() > 0 && allocations > before,
           "Cold deformation failed to exercise allocation probe");
    // Validate the selected clips even outside the fade. A valid track
    // whose evaluation would fail must still be skipped at zero weight.
    for (const auto& a :
         {Animation{0, 0, .25f, false, 2, 1, 1, .5f}, Animation{2, 0, .5f, false, 0, 1, 1, .25f}}) {
        timeUnderTest = 1.5;
        rigchecks::reject([&] { samplePose(m, a, 1.5, p, scratch); }, "Active singular quaternion accepted");
        timeUnderTest = a.clip == 2 ? 2 : 1;
        steady(m, a, timeUnderTest, p, scratch, false);
        endpoint(m, a, timeUnderTest, p);
    }
    auto probe = [&](double t) {
        timeUnderTest = t;
        const double w = ease(t);
        steady(m, forward, t, p, scratch, false);
        geometry(p, t, t, w);
        endpoint(m, forward, t, p);
        steady(m, reverse, t, p, scratch, true);
        geometry(p, t, t, 1 - w);
        endpoint(m, reverse, t, p);
        steady(m, overlap, t, p, scratch, false);
        geometry(p, clockAt(t, 1, true), clockAt(t + .5, 1, true), w, true);
        endpoint(m, overlap, t, p);
    };
    for (double t :
         {1., 0., .5, double(std::nextafter(.5f, 0.f)), double(std::nextafter(.5f, 1.f)), .25, .75})
        probe(t);
    for (int k = 0; k < 128; ++k)
        probe(((k * 71) % 128 + .5) / 128.);
}
void colors(const Model& m) {
    const Animation dye{2, 1, 0, false, 3, 0, 1, 0}, travel{0, 1, 0, false, 3, 0, 1, 0};
    Model shell;
    shell.rig = m.rig; // Renderer may already have discarded the GLB meshes.
    PoseWorkspace colorScratch, scratch;
    Pose pure, out;
    expect(detail::sampleRenderPose(shell, dye, .5, pure, colorScratch) && !colorScratch.bytes(),
           "Pure color required deformation scratch");
    expect(samplePose(m, travel, .25, out, scratch), "Missing mixed pose");
    for (const auto& a :
         {Animation{4, 0, 0, false, 3, 0, 1, .75f}, Animation{3, 0, .75f, false, 4, 0, 1, 0}}) {
        timeUnderTest = .25;
        const double tint = a.clip == 4 ? .15625 : .84375;
        steady(shell, a, .25, out, scratch, true);
        compare(out.min.x, -.5 * tint, "One-sided color with motion");
        color(out, 0, {.875, .625, .5, .25}, {.375, .875, .25, .625}, tint);
        expect(out.baseColors.at(1)[3] < 0 && out.baseColors.at(3)[3] < 0,
               "Leaked color on motion-only side");
    }
    for (int k = 0; k < 128; ++k) {
        const double t = ((k * 41) % 128 + .5) / 128.;
        timeUnderTest = t;
        steady(shell, dye, t, pure, colorScratch, true);
        factors(pure, t, false, true);
        steady(m, dye, t, out, scratch, false);
        factors(out, t, false, false);
        steady(shell, travel, t, out, scratch, true);
        factors(out, t, true, true);
    }
    for (const auto& a : {travel, dye})
        for (double t : {1., 0.}) {
            timeUnderTest = t;
            expect(samplePose(m, a, t, out, scratch), "Color endpoint missing");
            endpoint(m, a, t, out);
        }
}
void errors(const Model& m) {
    PoseWorkspace scratch;
    Pose p;
    expect(!samplePose(m, Animation{}, 0, p, scratch) && !scratch.bytes(), "Rest activated a fade");
    const Animation valid{0, 1, 0, false, 1, 1, 1, 0};
    const auto invalid = [&](Animation a, double t) {
        timeUnderTest = t;
        try {
            samplePose(m, a, t, p, scratch);
        } catch (const std::runtime_error&) {
            expect(true, "Rejected invalid animation");
            return;
        }
        throw std::runtime_error("Invalid transition accepted");
    };
    for (double t : {0., 1.5, 2.}) {
        for (int id : {-2, -1, 2}) {
            auto a = valid;
            a.clip = id;
            invalid(a, t);
            a = valid;
            a.nextClip = id;
            invalid(a, t); // -1 plus authored transition timing is also invalid.
        }
    }
    for (float bad : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
        invalid(valid, bad);
        for (auto field : {&Animation::offset, &Animation::nextOffset, &Animation::speed,
                           &Animation::transitionStart, &Animation::transitionDuration}) {
            auto a = valid;
            a.*field = bad;
            invalid(a, 0);
        }
    }
    for (auto field : {&Animation::transitionStart, &Animation::transitionDuration}) {
        auto a = valid;
        a.*field = -.125f;
        invalid(a, 1.5);
    }
    for (auto field : {&Animation::transitionStart, &Animation::transitionDuration, &Animation::nextOffset}) {
        auto a = valid;
        a.*field = 86401;
        invalid(a, 1.5);
    }
    auto negativeOffset = valid;
    negativeOffset.nextOffset = -86401;
    invalid(negativeOffset, 1.5);
    timeUnderTest = 1.5;
    expect(samplePose(m, valid, 1.5, p, scratch), "Recovery after invalid selection");
    compare(p.min.x, -.375, "Recovery after rejection");
}
} // namespace

int main() {
    try {
        Temp files;
        const auto triangle = files.load(crossfade::triangle());
        clocks(triangle);
        errors(triangle);
        skins(files.load(articulated()));
        colors(files.load(palette()));
        std::cout << "Crossfade CPU QA passed " << rigchecks::checks << " checks, " << endpoints
                  << " bitwise endpoints, " << warmed
                  << " warmed calls with zero C++ allocations, peak error " << maximumError << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Crossfade CPU QA failed at " << timeUnderTest << " s, check " << rigchecks::checks + 1
                  << ". " << e.what() << '\n';
        return 1;
    }
}
