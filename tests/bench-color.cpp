// Optional Release measurement, never a timing threshold. One JSON record on stdout.
#include "rig-fixtures.hpp"
#include "engine/d3d11/render_device.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdint>
#ifdef _WIN32
#include <objbase.h>
#elif defined(__linux__)
#include "linux-video.hpp"
#endif

namespace {
using namespace meridian;
using rigchecks::Builder;
using rigchecks::expect;
using rigchecks::Json;
constexpr int phases = 16, rounds = 8;
#ifdef _WIN32
constexpr auto untimedKey = "untimedWarpTotals"; // Preserve the original Windows output schema.
#else
constexpr auto untimedKey = "untimedSoftwareTotals";
#endif
enum Clip { Color, Control, Motion };

Builder panel(int cells) {
    // Two neighboring panels at different depths. Both grids have the same
    // unit bounds and one material. Only POSITION is needed in the file.
    Builder b(false);
    b.data.clear();
    b.doc.erase("accessors");
    b.doc.erase("bufferViews");
    rigchecks::Floats positions;
    positions.reserve(size_t(cells) * cells * 18);
    for (int y = 0; y < cells; ++y)
        for (int x = 0; x < cells; ++x) {
            const float z = x < cells / 2 ? 0.f : 1.f;
            auto point = [&](int i, int j) {
                positions.insert(positions.end(), {float(x + i) / cells, float(y + j) / cells, z});
            };
            point(0, 0);
            point(1, 0);
            point(1, 1);
            point(0, 0);
            point(1, 1);
            point(0, 1);
        }
    const int pos = b.floats(positions, 3);
    b.doc["accessors"][pos]["min"] = {0, 0, 0};
    b.doc["accessors"][pos]["max"] = {1, 1, 1};
    b.prim()["attributes"]["POSITION"] = pos;
    b.prim()["material"] = 0;
    b.doc["extensionsUsed"] = {"KHR_materials_unlit", "KHR_animation_pointer"};
    b.doc["materials"] = Json::array({Json::object()});
    auto& material = b.doc["materials"][0];
    material["doubleSided"] = true;
    material["extensions"]["KHR_materials_unlit"] = Json::object();
    material["pbrMetallicRoughness"]["baseColorFactor"] = {1, 1, 1, 1};

    // Builder's rotation layout supplies a VEC4. Replace the entire target.
    b.track("Color", 0, "rotation", {0, 1}, {0, 1, .25f, 1, 1, 0, .75f, .5f});
    auto& clips = b.doc["animations"];
    auto& target = clips[0]["channels"][0]["target"];
    target = {{"path", "pointer"}};
    target["extensions"]["KHR_animation_pointer"]["pointer"] =
        "/materials/0/pbrMetallicRoughness/baseColorFactor";
    auto control = clips[0];
    control["name"] = "Color plus identity translation";
    clips.push_back(std::move(control));
    b.track("", 0, "translation", {0, 1}, {0, 0, 0, 0, 0, 0}, "LINEAR", Control);
    b.track("Move", 0, "translation", {0, 1}, {0, 0, 0, .25f, 0, 0});
    return b;
}

struct Trial {
    std::string path;
    Model model;
    Pose full, render;
    int vertices, fullCalls;
    std::array<double, rounds> a{}, b{}, ratio{};
    uint32_t checksum = 2166136261u;
    uint64_t timedCheck = 0;
    int samples = 0;

    Trial(rigchecks::Temp& temp, int cells, int calls)
        : path(temp.write(panel(cells))), model(loadModel(path)), vertices(cells * cells * 6),
          fullCalls(calls) {
        expect(model.meshes.size() == 1 && model.meshes[0].vertices.size() == size_t(vertices) &&
                   animationClips(model).size() == 3,
               "Unexpected panel topology or clips");
    }

    // Compare the complete effective result outside all timing windows.
    void check(Clip clip, float t) {
        const Animation animation{clip, 1, 0, false};
        expect(samplePose(model, animation, t, full) && detail::sampleRenderPose(model, animation, t, render),
               "Missing pose");
        expect(full.vertices.size() == 1 && render.vertices.size() == (clip == Color ? 0u : 1u),
               "Unexpected geometry after clip switch");
        const float x = clip == Motion ? .25f * t : 0.f;
        expect(full.min == Vec3{x - .5f, -.5f, -.5f} && full.max == Vec3{x + .5f, .5f, .5f} &&
                   full.min == render.min && full.max == render.max,
               "Bounds mismatch");
        expect(full.baseColors == render.baseColors, "Color mismatch");
        if (clip == Motion)
            expect(full.baseColors.empty(), "Stale color after motion switch");
        else
            expect(full.baseColors.size() == 1 &&
                       full.baseColors[0] == std::array{t, 1 - t, .25f + .5f * t, 1 - .5f * t},
                   "Wrong linear RGBA");

        auto word = [&](uint32_t v) { checksum = (checksum ^ v) * 16777619u; };
        auto scalar = [&](float v) {
            if (!std::isfinite(v))
                throw std::runtime_error("Nonfinite sample");
            word(std::bit_cast<uint32_t>(v == 0 ? 0.f : v));
        };
        auto vec = [&](Vec3 v) {
            scalar(v.x);
            scalar(v.y);
            scalar(v.z);
        };
        word(clip);
        scalar(t);
        vec(full.min);
        vec(full.max);
        for (auto rgba : full.baseColors)
            for (float value : rgba)
                scalar(value);
        const auto& resolved = render.vertices.empty() ? model.meshes[0].vertices : render.vertices[0];
        expect(resolved.size() == size_t(vertices) && full.vertices[0].size() == resolved.size(),
               "Wrong effective vertex count");
        for (size_t i = 0; i < resolved.size(); ++i) {
            const auto& p = full.vertices[0][i];
            const auto& q = resolved[i];
            if (!(p.position == q.position && p.normal == q.normal && p.tangent == q.tangent &&
                  p.handedness == q.handedness && p.u == q.u && p.v == q.v && p.u1 == q.u1 && p.v1 == q.v1 &&
                  p.color == q.color))
                throw std::runtime_error("Effective vertex mismatch at " + std::to_string(i));
            vec(p.position);
            vec(p.normal);
            vec(p.tangent);
            for (float f : {p.handedness, p.u, p.v, p.u1, p.v1})
                scalar(f);
            word(p.color);
        }
        ++samples;
    }

    void verify() {
        for (int i = 0; i < phases; ++i) {
            const float t = float(i) / phases;
            check(Color, t);
            timedCheck += uint64_t(i + 1) * std::bit_cast<uint32_t>(t);
        }
        check(Color, 1);
        check(Control, .375f);
        check(Motion, .75f);
        check(Color, .125f);
        check(Motion, .25f);
        check(Control, .625f);
        check(Color, .875f);
    }

    // Repeat the same 16 phases more often on the cheaper paths to keep timer
    // granularity small. Both paths reuse a warmed Pose and consume the same word.
    template <bool (*sample)(const Model&, const Animation&, double, Pose&)>
    double measure(Pose& output, int calls) const {
        const Animation animation{Color, 1, 0, false};
        expect(calls > 0 && calls % phases == 0, "Incomplete timing cycle");
        uint64_t sum = 0;
        using Clock = std::chrono::steady_clock;
        const auto start = Clock::now();
        for (int i = 0; i < calls; ++i) {
            const int k = i % phases;
            sample(model, animation, double(k) / phases, output);
            sum += uint64_t(k + 1) * std::bit_cast<uint32_t>(output.baseColors[0][0]);
        }
        const auto elapsed = Clock::now() - start;
        expect(sum == timedCheck * (calls / phases), "Timed sample checksum mismatch");
        const auto ns = std::chrono::duration<double, std::nano>(elapsed).count() / calls;
        expect(ns > 0 && std::isfinite(ns), "Unresolved timer");
        return ns;
    }

    static constexpr int renderCalls = 65536;
    void pair(int i) {
        auto A = [&] { a[i] = measure<samplePose>(full, fullCalls); };
        auto B = [&] { b[i] = measure<detail::sampleRenderPose>(render, renderCalls); };
        if (i % 2) {
            B();
            A();
        } else {
            A();
            B();
        }
        ratio[i] = a[i] / b[i];
    }

    // Counters only. An identity TRS channel forces the regular animated
    // vertex path while keeping the color samples and every pixel unchanged.
    Json uploads(Renderer& renderer) const {
        renderer.primeModel(path, model);
        Scene s;
        s.style = Style::Clean;
        s.environment.shadows = false;
        s.camera.position = {0, 0, -3};
        auto& entity = s.entities.emplace_back();
        entity.id = 1;
        entity.shape = Shape::Model;
        entity.color = {1, 1, 1};
        entity.path = path;
        std::array<uint64_t, 2> animated{}, instances{};
        std::vector<uint8_t> previous;
        for (double t : {.125, .375, .625, .875}) {
            s.sampleTime = t;
            std::vector<uint8_t> reference;
            for (auto clip : {Control, Color}) {
                entity.animation = {clip, 1, 0, false};
                renderer.draw(s, 96, 96, false);
                const auto stats = renderer.stats();
                expect(renderer.warning().empty() && stats.assetLoads == 0 && stats.posesEvaluated == 1 &&
                           stats.visible == 1 && stats.triangles == uint64_t(vertices / 3),
                       "Unexpected renderer path");
                animated[clip] += stats.animatedBytes;
                instances[clip] += stats.uploadBytes;
                auto pixels = renderer.pixels();
                if (clip == Control) {
                    expect(!pixels.empty() && pixels != previous, "Control color did not change");
                    reference = std::move(pixels);
                } else {
                    expect(reference == pixels, "Identity TRS changed the rendered frame");
                    previous = std::move(pixels);
                }
            }
        }
        return {{"matchedFramePairs", 4},
                {"identityTrsAnimatedBytes", animated[Control]},
                {"colorOnlyAnimatedBytes", animated[Color]},
                {"identityTrsInstanceBytes", instances[Control]},
                {"colorOnlyInstanceBytes", instances[Color]}};
    }

    Json result(Renderer& renderer) const {
        auto median = [](auto v) {
            std::sort(v.begin(), v.end());
            return (v[rounds / 2 - 1] + v[rounds / 2]) * .5;
        };
        return {{"vertices", vertices},
                {"equivalentSamples", samples},
                {"poseChecksum32", checksum},
                {"weightedRedBitsPerCycle", timedCheck},
                {"fullCallsPerRound", fullCalls},
                {"renderCallsPerRound", renderCalls},
                {"fullNsPerCall", a},
                {"renderNsPerCall", b},
                {"medianFullNs", median(a)},
                {"medianRenderNs", median(b)},
                {"medianPairedFullOverRender", median(ratio)},
                {untimedKey, uploads(renderer)}};
    }
};
} // namespace

int main() {
#ifdef _WIN32
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
        std::cerr << "COM initialization failed\n";
        return 1;
    }
#endif
    int status = 0;
    try {
        rigchecks::Temp files;
        Trial smallTrial(files, 2, 8192), largeTrial(files, 100, phases);
        for (auto* trial : {&smallTrial, &largeTrial}) {
            trial->verify();
            trial->pair(0); // Discard one warm-up pair.
        }
        // Balance size order independently of AB/BA path order.
        for (int i = 0; i < rounds; ++i) {
            const bool largeFirst = (i / 2) % 2 != 0;
            (largeFirst ? largeTrial : smallTrial).pair(i);
            (largeFirst ? smallTrial : largeTrial).pair(i);
        }
#ifdef __linux__
        meridian::qa::VideoSession video(true);
#endif
        meridian::d3d::RenderDevice device(true);
        expect(device.software, "Expected a software rendering adapter");
        Json result = {{"benchmark", "color-pose"},
                       {"timed", "CPU sampler and checksum"},
                       {"rounds", rounds},
                       {"phases", phases},
                       {"verifiedClipSwitches", {"control", "motion", "color", "motion", "control", "color"}},
                       {"control", "same color plus identity translation"},
                       {"order", "AB BA, small first twice then large first twice"},
                       {"A", "samplePose"},
                       {"B", "sampleRenderPose"},
                       {"adapter", device.adapter},
                       {"small", smallTrial.result(device.renderer)},
                       {"large", largeTrial.result(device.renderer)}};
        std::cout << result.dump() << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        status = 1;
    }
#ifdef _WIN32
    CoUninitialize();
#endif
    return status;
}
