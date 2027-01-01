#include "engine/files.hpp"
#include "engine/camera.hpp"
#include "engine/lens.hpp"
#include "engine/curve_detail.hpp"
#include "engine/fields.hpp"
#include "engine/renderer.hpp"
#include "engine/shutter.hpp"
#include "engine/assets.hpp"
#include "engine/rig.hpp"
#include "engine/media.hpp"
#include "engine/installation.hpp"
#include "engine/input_map.hpp"
#include "engine/input_trace.hpp"
#include "engine/physics.hpp"
#include "engine/responses.hpp"
#include "engine/package.hpp"
#include "engine/d3d11/render_device.hpp"
#ifdef __linux__
#include <SDL.h>
#include <cstdio>
#endif
#include <cmath>
#include <chrono>
#include "engine/runtime.hpp"
#include "vendor/json.hpp"
#include <algorithm>
#include <charconv>
#include <iostream>
#include <limits>
#include <optional>
#include <unordered_set>
#include <vector>

namespace {
using namespace meridian;
using json = nlohmann::json;
using std::string;
constexpr unsigned maxTicks = 1'000'000;
// Match the scene's world-coordinate limit. Four times that covers the
// longest diagonal between legal origins and even the largest box corners.
constexpr double castExtent = 1'000'000, castTravel = 4 * castExtent;
constexpr double castDirection = std::numeric_limits<float>::max();

json usage() {
    return {"meridian-cli schema",
            "meridian-cli new [2D|2.5D|3D] [--view free|isometric|topDown] [--out new-file]",
            "meridian-cli validate scene-file",
            "meridian-cli inspect scene-file",
            "meridian-cli cast scene-file --origin X Y Z --direction X Y Z --distance METRES "
            "[--radius METRES] [--category BITS] [--mask BITS] [--ignore ID] [--only all|solids|sensors]",
            "meridian-cli inspect-model model.glb [--clip INDEX [--time SECONDS]]",
            "meridian-cli patch scene-file patch-file [--out new-file]",
            "meridian-cli step scene-file ticks [--input trace.json] [--out new-file]",
            "meridian-cli package scene-file --out new-folder [--mode simulation|sequence]",
            "meridian-cli profile scene-file [--view free|isometric|topDown] "
            "[--width W --height H --time seconds --fps rate --frames N --warmup N --warp]",
            "meridian-cli render scene-file [--view free|isometric|topDown] "
            "[--width W --height H --time seconds --warp] [--samples N --shutter degrees --fps rate] "
            "[--lens-samples N] --out new.png",
            "meridian-cli movie scene-file [--view free|isometric|topDown] "
            "[--width W --height H --fps rate --warp] [--samples N --shutter degrees] "
            "[--lens-samples N] --out new.mp4"};
}

json schema() {
    Scene s;
    Entity e;
    e.id = 1;
    s.entities.push_back(e);
    s.materials.push_back({1});
    s.fields.push_back({1});
    s.spriteClips.push_back({1});
    s.spriteClips.back().frames.emplace_back();
    s.actions.push_back({1, "Action", {}});
    s.entities.front().responses.push_back({1});
    json defaults = json::parse(serializeScene(s));
    json entity = defaults.at("entities").at(0);
    json response = entity.at("responses").at(0);
    response.erase("action");
    entity["responses"].clear();
    defaults["actions"].clear();
    auto bindings = json::array();
    for (auto binding : supportedBindings())
        bindings.push_back(string(binding));
    auto views = json::array();
    for (auto view : {CameraView::Free, CameraView::Isometric, CameraView::TopDown})
        views.push_back(string(viewName(view)));
    json material = defaults.at("materials").at(0);
    json field = defaults.at("fields").at(0);
    json sprite = defaults.at("spriteClips").at(0);
    const json frame = sprite.at("frames").at(0);
    sprite["frames"].clear();
    sprite.erase("id");
    defaults["spriteClips"].clear();
    defaults["fields"].clear();
    field.erase("id");
    defaults["materials"].clear();
    material.erase("id");
    defaults["entities"].clear();
    entity.erase("id");
    return {
        {"ok", true},
        {"usage", usage()},
        {"required", {"version", "entities"}},
        {"dimensions", {"2D", "2.5D", "3D"}},
        {"views", views},
        {"cast",
         {{"units", "m"},
          {"required", {"origin", "direction", "distance"}},
          {"maxAbsOrigin", castExtent},
          {"maxAbsDirection", castDirection},
          {"minDistance", 0},
          {"maxDistance", castTravel},
          {"minRadius", 0},
          {"maxRadius", castExtent},
          {"defaultRadius", 0},
          {"minCategory", 1},
          {"maxCategory", allCategories},
          {"defaultCategory", QueryFilter{}.category},
          {"minMask", 0},
          {"maxMask", allCategories},
          {"defaultMask", QueryFilter{}.mask},
          {"minIgnore", 1},
          {"maxIgnore", 0x7fffffffu},
          {"defaultIgnore", nullptr},
          {"only", {"all", "solids", "sensors"}},
          {"defaultOnly", "all"},
          {"planar", "Cast in XY, retain origin Z and require a nonzero XY direction."}}},
        {"profile",
         {{"minFrames", 1},
          {"maxFrames", profileCapacity},
          {"defaultFrames", 1},
          {"minWarmup", 0},
          {"maxWarmup", profileCapacity},
          {"defaultWarmup", 0},
          {"minFps", 1},
          {"maxFps", 240},
          {"defaultFps", 24},
          {"defaultWidth", 1280},
          {"defaultHeight", 720}}},
        {"curveDetail",
         {{"minimumPixels", minDetailPixels},
          {"maximumPixels", maxDetailPixels},
          {"defaultPixels", Entity{}.detailPixels},
          {"levels", curveLevels}}},
        {"boxTaper",
         {{"faces", {"negativeX", "positiveX", "negativeY", "positiveY", "negativeZ", "positiveZ"}},
          {"minimumScale", minimumBoxScale},
          {"maximumScale", 1}}},
        {"shutter",
         {{"minSamples", 1},
          {"maxSamples", 32},
          {"defaultSamples", Shutter{}.samples},
          {"minDegrees", 0},
          {"maxDegrees", 360},
          {"defaultDegrees", Shutter{}.degrees},
          {"minFps", 1},
          {"maxFps", 240},
          {"defaultFps", 24}}},
        {"lens",
         {{"minSamples", minLensSamples},
          {"maxSamples", maxLensSamples},
          {"defaultSamples", Shutter{}.lensSamples},
          {"maxExposureViews", maxExposureViews},
          {"minApertureMm", minApertureMm},
          {"maxApertureMm", maxApertureMm},
          {"defaultApertureMm", Camera{}.apertureMm},
          {"minFocusMeters", minFocusMeters},
          {"maxFocusMeters", maxFocusMeters},
          {"defaultFocusMeters", Camera{}.focusMeters}}},
        {"input",
         {{"bindings", bindings},
          {"responses", {"accelerate", "onPress", "onRelease"}},
          {"maxActions", maxActions},
          {"maxBindingsPerAction", maxActionBindings},
          {"maxNameBytes", maxActionNameBytes},
          {"maxResponsesPerEntity", maxEntityResponses},
          {"maxResponses", maxSceneResponses},
          {"maxVectorComponent", maxResponseComponent},
          {"units", {{"accelerate", "m/s^2"}, {"onPress", "m/s"}, {"onRelease", "m/s"}}},
          {"responseDefaults", response},
          {"actionRequired", {"id", "name"}},
          {"responseRequired", {"action"}},
          {"maxEvents", InputTrace::maxEvents},
          {"maxBytes", InputTrace::maxBytes},
          {"tickOrigin", 0},
          {"event", {{"tick", 0}, {"action", "Action"}, {"down", true}}},
          {"ordering", "Nondecreasing ticks below the step count. Equal ticks run in array order."}}},
        {"playback",
         {{"modes", {"simulation", "sequence"}},
          {"defaultMode", "simulation"},
          {"startOptions", {{"simulation", "--ticks"}, {"sequence", "--time"}}},
          {"player", utf8(nativePath(installedPlayerPath()).filename().native())},
          {"snapshot", "--snapshot"}}},
        {"styles", {"pixel16", "pixel32", "clean", "cartoon", "realistic", "cinematic"}},
        {"shapes", {"box", "sphere", "cylinder", "plane", "sprite", "model"}},
        {"bodies", {"none", "static", "dynamic", "kinematic"}},
        {"colliders", {"box", "sphere"}},
        {"lightKinds", {"off", "point", "spot"}},
        {"alphaModes", {"opaque", "mask", "blend"}},
        {"materialDefaults", material},
        {"fieldKinds", {"inverseSquare", "radial", "directional", "vortex"}},
        {"fieldDefaults", field},
        {"fieldId", "Unique within fields, integer from 1 to 2147483647"},
        {"maxFields", maxFields},
        {"maxFieldAcceleration", maxFieldAcceleration},
        {"fieldTiming", "Seconds since the first fixed tick. Each step command starts at zero."},
        {"fieldStrengthUnits",
         {{"inverseSquare", "m^3/s^2"}, {"radial", "m/s^2"}, {"directional", "m/s^2"}, {"vortex", "rad/s"}}},
        {"spriteClipDefaults", sprite},
        {"spriteFrameDefaults", frame},
        {"spriteLimits",
         {{"clips", 4096},
          {"framesPerClip", 4096},
          {"totalFrames", 65536},
          {"axisCells", 256},
          {"fps", 1000},
          {"ticks", 1000000}}},
        {"maxTicks", maxTicks},
        {"sceneDefaults", defaults},
        {"entityDefaults", entity},
        {"entityId", "Unique integer from 1 to 2147483647"},
        {"patch",
         "JSON Merge Patch object or a JSON Patch array of add, replace, remove and test operations"}};
}

unsigned tickCount(const string& source) {
    unsigned ticks = 0;
    const auto end = source.data() + source.size();
    const auto parsed = std::from_chars(source.data(), end, ticks);
    if (parsed.ec != std::errc{} || parsed.ptr != end || ticks > maxTicks)
        throw std::runtime_error("Ticks must be an integer from 0 to 1000000");
    return ticks;
}

Scene patchScene(const Scene& scene, const string& source, const string& patch) {
    // Work on the canonical, fully populated document shared with the editor.
    auto document = json::parse(serializeScene(scene));
    const auto bytes = readBytes(patch, 128u << 20);
    const auto edits = json::parse(bytes);
    if (edits.is_object()) {
        document.merge_patch(edits);
    } else if (edits.is_array()) {
        for (const auto& edit : edits) {
            const auto& op = edit.at("op");
            if (op != "add" && op != "replace" && op != "remove" && op != "test")
                throw std::runtime_error("Supported operations are add, replace, remove and test");
            if (!edit.at("path").is_string() || edit.size() != (op == "remove" ? 2u : 3u) ||
                (op != "remove" && !edit.contains("value")))
                throw std::runtime_error("Each edit needs op, path and a value except for remove");
        }
        document = document.patch(edits);
    } else {
        throw std::runtime_error("Expected a merge object or an array of patch operations");
    }
    Scene result = parseScene(document.dump());
    // Newly supplied asset paths follow the input scene, even if --out points elsewhere.
    resolveAssets(result, source);
    return result;
}

json report(const Scene& s) {
    size_t responses = 0;
    for (const auto& entity : s.entities)
        responses += entity.responses.size();
    return {{"ok", true},
            {"name", s.name},
            {"entityCount", s.entities.size()},
            {"materialCount", s.materials.size()},
            {"fieldCount", s.fields.size()},
            {"actionCount", s.actions.size()},
            {"responseCount", responses},
            {"spriteClipCount", s.spriteClips.size()},
            {"lightCount",
             std::count_if(s.entities.begin(), s.entities.end(),
                           [](const Entity& e) { return e.enabled && e.light.kind != LightKind::Off; })},
            {"cameraKeys", s.keys.size()},
            {"audioClips", s.audio.size()}};
}

template <class T> T number(const string& arg, T lo, T hi, const string& option = {}) {
    T v{};
    const auto end = arg.data() + arg.size();
    auto parsed = std::from_chars(arg.data(), end, v);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !(v >= lo && v <= hi))
        throw std::runtime_error(
            (option.empty() ? "Invalid numeric parameter: " : "Invalid value for " + option + ": ") + arg);
    return v;
}

const string& optionValue(const std::vector<string>& args, size_t& i) {
    if (i + 1 == args.size() || args[i + 1].empty() || args[i + 1].starts_with("--"))
        throw std::runtime_error("Missing value for " + args[i]);
    return args[++i];
}

json castScene(const std::vector<string>& args) {
    if (args.size() < 2 || args[1].empty() || args[1].starts_with("--"))
        throw std::runtime_error("Cast requires an input scene");
    Vec3 origin{}, direction{};
    float distance = 0, radius = 0;
    QueryFilter filter;
    string only = "all";
    std::unordered_set<string> seen;
    for (size_t i = 2; i < args.size(); ++i) {
        const auto& option = args[i];
        if (!seen.insert(option).second)
            throw std::runtime_error("Repeated cast option: " + option);
        // Validate before narrowing. A tiny positive radius must never silently become a ray.
        auto scalar = [&](double lo, double hi) {
            if (i + 1 >= args.size() || args[i + 1].empty() || args[i + 1].starts_with("--"))
                throw std::runtime_error("Missing numeric component for " + option);
            const double value = number(args[++i], lo, hi, option);
            const float rounded = float(value);
            if (value != 0 && rounded == 0)
                throw std::runtime_error("Value too small for " + option);
            return rounded;
        };
        if (option == "--origin" || option == "--direction") {
            const bool position = option == "--origin";
            const double limit = position ? castExtent : castDirection;
            auto& v = position ? origin : direction;
            for (int axis = 0; axis < 3; ++axis)
                v[axis] = scalar(-limit, limit);
        } else if (option == "--distance")
            distance = scalar(0, castTravel);
        else if (option == "--radius")
            radius = scalar(0, castExtent);
        else if (option == "--category")
            filter.category = number(optionValue(args, i), 1u, allCategories, option);
        else if (option == "--mask")
            filter.mask = number(optionValue(args, i), 0u, allCategories, option);
        else if (option == "--ignore")
            filter.ignore = number(optionValue(args, i), 1u, 0x7fffffffu, option);
        else if (option == "--only") {
            only = optionValue(args, i);
            if (only != "all" && only != "solids" && only != "sensors")
                throw std::runtime_error("Use --only all, solids or sensors");
            filter.includeSolids = only != "sensors";
            filter.includeSensors = only != "solids";
        } else
            throw std::runtime_error("Unknown cast option: " + option);
    }
    for (const auto* option : {"--origin", "--direction", "--distance"})
        if (!seen.contains(option))
            throw std::runtime_error(string("Missing required cast option: ") + option);
    const auto scene = loadScene(args[1]);
    const bool planar = scene.dimension != Dimension::Space;
    if (direction.x == 0 && direction.y == 0 && (planar || direction.z == 0))
        throw std::runtime_error(planar ? "Cast requires a nonzero XY direction in 2D and 2.5D"
                                        : "Cast requires a nonzero direction");
    const auto hit = Physics{}.sphereCast(scene, origin, direction, distance, radius, filter);
    auto vector = [](Vec3 v) {
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
            throw std::runtime_error("Nonfinite cast vector");
        return json::array({v.x, v.y, v.z});
    };
    json result = {{"ok", true},
                   {"dimension", !planar                              ? "3D"
                                 : scene.dimension == Dimension::Flat ? "2D"
                                                                      : "2.5D"},
                   {"units", "m"},
                   {"query",
                    {{"origin", vector(origin)},
                     {"direction", vector(direction)},
                     {"distance", distance},
                     {"radius", radius},
                     {"category", filter.category},
                     {"mask", filter.mask},
                     {"ignore", filter.ignore ? json(filter.ignore) : json(nullptr)},
                     {"only", only}}},
                   {"hit", nullptr}};
    if (hit) {
        if (!(hit->distance >= 0 && hit->distance <= distance))
            throw std::runtime_error("Invalid cast hit distance");
        result["hit"] = {{"id", hit->id},
                         {"distance", hit->distance},
                         {"center", vector(hit->center)},
                         {"point", vector(hit->point)},
                         {"normal", vector(hit->normal)},
                         {"sensor", hit->sensor},
                         {"initialOverlap", hit->initialOverlap}};
    }
    return result;
}

json inspectModel(const std::vector<string>& args) {
    if (args.size() < 2 || args[1].empty() || args[1].starts_with("--") ||
        !hasExtension(localFile(args[1]), ".glb"))
        throw std::runtime_error("Choose a local .glb file to inspect");
    std::optional<int> clip;
    std::optional<double> time;
    for (size_t i = 2; i < args.size(); ++i) {
        const auto& option = args[i];
        const auto& value = optionValue(args, i);
        if (option == "--clip" && !clip)
            clip = number(value, 0, 4095);
        else if (option == "--time" && !time)
            time = number(value, 0., 86400.);
        else
            throw std::runtime_error("Unknown or repeated model option: " + option);
    }
    if (time && !clip)
        throw std::runtime_error("Choose --clip INDEX when using --time");

    // Run the same importer as the editor. Count shared decoded images once,
    // even if several materials or maps reference the same pixel storage.
    ModelImportInfo report;
    const Model model = loadModel(args[1], &report);
    std::unordered_set<const Image*> images;
    uint64_t vertices = 0, indices = 0, textureBytes = 0;
    for (const auto& mesh : model.meshes) {
        vertices += mesh.vertices.size();
        indices += mesh.indices.size();
        for (const auto& map : mesh.material.maps)
            if (map.image && images.insert(map.image.get()).second)
                textureBytes += map.image->rgba.size();
    }
    auto xyz = [](Vec3 p) { return json::array({p.x, p.y, p.z}); };
    const auto clips = animationClips(model);
    json result = {{"ok", true},
                   {"meshCount", model.meshes.size()},
                   {"vertices", vertices},
                   {"triangles", indices / 3},
                   {"size", xyz(model.size)},
                   {"geometryBytes", vertices * sizeof(Vertex) + indices * sizeof(uint32_t)},
                   {"textureCount", images.size()},
                   {"textureBytes", textureBytes},
                   {"rigBytes", rigBytes(model)},
                   {"unsupportedExtensions", report.unsupportedExtensions},
                   {"unlistedExtensions", report.unlistedExtensions},
                   {"skippedChannels", report.skippedChannels},
                   {"clipCount", clips.size()},
                   {"clips", json::array()}};
    for (size_t i = 0; i < clips.size(); ++i) {
        const auto counts = report.clips.at(i);
        result["clips"].push_back({{"index", i},
                                   {"name", clips[i].name},
                                   {"duration", clips[i].duration},
                                   {"channels", counts.kept},
                                   {"colorChannels", clips[i].colorChannels},
                                   {"skippedChannels", counts.skipped}});
    }
    if (clip) {
        const Animation playback{*clip, 1, 0, false};
        const double local = clipTime(model, playback, time.value_or(0));
        Pose pose;
        samplePose(model, playback, local, pose);
        auto colors = json::array();
        for (size_t i = 0; i < pose.baseColors.size(); ++i) {
            const auto& rgba = pose.baseColors[i];
            if (rgba[3] >= 0)
                colors.push_back({{"mesh", i}, {"baseColorFactor", rgba}});
        }
        result["pose"] = {{"clip", *clip},
                          {"time", local},
                          {"min", xyz(pose.min)},
                          {"max", xyz(pose.max)},
                          {"baseColors", std::move(colors)}};
    }
    return result;
}

#ifdef __linux__
struct VideoSession {
    explicit VideoSession(bool warp) {
        d3d::prepareGraphics(warp);
        if (SDL_Init(SDL_INIT_VIDEO) != 0)
            throw std::runtime_error(std::string("Cannot initialize SDL video: ") + SDL_GetError());
    }
    ~VideoSession() { SDL_Quit(); }
};
#endif

json renderReport(const Scene& s, const d3d::RenderDevice& gpu, int w, int h, int frames) {
    auto result = report(s);
    result["width"] = w;
    result["height"] = h;
    result["frames"] = frames;
    result["adapter"] = gpu.adapter;
    result["software"] = gpu.software;
#ifdef __linux__
    result["backend"] = "Vulkan (DXVK Native)";
#else
    result["backend"] = "Direct3D 11";
#endif
    return result;
}

json frameStatistics(const RenderStats& stats) {
    return {{"draws", stats.draws},
            {"exposureSamples", stats.exposureSamples},
            {"lensSamples", stats.lensSamples},
            {"exposureViews", stats.exposureViews},
            {"exposurePoses", stats.exposurePoses},
            {"exposureAnimatedBytes", stats.exposureAnimatedBytes},
            {"accumulationBytes", stats.accumulationBytes},
            {"shadowDraws", stats.shadowDraws},
            {"triangles", stats.triangles},
            {"curves",
             {{"meshes", stats.curves.meshes},
              {"clipped", stats.curves.clipped},
              {"saturated", stats.curves.saturated},
              {"minSegments", stats.curves.minSegments},
              {"maxSegments", stats.curves.maxSegments}}},
            {"visible", stats.visible},
            {"culled", stats.culled},
            {"assetBytes", stats.assetBytes},
            {"assetLoads", stats.assetLoads},
            {"mapLoads", stats.mapLoads},
            {"materialUpdates", stats.materialUpdates},
            {"posesEvaluated", stats.posesEvaluated},
            {"rigBytes", stats.rigBytes},
            {"animatedBytes", stats.animatedBytes},
            {"skyLoads", stats.skyLoads},
            {"skyBytes", stats.skyBytes},
            {"localLights", stats.localLights},
            {"culledLights", stats.culledLights},
            {"lightTileReferences", stats.lightTileReferences},
            {"lightGridBytes", stats.lightGridBytes},
            {"shadowSize", stats.shadowSize},
            {"shadowFaces", stats.shadowFaces},
            {"shadowFaceDraws", stats.shadowFaceDraws},
            {"unshadowedByBudget", stats.unshadowedByBudget},
            {"shadowAtlasBytes", stats.shadowAtlasBytes},
            {"bloomBytes", stats.bloomBytes},
            {"bloomPasses", stats.bloomPasses},
            {"targetBytes", stats.targetBytes},
            {"uploadBytes", stats.uploadBytes},
            {"internalWidth", stats.width},
            {"internalHeight", stats.height}};
}

json timingSummary(std::vector<double>& values) {
    const size_t n = values.size();
    if (!n)
        return {{"count", 0}, {"min", nullptr}, {"median", nullptr}, {"p95", nullptr}, {"max", nullptr}};
    std::sort(values.begin(), values.end());
    return {{"count", n},
            {"min", values.front()},
            {"median", (values[(n - 1) / 2] + values[n / 2]) / 2},
            {"p95", values[(95 * n - 1) / 100]},
            {"max", values.back()}};
}

const char* gpuStateName(GpuTiming state) {
    switch (state) {
    case GpuTiming::Ready:
        return "ready";
    case GpuTiming::Pending:
        return "pending";
    case GpuTiming::Disjoint:
        return "disjoint";
    case GpuTiming::Unavailable:
        return "unavailable";
    case GpuTiming::Busy:
        return "busy";
    }
    throw std::runtime_error("Invalid GPU timing state");
}

json profileScene(Scene& s, int w, int h, double time, int fps, int frames, int warmup,
                  std::optional<CameraView> view, bool warp) {
    if (float(time + double(frames - 1) / fps) > s.duration)
        throw std::runtime_error("Profile extends past the sequence duration");
#ifdef __linux__
    VideoSession video(warp);
#endif
    d3d::RenderDevice gpu(warp);
    if (gpu.adapter.empty() || gpu.software != warp)
        throw std::runtime_error(warp ? "Cannot verify a software adapter"
                                      : "Cannot verify a hardware adapter. Use --warp to profile software.");
    auto& r = gpu.renderer;
    auto draw = [&](double t) {
        s.camera = sampleCamera(s, t);
        sampleTransforms(s, t);
        r.draw(s, w, h, false);
        if (!r.warning().empty())
            throw std::runtime_error(r.warning());
    };
    struct Sample {
        double seconds;
        CameraView view;
    };
    std::vector<Sample> schedule(frames);
    for (int i = 0; i < warmup; ++i)
        draw(time);
    // With no Present between draws, the whole burst may precede the
    // first GPU completion. Reserve the query sets outside the timing loop.
    r.setProfiling(true, frames);
    for (int i = 0; i < frames; ++i) {
        const double t = std::min(time + double(i) / fps, double(s.duration));
        draw(t);
        schedule[i] = {t, activeView(s.dimension, s.camera)};
    }
    // Drain once outside all measured draws. No per-frame fence, present or codec.
    if (r.pixels().size() != size_t(w) * h * 4)
        throw std::runtime_error("Incomplete profile readback");
    const auto history = r.profile();
    if (history.size() != schedule.size())
        throw std::runtime_error("Incomplete profile history");

    auto result = renderReport(s, gpu, w, h, frames);
    result["time"] = time;
    result["fps"] = fps;
    result["warmup"] = warmup;
    result["view"] = view ? json(string(viewName(*view))) : json(nullptr);
    json states = {{"ready", 0}, {"pending", 0}, {"unavailable", 0}, {"disjoint", 0}, {"busy", 0}};
    std::vector<double> cpu, prepare, ready;
    auto timings = json::array();
    for (size_t i = 0; i < history.size(); ++i) {
        const auto& row = history[i];
        if (row.serial != i + 1 || !std::isfinite(row.cpuMs) || !std::isfinite(row.prepareMs) ||
            row.prepareMs < 0 || row.prepareMs > row.cpuMs)
            throw std::runtime_error("Invalid CPU profile interval");
        cpu.push_back(row.cpuMs);
        prepare.push_back(row.prepareMs);
        const auto state = gpuStateName(row.gpu);
        states[state] = states.at(state).get<int>() + 1;
        json gpuMs = nullptr;
        if (row.gpu == GpuTiming::Ready) {
            if (!std::isfinite(row.gpuMs) || row.gpuMs < 0)
                throw std::runtime_error("Invalid GPU profile interval");
            ready.push_back(row.gpuMs);
            gpuMs = row.gpuMs;
        }
        auto stats = frameStatistics(row.stats);
        stats["instances"] = row.stats.instances;
        stats["shadowInstances"] = row.stats.shadowInstances;
        stats["poseScratchBytes"] = row.stats.poseScratchBytes;
        timings.push_back({{"serial", row.serial},
                           {"time", schedule[i].seconds},
                           {"view", string(viewName(schedule[i].view))},
                           {"cpuMs", row.cpuMs},
                           {"prepareMs", row.prepareMs},
                           {"gpuState", state},
                           {"gpuMs", gpuMs},
                           {"stats", std::move(stats)}});
    }
    result["timings"] = std::move(timings);
    result["gpuStates"] = std::move(states);
    result["summary"] = {{"cpuMs", timingSummary(cpu)},
                         {"prepareMs", timingSummary(prepare)},
                         {"gpuMs", timingSummary(ready)}};
    return result;
}

json renderCommand(const std::vector<string>& args) {
    const bool movie = args[0] == "movie";
    const bool profile = args[0] == "profile";
    if (args.size() < (profile ? 2u : 4u) || args[1].empty() || args[1].starts_with("--"))
        throw std::runtime_error(profile ? "Profile requires an input scene"
                                         : "An input scene and a new --out file are required");
    auto s = loadScene(args[1]);
    std::optional<int> width, height, rate, samples, lensSamples, measured, warmup;
    std::optional<double> timestamp, degrees;
    std::optional<CameraView> view;
    bool warp = false;
    string output;
    for (size_t i = 2; i < args.size(); ++i) {
        const auto& option = args[i];
        if (option == "--warp") {
            if (warp)
                throw std::runtime_error(profile ? "Repeated profile option: --warp"
                                                 : "Repeated export option: --warp");
            warp = true;
            continue;
        }
        const auto& value = optionValue(args, i);
        if (option == "--width" && !width)
            width = number(value, 1, 8192);
        else if (option == "--height" && !height)
            height = number(value, 1, 8192);
        else if (option == "--fps" && !rate)
            rate = number(value, 1, 240);
        else if (profile && option == "--frames" && !measured)
            measured = number(value, 1, profileCapacity);
        else if (profile && option == "--warmup" && !warmup)
            warmup = number(value, 0, profileCapacity);
        else if (!profile && option == "--samples" && !samples)
            samples = number(value, 1, 32);
        else if (!profile && option == "--lens-samples" && !lensSamples)
            lensSamples = number(value, minLensSamples, maxLensSamples);
        else if (!profile && option == "--shutter" && !degrees)
            degrees = number(value, 0., 360.);
        else if (!movie && option == "--time" && !timestamp) {
            const double time = number(value, 0.0, 3600.0);
            if (float(time) > s.duration)
                throw std::runtime_error("Time exceeds the sequence duration");
            timestamp = std::min(time, double(s.duration));
        } else if (option == "--view" && !view)
            view = parseView(value);
        else if (!profile && option == "--out" && output.empty())
            output = value;
        else if (profile)
            throw std::runtime_error("Unsupported or repeated profile option: " + option);
        else
            throw std::runtime_error("Unsupported or repeated export option: " + option);
    }
    if (!profile && output.empty())
        throw std::runtime_error("An input scene and a new --out file are required");
    if (!profile && !movie && rate && !samples && !degrees)
        throw std::runtime_error("For a still, use --fps with --samples or --shutter");
    // Override every camera key before sampling. Preserve the original
    // projection changes as cuts, including those between movie frames.
    if (view)
        overrideView(s, *view);
    const int w = width.value_or(1280), h = height.value_or(720), fps = rate.value_or(24);
    double time = timestamp.value_or(0.);
    if (w * h > 16777216)
        throw std::runtime_error(profile ? "Profile exceeds 16 megapixels" : "Export exceeds 16 megapixels");
    if (profile)
        return profileScene(s, w, h, time, fps, measured.value_or(1), warmup.value_or(0), view, warp);
    const Shutter shutter{samples.value_or(Shutter{}.samples), degrees.value_or(Shutter{}.degrees),
                          lensSamples.value_or(Shutter{}.lensSamples)};
    const ShutterPlan plan(s, fps, shutter);
    auto dest = localFile(output);
    if (fs::exists(dest))
        throw std::runtime_error("Output already exists");
    if (!hasExtension(dest, movie ? ".mp4" : ".png"))
        throw std::runtime_error(movie ? "Use .mp4 for movies" : "Use .png for frames");
    auto start = std::chrono::steady_clock::now();
#ifdef __linux__
    VideoSession video(warp);
#endif
    d3d::RenderDevice gpu(warp);
    auto& r = gpu.renderer;
    int frames = movie ? int(std::ceil(s.duration * fps)) : 1;
    std::unique_ptr<Media> media;
    std::unique_ptr<MovieWriter> writer;
    if (movie) {
        media = std::make_unique<Media>();
        writer = std::make_unique<MovieWriter>(output, w, h, fps, s.audio);
    }
    uint64_t sampleFrames = 0, renderedViews = 0;
    RenderStats stats{};
    for (int i = 0; i < frames; ++i) {
        if (movie)
            time = double(i) / fps;
        const auto exposure = plan.at(time);
        r.drawExposure(s, w, h, exposure);
        if (!r.warning().empty())
            throw std::runtime_error(r.warning());
        stats = r.stats();
        sampleFrames += exposure.count;
        renderedViews += stats.exposureViews;
        if (movie)
            writer->add(r.pixels());
        else
            savePNG({w, h, r.pixels()}, output);
    }
    if (writer)
        writer->finish(false);
    auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    auto result = renderReport(s, gpu, w, h, frames);
    result["output"] = utf8(dest.native());
    result["bytes"] = fs::file_size(dest);
    result["samples"] = shutter.samples;
    result["lensSamples"] = shutter.lensSamples;
    result["shutter"] = shutter.degrees;
    result["sampleFrames"] = sampleFrames;
    result["renderedViews"] = renderedViews;
    result["elapsedSeconds"] = elapsed;
    if (movie || samples || degrees)
        result["fps"] = fps;
    if (!movie)
        result["time"] = time;
    result["lastFrame"] = frameStatistics(stats);
    return result;
}

json exportProject(const std::vector<string>& args) {
    string output, mode;
    if (args.size() < 4 || args[1].empty() || args[1].starts_with("--"))
        throw std::runtime_error("Package requires a scene and --out new-folder");
    for (size_t i = 2; i < args.size(); i += 2) {
        const auto& option = args[i];
        if (i + 1 == args.size() || args[i + 1].empty() || args[i + 1].starts_with("--"))
            throw std::runtime_error("Missing value for " + option);
        if (option == "--out" && output.empty())
            output = args[i + 1];
        else if (option == "--mode" && mode.empty())
            mode = args[i + 1];
        else
            throw std::runtime_error("Unknown or repeated package option: " + option);
    }
    if (output.empty())
        throw std::runtime_error("Package requires --out new-folder");
    if (mode.empty())
        mode = "simulation";
    if (mode != "simulation" && mode != "sequence")
        throw std::runtime_error("Choose simulation or sequence for --mode");
    const auto target = utf8(localFile(output).native());
    const auto result =
        packageProject(loadScene(args[1]), installedPlayerPath(), target,
                       mode == "sequence" ? PlaybackMode::Sequence : PlaybackMode::Simulation);
    return {{"ok", true},
            {"output", target},
            {"mode", mode},
            {"bytes", result.bytes},
            {"assetBytes", result.assetBytes},
            {"assets", result.assets},
            {"references", result.references}};
}

json run(std::vector<string> args) {
    if (args.empty() || args[0] == "--help" || args[0] == "-h")
        return {{"ok", true}, {"usage", usage()}};
    const auto command = args.front();
    if (command == "cast")
        return castScene(args);
    if (command == "inspect-model")
        return inspectModel(args);
    if (command == "package")
        return exportProject(args);
    if (command == "render" || command == "movie" || command == "profile")
        return renderCommand(args);
    string output, traceFile;
    std::optional<CameraView> view;
    if (command == "new") {
        const size_t first = args.size() > 1 && !args[1].starts_with("--") ? 2 : 1;
        for (size_t i = first; i < args.size(); ++i) {
            const auto& option = args[i];
            const auto& value = optionValue(args, i);
            if (option == "--out" && output.empty())
                output = value;
            else if (option == "--view" && !view)
                view = parseView(value);
            else
                throw std::runtime_error("Unknown or repeated new option: " + option);
        }
        args.resize(first);
    } else if (command == "step" && args.size() > 3) {
        for (size_t i = 3; i < args.size(); i += 2) {
            const auto& option = args[i];
            if (i + 1 == args.size() || args[i + 1].empty() || args[i + 1].starts_with("--"))
                throw std::runtime_error("Missing path for " + option);
            if (option == "--input" && traceFile.empty())
                traceFile = args[i + 1];
            else if (option == "--out" && output.empty())
                output = args[i + 1];
            else
                throw std::runtime_error("Unknown or repeated step option: " + option);
        }
        args.resize(3);
    } else if (args.size() >= 3 && args[args.size() - 2] == "--out") {
        output = args.back();
        args.resize(args.size() - 2);
        if (output.empty() || (command != "step" && command != "patch"))
            throw std::runtime_error("Use --out new-file only with new, patch or step");
    }
    if (command == "schema" && args.size() == 1)
        return schema();
    if ((command == "validate" || command == "inspect") && args.size() == 2) {
        const Scene s = loadScene(args[1]);
        auto result = report(s);
        if (command == "inspect")
            result["scene"] = json::parse(serializeScene(s));
        return result;
    }

    Scene s;
    Runtime runtime;
    unsigned ticks = 0;
    InputTrace trace;
    if (command == "new" && args.size() <= 2) {
        if (args.size() == 2) {
            if (args[1] == "2D")
                s.dimension = Dimension::Flat;
            else if (args[1] == "2.5D")
                s.dimension = Dimension::Layered;
            else if (args[1] != "3D")
                throw std::runtime_error("Choose 2D, 2.5D or 3D");
        }
        s.camera = defaultCamera(s.dimension);
        if (view)
            overrideView(s, *view);
    } else if (command == "patch" && args.size() == 3) {
        s = patchScene(loadScene(args[1]), args[1], args[2]);
    } else if (command == "step" && args.size() == 3) {
        ticks = tickCount(args[2]);
        s = loadScene(args[1]);
        if (!traceFile.empty())
            trace = InputTrace::load(s, traceFile, ticks);
        for (unsigned i = 0; i < ticks; ++i) {
            trace.apply(runtime.input, i);
            runtime.step(s);
        }
    } else {
        throw std::runtime_error("Unknown command or argument count. Run meridian-cli --help");
    }

    if (output.empty())
        return json::parse(serializeScene(s));
    saveScene(s, output, false);
    auto result = report(s);
    result["output"] = output;
    if (command == "step") {
        const auto& physics = runtime.physics;
        const auto& totals = runtime.physicsTotals();
        result["inputEvents"] = trace.size();
        result["ticks"] = ticks;
        result["seconds"] = double(ticks) / s.physics.hz;
        result["limits"] = {{"substepTicks", totals.substepTicks},
                            {"sweepTicks", totals.sweepTicks},
                            {"spinTicks", totals.spinTicks},
                            {"angularSweepTicks", totals.angularSweepTicks},
                            {"angularSweeps", totals.angularSweeps},
                            {"firstTick", totals.firstTick ? json(totals.firstTick) : json(nullptr)}};
        result["fieldTotals"] = {{"bodies", totals.fieldBodies},
                                 {"contributions", totals.fieldContributions},
                                 {"limited", totals.fieldLimited},
                                 {"aggregateLimits", totals.fieldAggregateLimits},
                                 {"firstLimitTick", totals.firstFieldLimitTick
                                                        ? json(totals.firstFieldLimitTick)
                                                        : json(nullptr)}};
        const auto& stats = physics.stats;
        result["lastTick"] = {{"substeps", stats.substeps},
                              {"sweepEvents", stats.sweepEvents},
                              {"angularSweeps", stats.angularSweeps},
                              {"angularSweepLimit", stats.angularSweepLimit},
                              {"substepLimit", stats.substepLimit},
                              {"sweepLimit", stats.sweepLimit},
                              {"spinLimit", stats.spinLimit},
                              {"fields",
                               {{"bodies", stats.fields.bodies},
                                {"contributions", stats.fields.contributions},
                                {"limited", stats.fields.limited},
                                {"aggregateLimits", stats.fields.aggregateLimits}}}};
        auto& contacts = result["contacts"] = json::array();
        for (const auto& c : physics.contacts) {
            contacts.push_back({{"a", c.a},
                                {"b", c.b},
                                {"point", {c.point.x, c.point.y, c.point.z}},
                                {"pointCount", c.pointCount},
                                {"sensor", c.sensor},
                                {"normalImpulse", c.normalImpulse},
                                {"depth", c.depth},
                                {"normal", {c.normal.x, c.normal.y, c.normal.z}}});
        }
    }
    return result;
}
} // namespace

static bool sendJSON(bool error, const std::string& message) {
#ifdef __linux__
    FILE* stream = error ? stderr : stdout;
    return std::fwrite(message.data(), 1, message.size(), stream) == message.size() && !std::fflush(stream);
#else
    HANDLE handle = GetStdHandle(error ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE);
    for (size_t pos = 0; pos < message.size();) {
        DWORD n = 0;
        if (!WriteFile(handle, message.data() + pos, DWORD(std::min<size_t>(32768, message.size() - pos)), &n,
                       nullptr) ||
            !n)
            return false;
        pos += n;
    }
    return true;
#endif
}

#ifdef __linux__
int meridianCommand(int argc, char** argv) {
#else
int meridianCommand(int argc, wchar_t** argv) {
#endif
    try {
        std::vector<std::string> args;
        for (int i = 1; i < argc; ++i)
            args.push_back(meridian::utf8(argv[i]));
        // Escape non-ASCII even when the caller uses a legacy Windows console code page.
        const int indent = !args.empty() && args.front() == "profile" ? -1 : 2;
        return sendJSON(false, run(std::move(args)).dump(indent, ' ', true) + "\n") ? 0 : 1;
    } catch (const std::exception& e) {
        const json error = {{"ok", false}, {"error", e.what()}};
        sendJSON(true, error.dump(-1, ' ', true, json::error_handler_t::replace) + "\n");
        return 1;
    }
}
