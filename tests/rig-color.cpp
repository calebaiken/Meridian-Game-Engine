#include "rig-fixtures.hpp"
#include <array>
#include <type_traits>

using namespace rigchecks;
using namespace meridian;

namespace {
using RGBA = std::array<float, 4>;

Builder surface() {
    Builder b;
    b.doc["extensionsUsed"] = {"KHR_animation_pointer"};
    b.doc["materials"] = Json::array({Json::object()});
    b.prim()["material"] = 0;
    return b;
}

int colorTrack(Builder& b, const char* label, int material, const Floats& times, const Floats& rgba,
               const char* mode = "LINEAR", int clip = -1) {
    // Builder::track uses a rotation channel for its VEC4 output layout.
    // Replace the complete target so no node survives alongside the pointer.
    clip = b.track(label, 0, "rotation", times, rgba, mode, clip);
    const auto path = "/materials/" + std::to_string(material) + "/pbrMetallicRoughness/baseColorFactor";
    b.doc["animations"][clip]["channels"].back()["target"] = {
        {"path", "pointer"}, {"extensions", {{"KHR_animation_pointer", {{"pointer", path}}}}}};
    return clip;
}

Json& output(Builder& b) {
    const int id = b.doc["animations"].back()["samplers"].back()["output"];
    return b.doc["accessors"][id];
}

void rgba(const Pose& p, size_t part, RGBA value) {
    const auto& actual = p.baseColors.at(part);
    for (int i = 0; i < 4; ++i)
        close(actual[i], value[i], "Linear base factor", 2e-6);
}

void sameBounds(const Pose& p, Vec3 lo, Vec3 hi) {
    for (int i = 0; i < 3; ++i) {
        close(p.min[i], lo[i], "Minimum visible bound");
        close(p.max[i], hi[i], "Maximum visible bound");
    }
}

Builder bindings(bool sharedTime) {
    auto b = surface();
    // Materials 0 and 2 start identical, two instances each reference
    // material 2 twice, and the fourth primitive has no material at all.
    const Json red = {{"pbrMetallicRoughness", {{"baseColorFactor", {1, 0, 0, 1}}}}};
    b.doc["materials"] = Json::array({red, Json::object(), red, Json::object()});
    b.prim()["material"] = 2;
    auto p = b.prim();
    for (int id : {0, 2, -1}) {
        if (id >= 0)
            p["material"] = id;
        else
            p.erase("material");
        b.doc["meshes"][0]["primitives"].push_back(p);
    }
    b.doc["nodes"].push_back({{"mesh", 0}, {"translation", {4, 0, 0}}});
    b.doc["scenes"][0]["nodes"] = {0, 1};
    p["material"] = 3;
    b.doc["meshes"].push_back({{"primitives", Json::array({p})}});
    b.doc["nodes"].push_back({{"mesh", 1}}); // Outside the selected scene.

    const Floats gradient{0, 1, 0, .25f, 1, 0, 1, .75f};
    colorTrack(b, "Fade", 2, {0, 2}, gradient);
    colorTrack(b, "Cut", 0, {.25f, .75f, 1.25f}, {0, 0, 0, 0, 1, 1, 1, 1, 0, 1, 0, .5f}, "STEP");
    const int mixed = b.track("Mixed", 0, "translation", {0, 2}, {0, 0, 0, 2, 0, 0});
    colorTrack(b, "", 0, {0, 3}, {1, 0, 0, 1, 0, 0, 1, 0}, "LINEAR", mixed);
    colorTrack(b, "", 2, {0, 2}, gradient, "LINEAR", mixed);
    if (sharedTime) {
        auto& samplers = b.doc["animations"][mixed]["samplers"];
        samplers[2]["input"] = samplers[0]["input"];
    }
    b.track("Move", 0, "translation", {0, 2}, {0, 0, 0, 0, 2, 0});
    colorTrack(b, "Hidden", 3, {0, 4}, gradient);
    return b;
}

void checkBindings(Temp& temp) {
    const auto path = temp.write(bindings(true));
    const auto m = loadModel(path);
    const auto independent = temp.load(bindings(false));
    expect(m.meshes.size() == 8, "Unexpected material test topology");
    expect(rigBytes(independent) == rigBytes(m) + sizeof(Floats) + 2 * sizeof(float),
           "Mixed color and motion channels did not share their input");
    const auto checkLabels = [](const auto& clips) {
        expect(clips.size() == 5 && clips[0].name == "Fade" && clips[1].name == "Cut" &&
                   clips[2].name == "Mixed" && clips[3].name == "Move" && clips[4].name == "Hidden",
               "Color clips lost their names or file order");
        const float duration[]{2, 1.25f, 3, 2, 4};
        const uint32_t colors[]{1, 1, 2, 0, 1};
        for (int i = 0; i < 5; ++i) {
            close(clips[i].duration, duration[i], "Color track duration");
            expect(clips[i].colorChannels == colors[i],
                   "Metadata counted material uses instead of color channels");
        }
    };
    checkLabels(animationClips(path));
    checkLabels(animationClips(m));

    Pose full, render, separate;
    const Animation fade{0, 1, 0, false};
    expect(samplePose(m, fade, .5, full) && full.vertices.size() == 8 && full.baseColors.size() == 8,
           "Public sampler omitted geometry for a color-only clip");
    position(full, 0, {-.5f, -.5f, 0});
    sameBounds(full, {-.5f, -.5f, 0}, {.5f, .5f, 0});
    for (size_t i = 0; i < 8; ++i) {
        if (i % 2 == 0)
            rgba(full, i, {.25f, .75f, .25f, .375f});
        else
            expect(full.baseColors[i][3] < 0, "Color leaked to an unrelated or implicit material");
    }
    expect(detail::sampleRenderPose(m, fade, .5, render) && render.vertices.empty() &&
               render.baseColors == full.baseColors,
           "Color-only render pose did not reuse bind geometry");
    sameBounds(render, full.min, full.max);
    const auto* storage = render.baseColors.data();
    detail::sampleRenderPose(m, {0, -1, 0, true}, .25, render);
    expect(storage == render.baseColors.data(), "Repeated color sample did not reuse caller storage");
    rgba(render, 0, {.875f, .125f, .875f, .6875f});
    rgba(full, 0, {.25f, .75f, .25f, .375f});
    detail::sampleRenderPose(m, {0, 1, 0, true}, std::nextafter(2., 0.), render);
    rgba(render, 0, {0, 1, 0, .25f});
    detail::sampleRenderPose(m, fade, 3, render);
    rgba(render, 0, {1, 0, 1, .75f});
    const Animation cut{1, 1, 0, false};
    for (float t : {0.f, std::nextafter(.75f, 0.f), .75f, 2.f}) {
        detail::sampleRenderPose(m, cut, t, render);
        for (size_t i = 0; i < 8; ++i) {
            if (i % 4 == 1)
                rgba(render, i, t < .75f ? RGBA{} : t < 1.25f ? RGBA{1, 1, 1, 1} : RGBA{0, 1, 0, .5f});
            else
                expect(render.baseColors.at(i)[3] < 0, "Stale color retained after clip switch");
        }
    }

    const Animation mixed{2, 1, 0, false};
    for (float t : {2.5f, 1.f, 0.f, 3.f, .25f, 1.f}) {
        samplePose(m, mixed, t, full);
        samplePose(independent, mixed, t, separate);
        expect(detail::sampleRenderPose(m, mixed, t, render) && render.vertices.size() == 8 &&
                   render.baseColors == full.baseColors && render.baseColors == separate.baseColors,
               "Mixed render pose lost geometry or changed color bits");
        sameBounds(render, full.min, full.max);
        const float u = std::min(1.f, t / 2);
        position(render, 0, {-.5f + u / 3, -.5f, 0});
        rgba(render, 0, {u, 1 - u, u, .25f + u * .5f});
        rgba(render, 1, {1 - t / 3, 0, t / 3, 1 - t / 3});
    }
    expect(detail::sampleRenderPose(m, {4}, 1, render) && render.vertices.empty() &&
               render.baseColors.size() == 8,
           "Hidden material lost its clip or inherited dynamic geometry");
    for (const auto& c : render.baseColors)
        expect(c[3] < 0, "Hidden material affected a visible surface");
    expect(detail::sampleRenderPose(m, {3}, 1, render) && render.vertices.size() == 8 &&
               render.baseColors.empty(),
           "Motion-only sampler retained color overrides");
    position(render, 0, {-.5f, 0, 0});
    expect(!detail::sampleRenderPose(m, {-1}, 0, render) && render.vertices.size() == 8,
           "Rest request modified caller geometry");
    position(render, 0, {-.5f, 0, 0});
    expect(m.meshes[0].material.color.y == 0 && m.meshes[0].material.opacity == 1,
           "Sampling mutated shared material factors");
}

void checkPartLimits(Temp& temp) {
    auto b = surface();
    b.doc["nodes"][0]["scale"] = {1, .00025f, 1};
    b.prim()["material"] = 7;
    for (int i = 0; i < 8; ++i) {
        if (i)
            b.doc["materials"].push_back(Json::object());
        colorTrack(b, "Many", i, {0}, {i / 8.f, 0, 0, 1}, "STEP", i ? 0 : -1);
    }
    Pose p;
    const auto m = temp.load(b);
    expect(animationClips(m)[0].colorChannels == 8, "Color channel budget coupled to node count");
    detail::sampleRenderPose(m, {0}, 0, p);
    rgba(p, 0, {.875f, 0, 0, 1});
    sameBounds(p, {-.5f, -.25f, 0}, {.5f, .25f, 0});
    expect(p.vertices.empty(), "Tiny bind geometry copied into pure color pose");
}

void checkSkin(Temp& temp) {
    auto b = skin();
    b.doc["extensionsUsed"] = {"KHR_animation_pointer"};
    b.doc["materials"] = Json::array({Json::object()});
    b.prim()["material"] = 0;
    // The same VEC4 sampler feeds a rotating joint and a material. The
    // rotation requires spherical interpolation, the color must stay linear.
    auto& channels = b.doc["animations"][3]["channels"];
    auto color = channels[1];
    color["target"] = {
        {"path", "pointer"},
        {"extensions",
         {{"KHR_animation_pointer", {{"pointer", "/materials/0/pbrMetallicRoughness/baseColorFactor"}}}}}};
    channels.push_back(color);
    colorTrack(b, "Tint only", 0, {0, 1}, {0, 1, 0, 1, 1, 0, 1, 0});
    auto m = temp.load(b);
    Pose p;
    const Animation pivot{3, 1, 0, false};
    detail::sampleRenderPose(m, pivot, .5, p);
    constexpr float z = .35355339f;
    rgba(p, 0, {0, 0, z, .5f + z});
    detail::sampleRenderPose(m, pivot, 1, p);
    position(p, 1, {1.5f, -.5f, 0});
    detail::sampleRenderPose(m, {4}, .5, p);
    expect(p.vertices.empty(), "Color-only sample retained a transformed skin");
    sameBounds(p, {-.5f, -.5f, 0}, {.5f, .5f, 0});
    rgba(p, 0, {.5f, .5f, .5f, .5f});
    samplePose(m, {4}, .5, p);
    position(p, 1, {.5f, -.5f, 0});
    position(p, 2, {-.5f, .5f, 0});
    samplePose(m, {0}, .5, p);
    expect(p.baseColors.empty(), "Public motion-only sample retained a previous material");
    position(p, 1, {.5f, 0, 0});
}

void checkCubic(Temp& temp) {
    auto b = surface();
    colorTrack(b, "Curve", 0, {.5f, 2.5f}, {0,  0, 0,   0,    .25f, .25f, .25f, .75f, 4, -4, 1, -1.5f,
                                            -4, 4, .5f, 1.5f, .75f, .75f, .75f, .25f, 0, 0,  0, 0},
               "CUBICSPLINE");
    auto m = temp.load(b);
    Pose p;
    const Animation one{0, 1, 0, false};
    detail::sampleRenderPose(m, one, 0, p);
    rgba(p, 0, {.25f, .25f, .25f, .75f});
    // At one quarter, the incoming and outgoing derivative coefficients
    // are -3/32 and 9/32 seconds. Clamp only the final Hermite value.
    detail::sampleRenderPose(m, one, 1, p);
    rgba(p, 0, {1, 0, .5625f, .109375f});
    samplePose(m, one, 1.5, p);
    rgba(p, 0, {1, 0, .625f, 0});
    samplePose(m, one, 2.5, p);
    rgba(p, 0, {.75f, .75f, .75f, .25f});

    // The derivatives are finite. At the midpoint their coefficients are
    // +2 and -2, so the first two lanes saturate and the last two cancel.
    auto extreme = surface();
    const float big = std::numeric_limits<float>::max();
    colorTrack(extreme, "Extreme", 0, {0, 16}, {0,    0,   0,   0,    0, 0, .125f, .75f, big, -big, big, -big,
                                                -big, big, big, -big, 0, 0, .125f, .75f, 0,   0,    0,   0},
               "CUBICSPLINE");
    detail::sampleRenderPose(temp.load(extreme), {0}, 8, p);
    rgba(p, 0, {1, 0, .125f, .75f});

    // At t=1 the two slope products differ by exactly one, although the
    // elapsed time 1 - 2^-60 rounds to one even in double precision.
    auto offsetCurve = surface();
    const float slope = std::ldexp(1.f, 60);
    colorTrack(offsetCurve, "Near cancellation", 0, {1 / slope, 2},
               {0,     0,      0, 0, .125f, .75f, 0, 1, slope, -slope, 0, 0,
                slope, -slope, 0, 0, .125f, .75f, 0, 1, 0,     0,      0, 0},
               "CUBICSPLINE");
    detail::sampleRenderPose(temp.load(offsetCurve), {0}, 1, p);
    rgba(p, 0, {.375f, .5f, 0, 1});
}

template <typename T> void checkIntegers(Temp& temp, int component) {
    auto b = surface();
    colorTrack(b, "Normalized", 0, {0, 1}, Floats(8));
    constexpr T hi = std::numeric_limits<T>::max();
    constexpr T q = hi / 3;
    const T values[]{0, q, hi, hi, hi, hi, q, 0};
    auto encoded = [&](const T* data, size_t bytes, bool normalized) {
        auto& a = output(b);
        a["bufferView"] = b.view(data, bytes);
        a["componentType"] = component;
        a["normalized"] = normalized;
    };
    encoded(values, sizeof(values), true);
    const auto model = temp.load(b);
    Pose p;
    detail::sampleRenderPose(model, {0}, .25, p);
    constexpr float r = float(q) / hi;
    rgba(p, 0, {.25f, .75f * r + .25f, .75f + .25f * r, .75f});
    if constexpr (std::is_signed_v<T>) {
        constexpr T lo = std::numeric_limits<T>::min();
        colorTrack(b, "Signed", 0, {0, 2}, Floats(24), "CUBICSPLINE");
        T curve[24]{};
        curve[4] = curve[16] = hi;
        curve[8] = curve[13] = lo;
        encoded(curve, sizeof(curve), true);
        samplePose(temp.load(b), {1}, 1, p);
        rgba(p, 0, {.75f, .25f, 0, 0});
        curve[7] = lo;
        encoded(curve, sizeof(curve), true);
        reject([&] { temp.load(b); }, "Negative normalized alpha accepted");
    }

    // Raw integer keys represent literal 0 and 1. Raw derivatives can have
    // larger magnitudes and must not be divided by the encoding's maximum.
    b = surface();
    colorTrack(b, "Raw", 0, {0, 1}, Floats(8));
    const T raw[]{0, 1, 1, 0, 1, 0, 0, 1};
    encoded(raw, sizeof(raw), false);
    colorTrack(b, "Raw derivatives", 0, {0, 2}, Floats(24), "CUBICSPLINE");
    T curve[24]{};
    curve[4] = curve[6] = curve[18] = curve[7] = curve[19] = 1;
    curve[9] = curve[14] = 3;
    if constexpr (std::is_signed_v<T>)
        curve[11] = -3;
    encoded(curve, sizeof(curve), false);
    const auto rawModel = temp.load(b);
    samplePose(rawModel, {0}, .25, p);
    rgba(p, 0, {.25f, .75f, .75f, .25f});
    samplePose(rawModel, {1}, 1, p);
    rgba(p, 0, {.5f, .75f, .25f, std::is_signed_v<T> ? .25f : 1.f});
    curve[19] = 2;
    encoded(curve, sizeof(curve), false);
    reject([&] { temp.load(b); }, "Out-of-range raw key accepted");
}

void checkSparse(Temp& temp) {
    auto b = surface();
    colorTrack(b, "Sparse", 0, {0, 1, 2}, Floats(12));
    const uint8_t index = 1;
    const RGBA green{0, 1, .25f, .5f};
    const int ids = b.view(&index, 1), data = b.view(green.data(), sizeof(green));
    auto& a = output(b);
    a.erase("bufferView");
    a["sparse"] = {{"count", 1},
                   {"indices", {{"componentType", 5121}, {"bufferView", ids}}},
                   {"values", {{"bufferView", data}}}};
    const auto m = temp.load(b);
    Pose p;
    detail::sampleRenderPose(m, {0}, .5, p);
    rgba(p, 0, {0, .5f, .125f, .25f});
    detail::sampleRenderPose(m, {0}, 1, p);
    rgba(p, 0, green);
    detail::sampleRenderPose(m, {0, 1, 0, false}, 2, p);
    rgba(p, 0, {});
}

void checkInvalid(Temp& temp) {
    for (float x : {-.1f, 1.001f, std::numeric_limits<float>::infinity()}) {
        auto b = surface();
        colorTrack(b, "Invalid", 0, {0, 1}, {0, 0, 0, 1, 0, x, 0, 1});
        reject([&] { temp.load(b); }, "Invalid key accepted");
    }
    for (int index : {7, 9, 16}) {
        auto b = surface();
        Floats curve(24);
        curve[index] = index == 9 ? std::numeric_limits<float>::quiet_NaN() : 1.01f;
        colorTrack(b, "Invalid", 0, {0, 1}, curve, "CUBICSPLINE");
        reject([&] { temp.load(b); }, "Invalid cubic key or derivative accepted");
    }
    auto b = surface();
    colorTrack(b, "Invalid", 0, {0, 1, 1}, Floats(12));
    reject([&] { temp.load(b); }, "Repeated color times accepted");

    Builder node;
    node.track("Rotation", 0, "rotation", {0, 1}, Floats(8));
    const int raw = node.bytes({0, 0, 0, 1, 0, 0, 1, 0});
    node.doc["animations"][0]["samplers"][0]["output"] = raw;
    reject([&] { temp.load(node); }, "Raw color inputs relaxed the rotation format");
}
} // namespace

int main() {
    try {
        Temp temp;
        checkBindings(temp);
        checkPartLimits(temp);
        checkSkin(temp);
        checkCubic(temp);
        checkIntegers<uint8_t>(temp, 5121);
        checkIntegers<int8_t>(temp, 5120);
        checkIntegers<uint16_t>(temp, 5123);
        checkIntegers<int16_t>(temp, 5122);
        checkSparse(temp);
        checkInvalid(temp);
        std::cout << checks << " material animation checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << "After " << checks << " material animation checks: " << e.what() << '\n';
        return 1;
    }
}
