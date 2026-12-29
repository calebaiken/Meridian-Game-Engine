#include "rig-fixtures.hpp"
#include "engine/renderer.hpp"
#include "engine/runtime.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <iomanip>
#include <numbers>

using namespace meridian;
using namespace rigchecks;
using Microsoft::WRL::ComPtr;

namespace {
// The GLB writer, base skin and assertion helpers are shared with the builder tests.
// The expected values below come from scalar calculations or equivalent draws.
void reflectedParent(Temp& files) {
    Builder b;
    b.doc["nodes"][0]["translation"] = {1, 1, 1};
    b.doc["nodes"].push_back({{"children", {0}}, {"translation", {4, -6, 10}}, {"scale", {-2, 3, 4}}});
    b.doc["scenes"][0]["nodes"] = {1};
    constexpr float a = .7071067812f;
    b.track("Reflected parent", 0, "rotation", {0, 4}, {0, 0, 0, 1, 0, -a, 0, -a});
    b.track("", 0, "scale", {0, 4}, {1, 1, 1, 2, 1, 1}, "LINEAR", 0);
    b.track("", 0, "translation", {0, 4}, {1, 1, 1, 1, 1, 2}, "LINEAR", 0);
    const auto model = files.load(b);
    expect(model.meshes.at(0).indices == std::vector<uint32_t>{0, 1, 2}, "Double reflection winding");
    close(model.size.x, 4, "Rest X");
    close(model.size.y, 6, "Rest Y");
    Pose pose;
    // Test rotation about file Y, reflection of X by the parent and engine Z conversion.
    // Undo the fixed normalization to compare positions, tangents and normals in metres.
    for (double u : {.75, .25, 1., 0., .5}) {
        samplePose(model, {0, 1, 0, false}, 4 * u, pose);
        const double t = std::numbers::pi * u / 2, c = std::cos(t), s = std::sin(t);
        const auto& vertex = pose.vertices.at(0).at(1);
        close(vertex.position.x * model.size.x, 2 - 4 * (1 + u) * c, "Reflected X");
        close(vertex.position.y * model.size.y, -3, "Reflected Y");
        close(vertex.position.z * model.size.z, -4 * u + 8 * (1 + u) * s, "Reflected Z");
        close(pose.min.z * model.size.z, -4 * u, "Deformed minimum Z");
        close(pose.max.z * model.size.z, -4 * u + 8 * (1 + u) * s, "Deformed maximum Z");
        close(vertex.handedness, 1, "Double reflection tangent sign");
        double nx = vertex.normal.x / model.size.x, nz = vertex.normal.z / model.size.z;
        double tx = vertex.tangent.x * model.size.x, tz = vertex.tangent.z * model.size.z;
        const double length = std::hypot(c, 2 * s);
        close(nx / std::hypot(nx, nz), -2 * s / length, "Inverse transpose X");
        close(nz / std::hypot(nx, nz), -c / length, "Inverse transpose Z");
        close(tx / std::hypot(tx, tz), -c / length, "Tangent X");
        close(tz / std::hypot(tx, tz), 2 * s / length, "Tangent Z");
    }
}

void rotatingSkin(Temp& files) {
    Builder b;
    b.doc["nodes"][0]["skin"] = 0;
    b.doc["nodes"].push_back({{"translation", {1, 0, 0}}, {"children", {2}}});
    b.doc["nodes"].push_back({{"translation", {1, 0, 0}}});
    b.doc["scenes"][0]["nodes"] = {0, 1};
    auto ibm = b.floats(
        {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -1, 0, 0, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -2, 0, 0, 1},
        16);
    b.doc["skins"] = Json::array({{{"joints", {1, 2}}, {"inverseBindMatrices", ibm}}});
    auto attr = [&](const char* key, uint16_t x, uint16_t y, bool norm) {
        uint16_t data[] = {x, y, 0, 0, x, y, 0, 0, x, y, 0, 0};
        auto& accessors = b.doc["accessors"];
        b.prim()["attributes"][key] = accessors.size();
        accessors.push_back({{"bufferView", b.view(data, sizeof(data))},
                             {"count", 3},
                             {"componentType", 5123},
                             {"type", "VEC4"},
                             {"normalized", norm}});
    };
    attr("JOINTS_0", 0, 1, false);
    attr("WEIGHTS_0", 32767, 32768, true);
    b.prim()["targets"] = Json::array({{{"POSITION", b.sparse(2, {.5f, 0, 1})}}});
    constexpr float a = .7071067812f;
    b.track("Counter rotation", 1, "rotation", {0, 4}, {0, 0, 0, 1, 0, 0, a, a});
    b.track("", 2, "rotation", {0, 4}, {0, 0, 0, 1, 0, 0, -a, a}, "LINEAR", 0);
    b.track("", 0, "weights", {0, 4}, {0, 1}, "LINEAR", 0);
    const auto model = files.load(b);
    Pose pose;
    constexpr double w = 32768. / 65535;
    for (double u : {1., .125, .5, 0., .875}) {
        samplePose(model, {0, 1, 0, false}, 4 * u, pose);
        const auto& v = pose.vertices.at(0).at(2);
        // The child cancels its parent's rotation but its joint origin travels on a circle.
        const double t = std::numbers::pi * u / 2, c = std::cos(t), s = std::sin(t), x = .5 * u;
        const double px = (x - 1) * c - 2 * s, py = (x - 1) * s + 2 * c;
        const double qx = c + x - 2, qy = s + 2;
        close(2 * v.position.x, (1 - w) * px + w * qx, "Blended X");
        close(2 * v.position.y + 1, (1 - w) * py + w * qy, "Blended Y");
        close(v.position.z * model.size.z, -u, "Morphed Z");
        close(v.normal.z, -1, "Skinned normal");
        close(v.handedness, -1, "Skinned tangent sign");
    }
}

void clipLabels(Temp& files) {
    Builder b;
    const std::string label = R"(Pivot "A" \ B)";
    b.track(label, 0, "scale", {0}, {1, 1, 1});
    const auto file = files.write(b);
    auto model = loadModel(file);
    auto labels = animationClips(file);
    expect(labels.at(0).name == label && animationClips(model)[0].name == label,
           "Clip label contains JSON escape syntax");
    close(clipTime(model, {0, -2, 2, true}, 11.), 0, "Zero-duration clip");
}

void optionalChannels(Temp& files) {
    Builder b;
    b.doc["extensionsUsed"] = {"KHR_animation_pointer"};
    b.doc["materials"] =
        Json::array({{{"pbrMetallicRoughness", {{"metallicFactor", .25}, {"roughnessFactor", .5}}}}});
    b.prim()["material"] = 0;
    auto pointer = [&](int clip, int channel, const char* property) {
        const std::string path = std::string("/materials/0/pbrMetallicRoughness/") + property;
        b.doc["animations"][clip]["channels"][channel]["target"] = {
            {"path", "pointer"}, {"extensions", {{"KHR_animation_pointer", {{"pointer", path}}}}}};
    };
    // Write scalar tracks, then replace the entire target including the node.
    b.track("Material only", 0, "weights", {0, 5}, {.25f, .5f});
    pointer(0, 0, "metallicFactor");
    b.track("Mixed", 0, "weights", {0, 5}, {.25f, .5f});
    pointer(1, 0, "metallicFactor");
    b.track("", 0, "translation", {0, 2}, {0, 0, 0, 2, 0, 0}, "LINEAR", 1);
    b.track("", 0, "weights", {0, 4}, {.5f, .75f}, "LINEAR", 1);
    pointer(1, 2, "roughnessFactor");
    auto path = files.write(b);
    const auto model = loadModel(path);
    auto inspect = [](const auto& clips) {
        expect(clips.size() == 2 && clips[0].name == "Material only" && clips[1].name == "Mixed",
               "Optional channels shifted clip indices");
        close(clips[0].duration, 0, "Extension-only clip kept a discarded track duration");
        close(clips[1].duration, 2, "Unsupported material track extended translation");
    };
    inspect(animationClips(path));
    inspect(animationClips(model));
    Pose pose;
    samplePose(model, {0}, 1, pose);
    close(pose.vertices.at(0).at(0).position.x, -.5, "Extension-only clip moved the bind pose");
    for (double time : {1., 2., 2.5}) {
        samplePose(model, {1}, time, pose);
        close(pose.vertices.at(0).at(0).position.x, (std::fmod(time, 2.) - 1) / 2,
              "Core translation lost its phase between optional channels");
    }
    b.doc["extensionsRequired"] = b.doc["extensionsUsed"];
    path = files.write(b);
    reject([&] { animationClips(path); }, "Metadata accepted a required material animation");
    reject([&] { loadModel(path); }, "Importer accepted a required material animation");
}

void compressedSkinTrack(Temp& files) {
    auto b = skin();
    int output = b.doc["animations"][0]["samplers"][0]["output"].get<int>();
    int view = b.doc["accessors"][output]["bufferView"].get<int>();
    const auto offset = b.data.size();
    // This opaque alternative cannot animate the joints. Only the uncompressed core output can.
    const uint8_t opaque[] = {1, 2, 3, 4};
    b.view(opaque, sizeof(opaque));
    b.doc["extensionsUsed"] = {"EXT_meshopt_compression"};
    b.doc["bufferViews"][view]["extensions"]["EXT_meshopt_compression"] = {
        {"buffer", 0},      {"byteOffset", offset}, {"byteLength", 4},
        {"byteStride", 12}, {"count", 2},           {"mode", "ATTRIBUTES"}};
    auto path = files.write(b);
    const auto model = loadModel(path);
    close(animationClips(path).at(0).duration, 1, "Core skin track lost its duration");
    Pose pose;
    for (double time : {.25, 1., .75, 0.}) {
        samplePose(model, {0, 1, 0, false}, time, pose);
        const auto& vertices = pose.vertices.at(0);
        close(vertices.at(0).position.y, -.5, "Root vertex followed child");
        close(vertices.at(1).position.y, time - .5, "Child track fallback");
        close(vertices.at(2).position.y, .5 + 191. * time / 255., "Secondary weight group fallback");
    }
    b.doc["extensionsRequired"] = b.doc["extensionsUsed"];
    path = files.write(b);
    reject([&] { animationClips(path); }, "Metadata accepted a required compressed skin track");
    reject([&] { loadModel(path); }, "Importer accepted a required compressed skin track");
}

void sparseCurve(Temp& files) {
    Builder b;
    const float base[] = {9, 7, 7, 7, 9, 0, 1, 0, 9, 7, 7, 7};
    const uint8_t indices[] = {42, 0, 2};
    const float values[] = {42, 1, 0, 0, 0, 0, 2};
    auto view = b.view(base, sizeof(base));
    b.doc["bufferViews"][view]["byteStride"] = 16;
    auto i = b.view(indices, sizeof(indices)), v = b.view(values, sizeof(values));
    auto& accessors = b.doc["accessors"];
    const auto target = accessors.size();
    Json patch = {{"count", 2},
                  {"indices", {{"componentType", 5121}, {"bufferView", i}, {"byteOffset", 1}}},
                  {"values", {{"bufferView", v}, {"byteOffset", 4}}}};
    accessors.push_back({{"bufferView", view},
                         {"byteOffset", 4},
                         {"count", 3},
                         {"type", "VEC3"},
                         {"componentType", 5126},
                         {"min", {0, 0, 0}},
                         {"max", {1, 1, 2}},
                         {"sparse", patch}});
    b.prim()["targets"] = Json::array({{{"POSITION", target}}});
    // Cubic Hermite must reproduce this polynomial on both unequal intervals.
    // f(t) = ((t - 1) / 6)^3, with f'(3) = 1/18 and f'(7) = 1/2.
    b.track("Cubic", 0, "weights", {1, 3, 7}, {0, 0, 0, 1.f / 18, 1.f / 27, 1.f / 18, .5f, 1, 0},
            "CUBICSPLINE");
    const auto model = files.load(b);
    Pose pose;
    for (double t : {0., 1., 1.5, 3., 6.25, 7., 8., 4.25}) {
        samplePose(model, {0, 1, 0, false}, t, pose);
        double u = (std::clamp(t, 1., 7.) - 1) / 6, weight = u * u * u;
        const auto& vertices = pose.vertices.at(0);
        close(2 * vertices[0].position.x + 1, weight, "First sparse patch");
        close(2 * vertices[1].position.y + 1, weight, "Interleaved base attribute");
        close(vertices[2].position.z * model.size.z, -2 * weight, "Tightly packed second patch");
    }
}

void tickBoundary(Temp& files) {
    Builder b;
    b.track("Jump", 0, "translation", {0, 1}, {0, 0, 0, 2, 0, 0}, "STEP");
    auto model = files.load(b);
    Scene s;
    s.physics.hz = 120;
    Runtime runtime;
    for (int tick = 0; tick < 29 * 120; ++tick)
        runtime.step(s);
    expect(runtime.ticks() == 3480, "Unexpected tick count");
    Pose pose;
    samplePose(model, {0}, s.sampleTime, pose);
    std::cout << std::setprecision(17) << "  tick 3480 at " << s.sampleTime << " s, phase "
              << clipTime(model, {0}, s.sampleTime) << '\n';
    close(pose.vertices[0][0].position.x, -.5, "Looping STEP reached its excluded end key");
    samplePose(model, {0, 1, 0, false}, s.sampleTime, pose);
    close(pose.vertices[0][0].position.x, .5, "Non-looping STEP lost its end key");
}

void subsecondLoop(Temp& files) {
    Builder b;
    b.track("Short jump", 0, "translation", {0, .1f}, {0, 0, 0, 2, 0, 0}, "STEP");
    const auto model = files.load(b);
    Pose pose;
    // 1/10 in double precision rounds up when converted to a float timestamp.
    // A looping clip cannot ever expose a STEP key at its exclusive endpoint.
    samplePose(model, {0}, .1, pose);
    close(pose.vertices[0][0].position.x, -.5, "Short looping clip reached its excluded end key");
    samplePose(model, {0, 1, 0, false}, .1f, pose);
    close(pose.vertices[0][0].position.x, .5, "Short non-looping clip lost its end key");
}

template <class Signed> void signedWeights(Temp& files, bool sparse) {
    Builder b;
    const int target = b.sparse(0, {1, 0, 0});
    b.prim()["targets"] = Json::array({{{"POSITION", target}}});
    b.track("Signed", 0, "weights", {0, 1}, {0, -1});
    auto& output = b.doc["accessors"][b.doc["animations"][0]["samplers"][0]["output"].get<int>()];
    const Signed keys[] = {0, std::numeric_limits<Signed>::min()};
    output["componentType"] = sizeof(Signed) == 1 ? 5120 : 5122;
    output["normalized"] = true;
    if (sparse) {
        const uint8_t index = 1;
        output.erase("bufferView");
        output["sparse"] = {{"count", 1},
                            {"indices", {{"bufferView", b.view(&index, 1)}, {"componentType", 5121}}},
                            {"values", {{"bufferView", b.view(&keys[1], sizeof(Signed))}}}};
    } else
        output["bufferView"] = b.view(keys, sizeof(keys));
    auto model = files.load(b);
    Pose pose;
    // Both minima decode to exactly -1 per glTF 2.0 section 3.11.
    for (double time : {1., .25, .5, 0.}) {
        samplePose(model, {0, 1, 0, false}, time, pose);
        close(pose.vertices[0][0].position.x, (-1 - time) / 2, "Signed normalized morph position", 1e-6);
    }
}

Entity triangle(std::string path) {
    Entity e;
    e.id = 11;
    e.path = std::move(path);
    e.shape = Shape::Model;
    e.size = {2, 2, .001f};
    e.animation = {0, 1, 0, false};
    return e;
}

constexpr int side = 128;
void draw(Renderer& r, const Scene& s) {
    r.draw(s, side, side, false);
    if (!r.warning().empty())
        throw std::runtime_error(r.warning());
}

void phaseCache(Renderer& r, Temp& files) {
    Builder b;
    b.track("Horizontal", 0, "translation", {0, 2}, {0, 0, 0, 16, 0, 0});
    Scene scene;
    scene.dimension = Dimension::Flat;
    scene.style = Style::Clean;
    scene.environment.shadows = false;
    scene.camera = defaultCamera(scene.dimension);
    scene.camera.span = 8;
    auto e = triangle(files.write(b));
    e.animation.loop = true;
    scene.entities = {e};
    sampleTransforms(scene, 1);
    draw(r, scene);
    expect(r.stats().culled == 1 && r.stats().animatedBytes == 0, "Culled phase uploaded vertices");
    auto& first = scene.entities.emplace_back(e);
    first.position.x = -8;
    first.id = 12;
    auto& second = scene.entities.emplace_back(e);
    second.position.x = -6;
    second.animation = {0, -1, 4, true};
    second.id = 13;
    draw(r, scene);
    auto cached = r.stats();
    expect(cached.visible == 2 && cached.culled == 1, "Animated culling mixed per-instance bounds");
    expect(cached.posesEvaluated <= 1 && cached.animatedBytes > 0, "Equivalent phases decoded twice");
    expect(r.pick(scene, .4375f, .5625f) == 12 && r.pick(scene, .6875f, .5625f) == 13,
           "Visible instances linked to the wrong phase");
    draw(r, scene);
    expect(!r.stats().posesEvaluated && !r.stats().animatedBytes, "Stationary phase was re-uploaded");
    // Shift only one instance by -2 m through a different offset on the same file.
    scene.entities[1].animation.offset = -.25f;
    draw(r, scene);
    expect(r.stats().animatedBytes == cached.animatedBytes, "Unexpected uploads for one new phase");
    expect(r.pick(scene, .1875f, .5625f) == 12 && r.pick(scene, .6875f, .5625f) == 13,
           "New phase overwrote another visible phase");
    scene.entities[1].animation.offset = 0;
    draw(r, scene);
    expect(r.stats().assetBytes == cached.assetBytes, "Retained stale phase buffer");
}

void transparency(Renderer& r, Temp& files) {
    Builder b;
    b.doc["materials"] = Json::array({{{"alphaMode", "BLEND"},
                                       {"doubleSided", true},
                                       {"pbrMetallicRoughness", {{"baseColorFactor", {1, 1, 1, .5}}}}}});
    b.prim()["material"] = 0;
    b.track("Cross", 0, "translation", {0, 1}, {0, 0, 0, 0, 0, 2});
    auto red = triangle(files.write(b));
    red.position.z = 1;
    red.color = {1, 0, 0};
    auto green = red;
    green.animation = {};
    green.id = 12;
    green.position.z = 0;
    green.color = {0, 1, 0};
    Scene scene;
    scene.style = Style::Clean;
    scene.camera.position = {0, 0, -5};
    scene.environment.shadows = false;
    scene.entities = {red, green};
    sampleTransforms(scene, 1);
    draw(r, scene);
    const auto animated = r.pixels();
    // File +Z maps to engine -Z. Red travels from z=+1 to z=-1 through green.
    scene.entities[0].position.z = -1;
    scene.entities[0].animation = {};
    draw(r, scene);
    const auto moved = r.pixels();
    const auto k = 4 * (side * 75 + 53);
    std::cout << "  green behind red, animated " << int(animated[k + 1]) << ", static " << int(moved[k + 1])
              << '\n';
    expect(r.pick(scene, 53.5f / side, 75.5f / side) == red.id, "Reference probe missed the front layer");
    close(animated[k + 1], moved[k + 1], "Blended layer order after Z motion", 2);
}

void lostLink(Renderer& r, Temp& files) {
    Scene s;
    s.environment.shadows = false;
    auto e = triangle(utf8((files.folder / "missing.glb").wstring()));
    e.position.x = 500;
    s.entities = {e};
    r.draw(s, side, side, false);
    expect(r.stats().culled == 1, "Missing model should be outside bind frustum");
    expect(!r.warning().empty(), "Missing animated model outside bind frustum did not warn");
}

void primedSkin(Renderer& r, Temp& files) {
    // Keep this path absent. Any disk read will fail, including after an
    // explicit invalidation. The decoded model goes out of scope before draw.
    const auto path = utf8((files.folder / "primed.glb").wstring());
    Scene scene;
    scene.dimension = Dimension::Flat;
    scene.style = Style::Clean;
    scene.environment.shadows = false;
    scene.camera = defaultCamera(scene.dimension);
    scene.camera.span = 8;
    scene.entities = {triangle(path)};
    sampleTransforms(scene, 1);
    r.draw(scene, side, side, false);
    expect(!r.warning().empty(), "Missing linked file failed to populate the error cache");
    r.primeModel(path, files.load(skin(false)));
    draw(r, scene);
    expect(!r.stats().assetLoads && r.stats().rigBytes && r.stats().animatedBytes,
           "Primed skin lost its rig or reloaded the file");
    // At x = 0.25 m the undeformed triangle spans y in [-1, -0.25].
    // Raising the child joint moves its lower edge to +0.25.
    auto upper = [&] { return r.pick(scene, .53125f, .425f); };
    auto lower = [&] { return r.pick(scene, .53125f, .5625f); };
    expect(upper() == 11 && !lower(), "Primed pose silhouette");
    const auto first = r.pixels();
    reject([&] { r.primeModel(path, Model{}); }, "Empty replacement accepted");
    draw(r, scene);
    expect(r.pixels() == first && !r.stats().assetLoads && !r.stats().animatedBytes,
           "Failed priming discarded the previous pose");
    Builder hold;
    hold.track("Hold", 0, "translation", {0, 1}, {0, 0, 0, 0, 0, 0});
    r.primeModel(path, files.load(hold));
    draw(r, scene);
    expect(!upper() && lower() == 11 && !r.stats().assetLoads, "New model reused the previous animated pose");
    r.reloadAsset(path);
    r.draw(scene, side, side, false);
    expect(!r.warning().empty() && r.stats().assetLoads == 1, "Targeted reload retained a primed model");
}
} // namespace

int main() {
    int failed = 0;
    auto run = [&](const char* label, auto test) {
        try {
            test();
            std::cout << "PASS " << label << '\n';
        } catch (const std::exception& e) {
            std::cout << "FAIL " << label << " | " << e.what() << '\n';
            ++failed;
        }
    };
    Temp files;
    run("Reflected parent", [&] { reflectedParent(files); });
    run("Rotating skin", [&] { rotatingSkin(files); });
    run("Clip labels", [&] { clipLabels(files); });
    run("Optional channel order and duration", [&] { optionalChannels(files); });
    run("Compressed skin track fallback", [&] { compressedSkinTrack(files); });
    run("Strided sparse cubic", [&] { sparseCurve(files); });
    run("Fixed tick wrap", [&] { tickBoundary(files); });
    run("Short loop", [&] { subsecondLoop(files); });
    run("Signed byte keys", [&] { signedWeights<int8_t>(files, false); });
    run("Sparse signed short keys", [&] { signedWeights<int16_t>(files, true); });
    run("WARP device and renderer", [&] {
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                     &device, nullptr, &context)))
            throw std::runtime_error("D3D11 WARP unavailable");
        Renderer r;
        r.init(device.Get(), context.Get());
        run("Culled and shared phases", [&] { phaseCache(r, files); });
        run("Transparency", [&] { transparency(r, files); });
        run("Missing link", [&] { lostLink(r, files); });
        run("Primed animated import and replacement", [&] { primedSkin(r, files); });
    });
    std::cout << checks << " assertions passed, " << failed << " cases failed\n";
    return failed ? 1 : 0;
}
