// Synthetic GLBs share only the fixture writer with the rig tests. Numeric
// color references use polynomials and hand-derived boundary cases.
#include "rig-fixtures.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {
using namespace meridian;
using rigchecks::Builder;
using rigchecks::Floats;
using rigchecks::Json;
using rigchecks::Temp;
using Color = std::array<double, 4>;
int checks = 0, samples = 0;
double maxError = 0;

void check(bool ok, std::string_view description) {
    if (!ok)
        throw std::runtime_error(std::string(description));
    ++checks;
}
template <class F> void rejects(F operation, std::string_view description) {
    try {
        operation();
    } catch (const std::runtime_error&) {
        check(true, description);
        return;
    }
    check(false, description);
}

// All static materials intentionally look identical. Only the GLB material
// index distinguishes them. A negative entry represents no material.
Builder fixture(std::initializer_list<int> order = {0}, int count = 1) {
    Builder b;
    b.doc["extensionsUsed"] = {"KHR_animation_pointer"};
    const Json material = {{"pbrMetallicRoughness", {{"baseColorFactor", {.125, .25, .5, .75}}}},
                           {"alphaMode", "BLEND"}};
    for (int i = 0; i < count; ++i)
        b.doc["materials"].push_back(material);
    const auto source = b.prim();
    auto& parts = b.doc["meshes"][0]["primitives"];
    parts = Json::array();
    for (int index : order) {
        parts.push_back(source);
        if (index >= 0)
            parts.back()["material"] = index;
    }
    return b;
}
int clip(Builder& b, const char* name) {
    auto& clips = b.doc["animations"];
    clips.push_back({{"name", name}});
    return int(clips.size()) - 1;
}
int clockInput(Builder& b, const Floats& keys) {
    const int index = b.floats(keys, 1);
    auto& a = b.doc["accessors"][index];
    a["min"] = Json::array({keys.front()});
    a["max"] = Json::array({keys.back()});
    return index;
}
void track(Builder& b, int animation, int material, int times, int values, const char* mode) {
    auto& c = b.doc["animations"][animation];
    const auto path = "/materials/" + std::to_string(material) + "/pbrMetallicRoughness/baseColorFactor";
    Json target = {{"path", "pointer"}, {"extensions", {{"KHR_animation_pointer", {{"pointer", path}}}}}};
    auto& samplers = c["samplers"];
    c["channels"].push_back({{"sampler", samplers.size()}, {"target", target}});
    samplers.push_back({{"input", times}, {"output", values}, {"interpolation", mode}});
}
template <class T, std::size_t N>
int packed(Builder& b, const std::array<T, N>& data, int component, bool normalized = true) {
    static_assert(N % 4 == 0);
    const int view = b.view(data.data(), N * sizeof(T));
    auto& a = b.doc["accessors"];
    a.push_back({{"bufferView", view},
                 {"count", N / 4},
                 {"type", "VEC4"},
                 {"componentType", component},
                 {"normalized", normalized}});
    return int(a.size()) - 1;
}
void sample(const Model& m, Animation a, double seconds, Pose& pose, std::size_t parts, double shift) {
    ++samples;
    check(samplePose(m, a, seconds, pose), "clip did not return a full pose");
    check(pose.vertices.size() == parts, "visible geometry count");
    // Builder's triangle spans 2 m in X and Y. An authored translation of
    // 2 m advances its normalized coordinates by one in the fixed rest frame.
    const std::array<Vec3, 3> rest{{{-.5f, -.5f, 0}, {.5f, -.5f, 0}, {-.5f, .5f, 0}}};
    for (const auto& part : pose.vertices) {
        check(part.size() == rest.size(), "triangle vertex count");
        for (std::size_t i = 0; i < rest.size(); ++i) {
            const auto p = part[i].position;
            check(std::abs(p.x - (rest[i].x + shift)) <= 2e-6 && p.y == rest[i].y && p.z == 0,
                  "sampled geometry and color clocks disagree");
        }
    }
    check(std::abs(pose.min.x - (shift - .5)) <= 2e-6 && std::abs(pose.max.x - (shift + .5)) <= 2e-6 &&
              pose.min.y == -.5f && pose.max.y == .5f && pose.min.z == 0 && pose.max.z == 0,
          "sampled bounds changed independently of the triangle");
}
void color(const Pose& pose, std::size_t part, Color expected, double tolerance = 0) {
    check(pose.baseColors.size() == pose.vertices.size(), "color slots must match rendered parts");
    const auto& actual = pose.baseColors.at(part);
    for (int j = 0; j < 4; ++j) {
        const double error = std::abs(expected[j] - actual[j]);
        maxError = std::max(maxError, error);
        if (!(actual[j] >= 0 && actual[j] <= 1 && error <= tolerance))
            std::cerr << "Sample " << samples << " part " << part << " component " << j << " expected "
                      << expected[j] << " got " << actual[j] << '\n';
        check(actual[j] >= 0 && actual[j] <= 1 && error <= tolerance, "RGBA sample outside tolerance");
    }
}

// Coefficients from the four endpoint constraints in each segment. The
// first duration is 5/2 s and the second is 1/2 s. Values are ordered
// constant, linear, quadratic, cubic. No production Hermite basis is used.
Color polynomial(int segment, double u) {
    constexpr double coefficients[2][4][4] = {
        {{.125, 1.25, -.375, -.375}, {.875, -1.25, .375, .375}, {.25, 5, -4.25, -.5}, {.75, -5, 3.5, 1}},
        {{.625, -.25, 1.5, -.875},
         {.375, .25, -1.125, .625},
         {.5, -.125, .875, -.5},
         {.25, .25, .875, -.75}}};
    Color result;
    for (int j = 0; j < 4; ++j) {
        const auto& p = coefficients[segment][j];
        result[j] = std::clamp(p[0] + u * (p[1] + u * (p[2] + u * p[3])), 0., 1.);
    }
    return result;
}
void cubic(Temp& files) {
    auto b = fixture();
    const auto times = clockInput(b, {1, 3.5f, 4});
    // Each key stores incoming derivative, RGBA and outgoing derivative.
    // The unused endpoint derivatives must never become sampled colors.
    const int values = b.floats({-12,   8,     -4,   1,    .125f, .875f, .25f, .75f,  .5f,  -.5f, 2,     -2,
                                 -.25f, .25f,  -2,   2,    .625f, .375f, .5f,  .25f,  -.5f, .5f,  -.25f, .5f,
                                 .25f,  -.25f, .25f, -.5f, 1,     .125f, .75f, .625f, 12,   -8,   4,     -1},
                                4);
    track(b, clip(b, "Nonuniform"), 0, times, values, "CUBICSPLINE");
    const auto file = files.write(std::move(b));
    const auto m = loadModel(file);
    const auto metadata = animationClips(file);
    check(metadata.size() == 1 && metadata[0].duration == 4 && animationClips(m).size() == 1 &&
              animationClips(m)[0].duration == 4,
          "color-only clip length includes its delayed start");
    Pose p;
    constexpr Animation once{0, 1, 0, false};
    for (int segment : {1, 0}) {
        for (int n = 0; n < 17; ++n) {
            const double u = (n * 5 % 17) / 16.;
            const double t = segment == 0 ? 1 + 2.5 * u : 3.5 + .5 * u;
            sample(m, once, t, p, 1, 0);
            color(p, 0, polynomial(segment, u));
        }
    }
    sample(m, once, 0, p, 1, 0);
    color(p, 0, {.125, .875, .25, .75});
    sample(m, once, 9, p, 1, 0);
    color(p, 0, {1, .125, .75, .625});
    sample(m, once, 2.25, p, 1, 0);
    // Unclamped blue is 13/8 and alpha is -3/4. Alpha zero is a real
    // override and cannot be mistaken for an unaffected material.
    color(p, 0, {.609375, .390625, 1, 0});
}

void finiteTangents(Temp& files) {
    auto b = fixture();
    const float big = std::numeric_limits<float>::max();
    const auto times = clockInput(b, {0, 16});
    const int values = b.floats({0,   0,    0,   0,    .125f, .25f, .5f,  .625f, big, big, -big, -big,
                                 big, -big, big, -big, .125f, .75f, .25f, .875f, 0,   0,   0,    0},
                                4);
    track(b, clip(b, "Balance"), 0, times, values, "CUBICSPLINE");
    const auto model = files.load(std::move(b));
    Pose p;
    for (double t : {4., 8., 12., 8.}) {
        sample(model, {0, 1, 0, false}, t, p, 1, 0);
        // At the midpoint the derivative multipliers are +2 and -2.
        // Red and alpha cancel, green and blue saturate in opposite directions.
        color(p, 0, t == 8 ? Color{.125, 1, 0, .75} : t < 8 ? Color{1, 1, 0, 0} : Color{0, 1, 0, 1});
    }
}

void sharedSteps(Temp& files) {
    auto b = fixture({0, 1}, 2);
    const float end = .1f, edge = std::nextafter(end, 0.f), prior = std::nextafter(edge, 0.f);
    const int anim = b.track("Pulse", 0, "translation", {0, edge, end}, {0, 0, 0, 2, 0, 0, 4, 0, 0}, "STEP");
    const int times = b.doc["animations"][anim]["samplers"][0]["input"].get<int>();
    track(b, anim, 0, times, b.floats({0, 0, 0, 0, .25f, .75f, .5f, 1, 1, 0, .5f, .25f}, 4), "STEP");
    track(b, anim, 1, times, b.floats({0, 1, 0, 1, .25f, .75f, .5f, 1, 1, 0, 1, 0}, 4), "LINEAR");
    const auto m = files.load(std::move(b));
    constexpr Color states[] = {{0, 0, 0, 0}, {.25, .75, .5, 1}, {1, 0, .5, .25}};
    struct Probe {
        double seconds;
        bool loop;
        int slot;
        double fraction;
    };
    // Clip evaluation uses a common float clock. The binary64 decimal
    // value .1 lies before the terminal key but rounds to that key.
    const Probe probes[] = {{prior, false, 0, double(prior) / edge},
                            {edge, false, 1, 1},
                            {std::nextafter(double(edge), 0.), false, 1, 1},
                            {std::nextafter(double(edge), 1.), true, 1, 1},
                            {end, false, 2, 0},
                            {std::nextafter(double(end), 0.), false, 2, 0},
                            {.1, false, 2, 0},
                            {.1, true, 0, 0},
                            {edge, true, 1, 1},
                            {end, true, 0, 0},
                            {edge / 2., false, 0, .5}};
    Pose p;
    for (auto [t, repeat, index, u] : probes) {
        sample(m, {0, 1, 0, repeat}, t, p, 2, index);
        color(p, 0, states[index]);
        color(p, 1, index == 2 ? Color{1, 0, 1, 0} : Color{.25 * u, 1 - .25 * u, .5 * u, 1}, 1e-7);
    }
}

void partMapping(Temp& files) {
    auto b = fixture({10, 0, 1, 10, -1}, 12);
    // A second node outside the selected scene uses a time-varying
    // material. It may extend its own clip but cannot add a visible part.
    auto hidden = b.prim();
    hidden["material"] = 11;
    b.doc["meshes"].push_back({{"primitives", Json::array({hidden})}});
    b.doc["nodes"].push_back({{"mesh", 1}});
    const int mixed = b.track("Interleaved", 0, "translation", {0, 1, 2}, {0, 0, 0, 2, 0, 0, 4, 0, 0});
    const int shared = b.doc["animations"][mixed]["samplers"][0]["input"].get<int>();
    const int delayed = clockInput(b, {.5f, 4});
    track(b, mixed, 10, delayed, b.floats({0, 1, .25f, 0, 1, 0, .75f, 1}, 4), "LINEAR");
    track(b, mixed, 0, shared, b.floats({1, 0, 0, 1, 0, 1, 0, .5f, 0, 0, 1, 0}, 4), "STEP");
    const int plain = b.track("Motion only", 0, "translation", {0, 2}, {0, 0, 0, -2, 0, 0});
    const int outside = clip(b, "Off scene");
    const int distant = clockInput(b, {1, 6});
    track(b, outside, 11, distant, b.floats({1, 0, 0, 1, 0, 0, 1, 0}, 4), "LINEAR");
    const auto file = files.write(std::move(b));
    ModelImportInfo report;
    const auto model = loadModel(file, &report);
    check(model.meshes.size() == 5 && report.clips.size() == 3 && report.clips[0].kept == 3 &&
              report.clips[1].kept == 1 && report.clips[2].kept == 1 && report.skippedChannels == 0,
          "kept color and motion channel counts");
    auto metadata = [](const auto& clips) {
        check(clips.size() == 3 && clips[0].name == "Interleaved" && clips[0].duration == 4 &&
                  clips[1].duration == 2 && clips[2].duration == 6,
              "durations use the longest accepted channel, including off-scene material targets");
    };
    metadata(animationClips(file));
    metadata(animationClips(model));

    const Color states[] = {{1, 0, 0, 1}, {0, 1, 0, .5}, {0, 0, 1, 0}};
    auto verify = [&](const Model& source, Animation a, double seconds, double local, Pose& p) {
        sample(source, a, seconds, p, 5, std::min(2., local));
        const double u = std::clamp((local - .5) / 3.5, 0., 1.);
        const Color tint{u, 1 - u, .25 + u * .5, u};
        color(p, 0, tint, 2e-7);
        color(p, 1, states[local < 1 ? 0 : local < 2 ? 1 : 2]);
        color(p, 3, tint, 2e-7);
        check(p.baseColors[0] == p.baseColors[3] && p.baseColors[2][3] < 0 && p.baseColors[4][3] < 0,
              "shared material and two independent sentinel slots");
    };
    Pose p, other;
    const Animation once{mixed, 1, 0, false};
    for (double t : {4., 0., 2., .25, 1., 3.125, .5, 1.75, 1.})
        verify(model, once, t, t, p);
    const auto preserved = p.baseColors;
    verify(model, {mixed, -2, 3, true}, 2, 3, other);
    verify(model, {mixed, 0, 1.5f, true}, 1e9, 1.5, other);
    check(p.baseColors == preserved, "independent scratch poses alias each other");
    check(!samplePose(model, {}, 1, p) && p.baseColors == preserved, "rest selection changed scratch data");
    sample(model, {plain, 1, 0, false}, 1, p, 5, -.5);
    check(p.baseColors.empty(), "ordinary clip retained a color override");
    verify(model, once, 2.5, 2.5, p);
    sample(model, {outside, 1, 0, false}, 3, p, 5, 0);
    check(p.baseColors.size() == 5 &&
              std::all_of(p.baseColors.begin(), p.baseColors.end(), [](auto c) { return c[3] < 0; }),
          "a material used outside the selected scene leaked to visible geometry");
    Model rigOnly;
    rigOnly.rig = model.rig;
    verify(rigOnly, once, 2.25, 2.25, p);
    for (int i : {0, 1, 2, 3}) {
        const auto& material = model.meshes[i].material;
        check(material.color == Vec3{.125f, .25f, .5f} && material.opacity == .75f,
              "sampling mutated the imported material");
    }
}

template <class T> void normalized(Temp& files, int component) {
    auto b = fixture();
    constexpr T hi = std::numeric_limits<T>::max();
    const int times = clockInput(b, {.25f, 2.25f});
    const std::array<T, 8> values{0, 1, T(hi - 1), hi, hi, T(hi - 1), 1, 0};
    track(b, clip(b, "Normalized"), 0, times, packed(b, values, component), "LINEAR");
    if constexpr (std::numeric_limits<T>::is_signed) {
        // Both signed codes at the negative endpoint denote -1. The
        // duplicated pairs must yield identical cubic results.
        constexpr T lo = std::numeric_limits<T>::min();
        const std::array<T, 24> rows{0, 0, 0,  0,      hi, hi, 0, 0, lo, T(-hi), hi, hi,
                                     0, 0, lo, T(-hi), hi, hi, 0, 0, 0,  0,      0,  0};
        track(b, clip(b, "Minus one"), 0, times, packed(b, rows, component), "CUBICSPLINE");
    }
    const auto m = files.load(std::move(b));
    Pose p;
    for (double u : {1., .25, .75, 0., .5}) {
        sample(m, {0, 1, 0, false}, .25 + 2 * u, p, 1, 0);
        const double g = (1 + (hi - 2.) * u) / hi;
        color(p, 0, {u, g, 1 - g, 1 - u}, 2e-7);
    }
    if constexpr (std::numeric_limits<T>::is_signed) {
        sample(m, {1, 1, 0, false}, 1.25, p, 1, 0);
        color(p, 0, {.75, .75, .5, .5});
    }
}

template <class T> void rawIntegers(Temp& files, int component) {
    // KHR_animation_pointer converts raw integers to equal floats before
    // interpolation. Each file below differs only in the last alpha key.
    const auto write = [&](T alpha) {
        auto b = fixture();
        const int input = clockInput(b, {0, 2});
        const std::array<T, 8> keys{0, 1, 1, 0, 1, 0, 0, alpha};
        track(b, clip(b, "Raw integers"), 0, input, packed(b, keys, component, false), "LINEAR");
        return files.write(std::move(b));
    };
    const auto model = loadModel(write(1));
    Pose p;
    for (double u : {0., .25, .5, .75, 1.}) {
        sample(model, {0, 1, 0, false}, 2 * u, p, 1, 0);
        color(p, 0, {u, 1 - u, 1 - u, u});
    }
    const auto above = write(2);
    rejects([&] { (void)loadModel(above); }, "raw integer color key above one was accepted");
    if constexpr (std::numeric_limits<T>::is_signed) {
        const auto below = write(-1);
        rejects([&] { (void)loadModel(below); }, "negative raw integer color key was accepted");
    }
}

void sparseAndConstant(Temp& files) {
    auto b = fixture({1, 0}, 2);
    const auto sparse = clip(b, "Sparse");
    const auto keys = clockInput(b, {0, 1, 3});
    const std::array<uint8_t, 12> base{0, 0, 255, 255, 0, 255, 0, 255, 0, 255, 0, 255};
    const auto values = packed(b, base, 5121);
    // Replace the middle key before interpolation, leaving both neighbors intact.
    const uint8_t index = 1;
    const std::array<uint8_t, 4> patch{255, 0, 255, 0};
    const int indices = b.view(&index, 1), replacement = b.view(patch.data(), patch.size());
    b.doc["accessors"][values]["sparse"] = {{"count", 1},
                                            {"indices", {{"bufferView", indices}, {"componentType", 5121}}},
                                            {"values", {{"bufferView", replacement}}}};
    track(b, sparse, 1, keys, values, "LINEAR");
    const auto still = clip(b, "Instant");
    const auto zero = clockInput(b, {0});
    track(b, still, 0, zero, b.floats({.625f, .375f, .875f, 0}, 4), "STEP");
    const auto m = files.load(std::move(b));
    const auto info = animationClips(m);
    check(info.size() == 2 && info[0].duration == 3 && info[1].duration == 0, "single-key clip duration");
    Pose p;
    constexpr double times[] = {0, .5, 1, 2, 3};
    constexpr Color expected[] = {{0, 0, 1, 1}, {.5, 0, 1, .5}, {1, 0, 1, 0}, {.5, .5, .5, .5}, {0, 1, 0, 1}};
    for (int i : {3, 0, 4, 1, 2}) {
        sample(m, {sparse, 1, 0, false}, times[i], p, 2, 0);
        color(p, 0, expected[i]);
        check(p.baseColors[1][3] < 0, "constant color leaked into the sparse clip");
        sample(m, {still, -1, 1, true}, times[i] * 1e6, p, 2, 0);
        color(p, 1, {.625, .375, .875, 0});
        check(p.baseColors[0][3] < 0, "sparse color leaked into the constant clip");
    }
}

void invalid(Temp& files) {
    const auto badTrack = [&](const Floats& values, const char* mode) {
        auto b = fixture();
        const int input = clockInput(b, {0, 1});
        track(b, clip(b, "Invalid"), 0, input, b.floats(values, 4), mode);
        const auto file = files.write(std::move(b));
        rejects([&] { (void)loadModel(file); }, "invalid key or nonfinite derivative was accepted");
    };
    for (float value : {-.25f, std::nextafter(0.f, -1.f), std::nextafter(1.f, 2.f),
                        std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        badTrack({0, 0, 0, 1, 0, 1, 0, value}, "STEP");
        Floats cubicRows(24, 0);
        cubicRows[17] = value; // Second key's green component, between its derivatives.
        badTrack(cubicRows, "CUBICSPLINE");
    }
    Floats cubicRows(24, 0);
    cubicRows[8] = -std::numeric_limits<float>::infinity();
    badTrack(cubicRows, "CUBICSPLINE");
    auto b = fixture();
    const int input = clockInput(b, {0, 1});
    const std::array<int8_t, 8> signedKeys{0, 0, 0, 127, -1, 1, 1, 1};
    track(b, clip(b, "Bad signed key"), 0, input, packed(b, signedKeys, 5120), "LINEAR");
    const auto negative = files.write(std::move(b));
    rejects([&] { (void)loadModel(negative); }, "negative normalized key was accepted");
}
} // namespace

int main() {
    try {
        Temp files;
        cubic(files);
        finiteTangents(files);
        sharedSteps(files);
        partMapping(files);
        normalized<int8_t>(files, 5120);
        normalized<uint8_t>(files, 5121);
        normalized<int16_t>(files, 5122);
        normalized<uint16_t>(files, 5123);
        rawIntegers<int8_t>(files, 5120);
        rawIntegers<uint8_t>(files, 5121);
        rawIntegers<int16_t>(files, 5122);
        rawIntegers<uint16_t>(files, 5123);
        sparseAndConstant(files);
        invalid(files);
        std::cout << checks << " color track QA checks over " << samples
                  << " pose samples, peak absolute RGBA error " << maxError << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Color track QA failed after " << checks << " checks at sample " << samples << ". "
                  << e.what() << '\n';
        return 1;
    }
}
