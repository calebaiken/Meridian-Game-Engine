#include "rig-fixtures.hpp"
#include "engine/runtime.hpp"
#include <array>
#include <bit>
#include <string_view>
using namespace rigchecks;
using namespace meridian;
#ifdef MERIDIAN_RIG_INTERVAL_PROBE
namespace meridian::animation_detail {
extern thread_local size_t intervalSearches;
}
#endif
void checkHierarchy(Temp& tmp) {
    auto path = tmp.write(hierarchy());
    auto model = loadModel(path);
    auto labels = animationClips(path);
    auto clips = animationClips(model);
    expect(labels.size() == 8 && clips.size() == 8 && labels[0].name == "Slide" && clips[2].name == "Ease",
           "Clip indexing");
    for (size_t i = 0; i < clips.size(); ++i) {
        close(labels[i].duration, 2, "Clip metadata duration");
        close(clips[i].duration, 2, "Rig clip duration");
    }
    expect(rigBytes(model) > 3 * sizeof(Vertex), "Missing retained rig size");
    auto& mesh = model.meshes[0];
    expect(mesh.indices == std::vector<uint32_t>{0, 2, 1}, "Handedness winding conversion");
    close(mesh.vertices[0].position.x, -.5, "Bind center");
    close(mesh.vertices[0].normal.z, -1, "Bind normal");
    close(mesh.vertices[0].handedness, -1, "Tangent handedness");
    close(model.size.x, 2, "Rest width");
    close(model.size.y, 2, "Rest height");
    auto rigOnly = model;
    rigOnly.meshes.clear(); // Mimic released CPU data in renderer.
    Pose pose;
    expect(!samplePose(model, {}, 0, pose), "Bind pose should use static stream");
    Animation a{0, 1, 0, false};
    expect(samplePose(rigOnly, a, 0, pose), "Rig-only sample");
    position(pose, 0, {-.5f, -.5f, 0});
    auto* stream = pose.vertices[0].data();
    samplePose(model, a, 1, pose);
    expect(stream == pose.vertices[0].data(), "Pose reused vertex capacity");
    position(pose, 0, {0, -.5f, 0});
    position(pose, 1, {1, -.5f, 0});
    close(pose.min.x, 0, "Min animated bound");
    close(pose.max.x, 1, "Max animated bound");
    samplePose(model, a, 5, pose);
    position(pose, 0, {.5f, -.5f, 0});
    a.loop = true;
    close(clipTime(model, a, 2), 0, "Exact loop");
    close(clipTime(model, a, 1.9999999999999993), 0, "Loop after repeating fixed increments");
    close(clipTime(model, a, -.25), 1.75, "Negative loop");
    a.speed = -2;
    a.offset = .75f;
    close(clipTime(model, a, .5), 1.75, "Reverse playback");
    a.loop = false;
    close(clipTime(model, a, .5), 0, "Negative clamp");
    a.speed = 0;
    close(clipTime(model, a, 1e8), .75, "Paused phase");
    a = {1, 1, 0, false};
    samplePose(model, a, .499, pose);
    position(pose, 0, {-.5f, -.5f, 0});
    samplePose(model, a, .5, pose);
    position(pose, 0, {.5f, -.5f, 0});
    samplePose(model, a, 2, pose);
    position(pose, 0, {0, -.5f, 0});
    a.clip = 2;
    samplePose(model, a, 1, pose);
    position(pose, 0, {.5f, -.5f, 0});
    a.clip = 3;
    samplePose(model, a, 1, pose);
    constexpr float r = .7071067812f;
    position(pose, 0, {(r - 2) / 2, (r - 1) / 2, 0});
    close(pose.vertices[0][0].tangent.x, r, "Rotated tangent X");
    close(pose.vertices[0][0].tangent.y, r, "Rotated tangent Y");
    samplePose(model, a, 2, pose);
    position(pose, 0, {-1, 0, 0});
    position(pose, 2, {-2, 0, 0});
    a.clip = 4;
    samplePose(model, a, 1, pose);
    position(pose, 0, {-1, 0, 0});
    a.clip = 5;
    samplePose(model, a, 0, pose);
    position(pose, 0, {0, -.5f, 0});
    a.clip = 6;
    samplePose(model, a, 2, pose);
    close(pose.min.z * model.size.z, -1, "Right-handed Z animation");
    a.clip = 7;
    samplePose(model, a, 2, pose);
    close(pose.min.x, 7.5, "Far translating minimum");
    close(pose.max.x, 8.5, "Far translating maximum");
    reject([&] { samplePose(model, {8}, 0, pose); }, "Missing clip accepted");
    reject([&] { samplePose(model, {0}, std::numeric_limits<double>::infinity(), pose); },
           "Infinite sample accepted");
}
void checkSkin(Temp& tmp) {
    auto model = tmp.load(skin());
    Pose pose;
    Animation a{0, 1, 0, false};
    samplePose(model, a, 0, pose);
    close(model.size.x, 2, "Ignored skinned node transform");
    position(pose, 0, {-.5f, -.5f, 0});
    position(pose, 1, {.5f, -.5f, 0});
    samplePose(model, a, 1, pose);
    position(pose, 0, {-.5f, -.5f, 0});
    position(pose, 1, {.5f, .5f, 0});
    position(pose, 2, {-.5f, .5f + 191.f / 255, 0});
    close(pose.max.y, .5f + 191.f / 255, "Bounds include normalized two-set weighting");
    a.clip = 1;
    samplePose(model, a, 1, pose);
    position(pose, 1, {1.5f, -.5f, 0});
    position(pose, 2, {.5f, .5f, 0});
    a.clip = 2;
    samplePose(model, a, 1, pose);
    position(pose, 1, {-.5f, -.5f, 0});
    auto& v = pose.vertices[0][1];
    close(v.normal.x, 1. / std::sqrt(5.), "Inverse transpose normal x");
    close(v.normal.y, 2. / std::sqrt(5.), "Inverse transpose normal y");
    close(v.tangent.x, 2. / std::sqrt(5.), "Linear tangent x");
    close(v.tangent.y, -1. / std::sqrt(5.), "Linear tangent y");
    auto blended = pose.vertices[0][2].normal;
    double s = 1. + 191. / 255.;
    close(blended.x, 1. / std::sqrt(s * s + 1), "Blended normal x");
    close(blended.y, s / std::sqrt(s * s + 1), "Blended normal y");
    a.clip = 3;
    samplePose(model, a, 1, pose);
    position(pose, 1, {1.5f, -.5f, 0});
    close(pose.vertices[0][1].normal.x, -.70710678f, "Rotated normal x");
    close(pose.vertices[0][1].normal.y, .70710678f, "Rotated normal y");
    auto noNormals = tmp.load(skin(false));
    samplePose(noNormals, {0}, .75, pose);
    close(pose.vertices[0][2].normal.z, -1, "Reconstructed skinned triangle normal");
    auto staticRig = skin(false);
    staticRig.doc.erase("animations");
    staticRig.doc["skins"][0].erase("inverseBindMatrices");
    auto baked = tmp.load(std::move(staticRig));
    expect(!baked.rig && rigBytes(baked) == 0, "Static baked skins retained a rig");
    close(baked.size.x, 3, "Implicit identity inverse bind");
    close(baked.meshes[0].vertices[1].position.x, .5, "Baked vertex position");
}
void checkMorph(Temp& tmp) {
    auto b = morph();
    auto model = tmp.load(b);
    Pose pose;
    samplePose(model, {0, 1, 0, false}, 0, pose);
    position(pose, 0, {-.5f, -.5f, 0});
    samplePose(model, {0, 1, 0, false}, 2, pose);
    position(pose, 0, {-.5f, .5f, 0});
    position(pose, 2, {.5f, .5f, 0});
    auto& v = pose.vertices[0][0];
    close(v.normal.y, 1, "Morphed normal");
    close(v.tangent.z, -1, "Morphed tangent");
    samplePose(model, {1}, 1, pose);
    position(pose, 0, {-.5f, .5f, 0});
    position(pose, 2, {.5f, .5f, 0});
    b.doc.erase("animations");
    b.doc["nodes"][0].erase("weights");
    auto baked = tmp.load(std::move(b));
    close(baked.meshes[0].vertices[0].position.y, -.25, "Default mesh morph");
    expect(!baked.rig, "Static morph should release the rig");
    auto combined = skin(false);
    int boost = combined.sparse(1, {1, 0, 0});
    combined.prim()["targets"] = Json::array({{{"POSITION", boost}}});
    combined.track("", 0, "weights", {0, 1}, {0, 1}, "LINEAR", 2);
    auto dual = tmp.load(std::move(combined));
    samplePose(dual, {2, 1, 0, false}, 1, pose);
    position(pose, 1, {.5f, -.5f, 0}); // (2+1-4)*2+4 = 2
}
void checkPlaybackClock(Temp& tmp) {
    Builder b;
    const std::string label = "Take \"A\" \\ \u03b2\t01";
    const float end = .1f, before = std::nextafter(end, 0.f);
    b.track(label, 0, "translation", {0, before, end}, {0, 0, 0, 1, 0, 0, 2, 0, 0}, "STEP");
    auto path = tmp.write(b);
    expect(utf8(localFile(path).filename().native()).starts_with("\u03b2"), "Non-ASCII GLB filename lost");
    auto model = loadModel(path);
    expect(animationClips(path).at(0).name == label && animationClips(model)[0].name == label,
           "Escaped clip name differs from authored label");
    Pose pose;
    expect(clipTime(model, {0}, .1) == 0, "Loop failed to wrap at a float-rounded endpoint");
    expect(clipTime(model, {0}, before) == before, "Loop skipped the last representable interior key");
    samplePose(model, {0}, before, pose);
    position(pose, 0, {0, -.5f, 0});
    samplePose(model, {0}, .1, pose);
    position(pose, 0, {-.5f, -.5f, 0});
    samplePose(model, {0, 1, 0, false}, .1, pose);
    position(pose, 0, {.5f, -.5f, 0});

    Scene scene;
    Runtime runtime;
    scene.physics.hz = 120;
    for (int frame = 0; frame < 3600 * 4; ++frame)
        runtime.advance(scene, .25);
    expect(runtime.ticks() == 432000 && runtime.time() == 3600 && scene.sampleTime == 3600,
           "One-hour animation clock drift");
    for (int i = 0; i < 12000; ++i) {
        scene.physics.hz = 60;
        runtime.step(scene);
        scene.physics.hz = 120;
        runtime.step(scene);
    }
    close(scene.sampleTime, 3900, "Drift after alternating tick rates", 1e-12);
    runtime.reset();
    scene.physics.hz = 49;
    for (int i = 0; i < 49; ++i)
        runtime.step(scene);
    expect(runtime.time() == 1 && scene.sampleTime == 1, "Previous rate leaked through reset");
}
template <class Signed> void checkWeightRange(Temp& tmp) {
    Builder b;
    const int target = b.sparse(0, {2, 0, 0});
    b.prim()["targets"] = Json::array({{{"POSITION", target}}});
    b.track("Packed", 0, "weights", {0, 1, 2}, {0, 0, 0});
    b.track("Float", 0, "weights", {0, 1}, {-1.25f, 1.25f});
    auto& packed = b.doc["accessors"][b.doc["animations"][0]["samplers"][0]["output"].get<int>()];
    const Signed keys[] = {std::numeric_limits<Signed>::min(), 0, std::numeric_limits<Signed>::max()};
    packed["componentType"] = sizeof(Signed) == 1 ? 5120 : 5122;
    packed["normalized"] = true;
    packed["bufferView"] = b.view(keys, sizeof(keys));
    Pose pose;
    auto model = tmp.load(b);
    const Animation once{0, 1, 0, false};
    for (double t : {0., .5, 1., 2.}) {
        samplePose(model, once, t, pose);
        close(pose.vertices[0][0].position.x, t - 1.5, "Dense signed morph weight", 1e-6);
    }
    samplePose(model, {1, 1, 0, false}, 0, pose);
    close(pose.vertices[0][0].position.x, -1.75, "Floating morph weight was clamped");

    const uint8_t index = 1;
    packed["sparse"] = {{"count", 1},
                        {"indices", {{"bufferView", b.view(&index, 1)}, {"componentType", 5121}}},
                        {"values", {{"bufferView", b.view(keys, sizeof(Signed))}}}};
    auto sparse = tmp.load(b);
    for (double t : {0., .5, 1.}) {
        samplePose(sparse, once, t, pose);
        close(pose.vertices[0][0].position.x, -1.5, "Sparse signed morph weight or dense base", 1e-6);
    }
}
void checkScene() {
    Scene scene;
    auto& e = scene.entities.emplace_back();
    e.shape = Shape::Model;
    e.path = "rig.glb";
    e.id = 1;
    auto plain = serializeScene(scene);
    expect(parseScene(plain).entities.at(0).animation.clip == -1, "Rest pose round trip");
    e.animation = {3, -2, .5f, false};
    auto authored = serializeScene(scene);
    sampleTransforms(scene, 2.25f);
    close(scene.sampleTime, 2.25, "Timeline clock");
    expect(serializeScene(scene) == authored, "Sampling contaminated the authored scene");
    auto roundtrip = parseScene(authored);
    auto a = roundtrip.entities[0].animation;
    expect(a.clip == 3 && a.speed == -2 && a.offset == .5f && !a.loop, "Animation controls round trip");
    close(roundtrip.sampleTime, 0, "Transient clock restored from disk");
    for (auto mutation : {"-2", "4096", "1.5", "true", "4294967295"}) {
        std::string invalid =
            R"({"version":1,"entities":[{"id":1,"shape":"model","path":"x.glb","animation":{"clip":)" +
            std::string(mutation) + "}}]}";
        reject([&] { parseScene(invalid); }, "Invalid clip field was accepted");
    }
    reject([] { parseScene(R"({"version":1,"entities":[{"id":-1}]})"); }, "Negative entity ID accepted");
    reject([] { parseScene(R"({"version":1,"entities":[{"id":1,"animation":{"clip":0}}]})"); },
           "Nonmodel clip accepted");
    reject([] { parseScene(R"({"version":1,"entities":[{"id":1,"animation":{"offsset":2}}]})"); },
           "Unknown animation field accepted");
    reject([] { parseScene(R"({"version":1,"entities":[{"id":1,"animation":{"speed":101}}]})"); },
           "Invalid speed accepted");
    reject([] { parseScene(R"({"version":1,"entities":[{"id":1,"animation":{"offset":-86401}}]})"); },
           "Invalid offset accepted");
}
void checkRequiredExtensions(Temp& tmp) {
    auto b = skin();
    b.doc["skins"][0]["skeleton"] = 2;
    b.doc["extensionsUsed"] = {"EXT_mesh_gpu_instancing", "KHR_animation_pointer", "VENDOR_unknown"};
    Json extraTarget = {{"path", "pointer"},
                        {"extensions", {{"KHR_animation_pointer", {{"pointer", "/nodes/2/translation"}}}}}};
    b.doc["animations"][0]["channels"].push_back({{"sampler", 0}, {"target", extraTarget}});
    b.doc["animations"][1]["channels"][0]["target"] = extraTarget;
    auto path = tmp.write(b);
    auto fallback = loadModel(path);
    expect(animationClips(path).size() == 4 && animationClips(fallback).size() == 4,
           "Optional extensions discarded the core clip list");
    Pose pose;
    samplePose(fallback, {0, 1, 0, false}, 1, pose);
    position(pose, 1, {.5f, .5f, 0});
    expect(animationClips(path).at(1).duration == 0 && animationClips(fallback)[1].duration == 0,
           "Extension-only clip lost its placeholder in the core animation list");
    samplePose(fallback, {1}, 1, pose);
    position(pose, 1, {.5f, -.5f, 0});
    b.doc["extensionsRequired"] = b.doc.at("extensionsUsed");
    path = tmp.write(b);
    auto check = [&](auto read) {
        std::string message;
        try {
            read();
        } catch (const std::runtime_error& e) {
            message = e.what();
        }
        for (const auto* name : {"EXT_mesh_gpu_instancing", "KHR_animation_pointer", "VENDOR_unknown"})
            expect(message.find(name) != std::string::npos, "Missing required extension diagnostic");
    };
    check([&] { loadModel(path); });
    check([&] { animationClips(path); });

    // These opaque alternatives are deliberately unreadable. Only the
    // ordinary core positions and animation data may drive the pose.
    Builder raw;
    raw.track("Travel", 0, "translation", {0, 1}, {0, 0, 0, 2, 0, 0});
    const uint8_t opaque[] = {1, 2, 3, 4};
    const auto offset = raw.data.size();
    const auto alternate = raw.view(opaque, sizeof(opaque));
    auto draco = raw;
    draco.doc["extensionsUsed"] = {"KHR_draco_mesh_compression"};
    draco.prim()["extensions"]["KHR_draco_mesh_compression"] = {{"bufferView", alternate},
                                                                {"attributes", {{"POSITION", 0}}}};
    auto meshopt = raw;
    meshopt.doc["extensionsUsed"] = {"EXT_meshopt_compression"};
    meshopt.doc["bufferViews"][0]["extensions"]["EXT_meshopt_compression"] = {
        {"buffer", 0},      {"byteOffset", offset}, {"byteLength", 4},
        {"byteStride", 12}, {"count", 3},           {"mode", "ATTRIBUTES"}};
    for (auto* source : {&draco, &meshopt}) {
        auto model = tmp.load(*source);
        samplePose(model, {0}, .5, pose);
        position(pose, 0, {0, -.5f, 0});
        source->doc["extensionsRequired"] = source->doc.at("extensionsUsed");
        reject([&] { tmp.load(*source); }, "Unsupported compressed mesh accepted as required");
        source->doc.erase("extensionsRequired");
    }
    draco.doc["accessors"][0].erase("bufferView");
    reject([&] { tmp.load(draco); }, "Optional Draco mesh without fallback positions accepted");
}

void checkAnimationFallbacks(Temp& tmp) {
    Builder b;
    b.doc["extensionsUsed"] = {"KHR_animation_pointer"};
    b.doc["nodes"].push_back(Json::object());
    b.doc["scenes"][0]["nodes"] = {0, 1};
    const int only = b.track("Optional", 0, "translation", {0, 5}, {0, 0, 0, 8, 0, 0});
    const int mixed = b.track("Core", 0, "scale", {0, 5}, {1, 1, 1, 2, 2, 2});
    b.track("", 0, "translation", {0, 2}, {0, 0, 0, 2, 0, 0}, "LINEAR", mixed);
    b.track("", 1, "scale", {0, 4}, {1, 1, 1, 2, 2, 2}, "LINEAR", mixed);
    auto pointer = [&](int clip, int channel, const char* path) {
        b.doc["animations"][clip]["channels"][channel]["target"] = {
            {"path", "pointer"}, {"extensions", {{"KHR_animation_pointer", {{"pointer", path}}}}}};
    };
    pointer(only, 0, "/nodes/0/translation");
    pointer(mixed, 0, "/nodes/0/scale");
    pointer(mixed, 2, "/nodes/1/scale");
    const auto path = tmp.write(b);
    const auto model = loadModel(path);
    const auto metadata = animationClips(path);
    auto verify = [](std::span<const ClipInfo> clips) {
        expect(clips.size() == 2 && clips[0].name == "Optional" && clips[0].duration == 0,
               "Pointer-only first clip lost its name, index or zero duration");
        expect(clips[1].name == "Core" && clips[1].duration == 2,
               "Ignored pointer channels extended the core animation timeline");
    };
    verify(metadata);
    verify(animationClips(model));
    Pose actual, expected;
    samplePose(model, {0}, 1, actual);
    position(actual, 0, {-.5f, -.5f, 0});
    samplePose(model, {1}, 1, actual);
    position(actual, 0, {0, -.5f, 0});
    samplePose(model, {1}, 2, actual);
    position(actual, 0, {-.5f, -.5f, 0});
    samplePose(model, {1, 1, 0, false}, 2, actual);
    position(actual, 0, {.5f, -.5f, 0});

    auto skinned = skin(false);
    const auto original = tmp.load(skinned);
    auto& doc = skinned.doc;
    const int output = doc["animations"][0]["samplers"][0]["output"];
    const int view = doc["accessors"][output]["bufferView"];
    const auto offset = skinned.data.size();
    const uint8_t opaque[] = {2, 4, 6, 8};
    skinned.view(opaque, sizeof(opaque));
    doc["extensionsUsed"] = {"EXT_meshopt_compression"};
    doc["bufferViews"][view]["extensions"]["EXT_meshopt_compression"] = {
        {"buffer", 0},      {"byteOffset", offset}, {"byteLength", 4},
        {"byteStride", 12}, {"count", 2},           {"mode", "ATTRIBUTES"}};
    const auto alternative = tmp.load(skinned);
    for (double t : {0., .25, .7, 1.}) {
        samplePose(original, {0, 1, 0, false}, t, expected);
        samplePose(alternative, {0, 1, 0, false}, t, actual);
        for (int vertex = 0; vertex < 3; ++vertex)
            position(actual, vertex, expected.vertices[0][vertex].position);
    }
    doc["extensionsRequired"] = doc.at("extensionsUsed");
    reject([&] { tmp.load(skinned); }, "Unsupported compressed animation accepted as required");
    b.doc["extensionsRequired"] = b.doc.at("extensionsUsed");
    reject([&] { animationClips(tmp.write(b)); }, "Required pointer accepted in mixed clip metadata");
}
void checkImportConstraints(Temp& tmp) {
    auto rejectSource = [&](const Builder& b, const char* message) { reject([&] { tmp.load(b); }, message); };
    auto b = skin();
    b.doc["skins"][0]["skeleton"] = 1;
    rejectSource(b, "Skeleton nested below a joint accepted");
    b = skin();
    b.doc["scenes"][0]["nodes"] = {0};
    rejectSource(b, "Active mesh references a joint outside the selected scene");
    b = skin();
    b.doc["nodes"][0].erase("mesh");
    rejectSource(b, "Skin without a mesh accepted");
    b = skin();
    b.doc["animations"][0]["channels"] = Json::array();
    rejectSource(b, "Empty clip accepted");
    b = skin();
    b.doc["nodes"][0]["matrix"] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    rejectSource(b, "Matrix combined with translation accepted");
    b = Builder{};
    b.doc["nodes"][0]["rotation"] = {0, 0, 0, 0};
    rejectSource(b, "Static degenerate rotation accepted");
    b = Builder{};
    b.doc["nodes"][0]["matrix"] = {1, 0, 0, 1, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    rejectSource(b, "Projective node matrix accepted");
    b = Builder{};
    b.doc["accessors"][0]["normalized"] = true;
    rejectSource(b, "Normalized float accepted");
    b = Builder{};
    b.doc["bufferViews"][0]["byteOffset"] = 1;
    rejectSource(b, "Misaligned float accessor accepted");
    b = Builder{};
    b.doc["bufferViews"][0]["byteStride"] = 13;
    rejectSource(b, "Invalid vertex stride accepted");
    b = Builder{};
    b.doc["accessors"][0]["componentType"] = 5121;
    rejectSource(b, "Unspecified integer position encoding accepted");
    b = Builder{};
    b.doc["asset"]["minVersion"] = "2.1";
    rejectSource(b, "Unsupported minimum glTF version accepted");
    b = Builder{};
    const float large = std::numeric_limits<float>::max();
    b.prim()["attributes"]["POSITION"] = b.floats({-large, 0, 0, large, 0, 0, 0, 2, 0}, 3);
    rejectSource(b, "Overflowing static mesh bounds accepted");
    b = Builder{};
    b.doc["nodes"].push_back({{"mesh", 0}, {"translation", {100, 0, 0}}});
    close(tmp.load(b).size.x, 2, "Mesh outside selected scene affected bounds");
}
void checkBad(Temp& tmp) {
    auto invalid = hierarchy();
    invalid.track("Duplicate", 0, "translation", {0, 2}, {1, 0, 0, 2, 0, 0}, "LINEAR", 0);
    reject([&] { tmp.load(invalid); }, "Duplicate property channel accepted");
    Builder times;
    times.track("Unsorted", 0, "scale", {0, 0}, {1, 1, 1, 2, 1, 1});
    reject([&] { tmp.load(times); }, "Repeated key time accepted");
    Builder zero;
    zero.track("Zero", 0, "rotation", {0, 1}, {0, 0, 0, 1, 0, 0, 0, 0});
    reject([&] { tmp.load(zero); }, "Zero quaternion accepted");
    Builder nan;
    nan.track("NaN", 0, "translation", {0, 1}, {0, 0, 0, std::numeric_limits<float>::quiet_NaN(), 0, 0});
    reject([&] { tmp.load(nan); }, "NaN payload accepted");
    reject([&] { tmp.load(skin(true, true)); }, "Out-of-range joint accepted");
    auto incomplete = skin();
    incomplete.prim()["attributes"].erase("WEIGHTS_1");
    reject([&] { tmp.load(incomplete); }, "Unpaired joint set accepted");
    auto repeated = skin();
    repeated.doc["skins"][0]["joints"] = {2, 2};
    reject([&] { tmp.load(repeated); }, "Duplicate joint accepted");
    auto detached = skin();
    detached.doc["nodes"][2].erase("children");
    detached.doc["scenes"][0]["nodes"] = {0, 1, 2};
    reject([&] { tmp.load(detached); }, "Disconnected skin hierarchy accepted");
    auto sameWeight = skin();
    sameWeight.prim()["attributes"]["JOINTS_1"] = sameWeight.bytes({0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    reject([&] { tmp.load(sameWeight); }, "Repeated nonzero influence accepted");
    auto noWeight = skin();
    noWeight.prim()["attributes"]["WEIGHTS_0"] =
        noWeight.bytes({0, 0, 0, 0, 255, 0, 0, 0, 64, 0, 0, 0}, true);
    reject([&] { tmp.load(noWeight); }, "Weightless vertex accepted");
    auto shortBind = skin();
    shortBind.doc["skins"][0]["inverseBindMatrices"] =
        shortBind.floats({1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, 16);
    reject([&] { tmp.load(shortBind); }, "Incomplete inverse bind palette accepted");
    auto badTarget = morph();
    badTarget.prim()["targets"][0]["POSITION"] = badTarget.sparse(3, {0, 1, 0});
    reject([&] { tmp.load(badTarget); }, "Out-of-range sparse morph index accepted");
    auto malformedView = morph();
    malformedView.doc["bufferViews"][0]["byteOffset"] = 100000000;
    reject([&] { tmp.load(malformedView); }, "Out-of-bounds view accepted");
    auto invalidMatrix = hierarchy();
    invalidMatrix.doc["nodes"][0].erase("translation");
    invalidMatrix.doc["nodes"][0]["matrix"] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 1};
    reject([&] { tmp.load(invalidMatrix); }, "Matrix node targeted by TRS accepted");
    auto staticModel = tmp.load(Builder{});
    expect(!staticModel.rig && animationClips(staticModel).empty(), "Static GLB retained rig");
    Pose p;
    reject([&] { samplePose(staticModel, {0}, 0, p); }, "Missing rig accepted");
}
Builder weightedTriangles(int count) {
    Builder b(false);
    Floats positions, normals, tangents;
    std::vector<uint8_t> joints, weights;
    for (int i = 0; i < count; ++i) {
        int tri = i / 3;
        float x = float(tri % 200) + (i % 3 == 1 ? .8f : 0.f);
        float y = float(tri / 200) + (i % 3 == 2 ? .8f : 0.f);
        positions.insert(positions.end(), {x, y, float(tri % 5)});
        normals.insert(normals.end(), {0, 0, 1});
        tangents.insert(tangents.end(), {1, 0, 0, 1});
        for (int k = 0; k < 4; ++k)
            joints.push_back(uint8_t((tri + k) % 64));
        uint8_t delta = uint8_t(i % 24);
        weights.insert(weights.end(), {uint8_t(96 + delta), uint8_t(72 - delta), 60, 27});
    }
    int pos = b.floats(positions, 3);
    b.doc["accessors"][pos]["min"] = {0, 0, 0};
    b.doc["accessors"][pos]["max"] = {199.8f, float((count - 1) / 600) + .8f, 4};
    auto& attrs = b.prim()["attributes"];
    attrs["POSITION"] = pos;
    attrs["NORMAL"] = b.floats(normals, 3);
    attrs["TANGENT"] = b.floats(tangents, 4);
    attrs["JOINTS_0"] = b.bytes(joints);
    attrs["WEIGHTS_0"] = b.bytes(weights, true);
    b.doc["nodes"][0]["skin"] = 0;
    Json jointIds = Json::array();
    for (int j = 1; j <= 64; ++j) {
        b.doc["nodes"].push_back(Json::object());
        jointIds.push_back(j);
        b.track("Translation", j, "translation", {0, 2}, {0, 0, 0, 0, 0, float(j) / 64}, "LINEAR",
                j == 1 ? -1 : 0);
    }
    b.doc["nodes"].push_back({{"children", jointIds}});
    b.doc["scenes"][0]["nodes"].push_back(65);
    b.doc["skins"] = Json::array({{{"joints", jointIds}}});
    return b;
}
void shareJointTimes(Builder& b) {
    auto& samplers = b.doc["animations"][0]["samplers"];
    const int common = samplers[0]["input"];
    for (auto& sampler : samplers)
        sampler["input"] = common;
}
// These channels alternate between three input accessors. A STEP translation
// leads a cubic and a morph track on clock A. Clock B has adjacent float keys.
// Clock C is constant. The control file has identical data in eight accessors.
Builder mixedClocks(bool share) {
    Builder b;
    b.doc["nodes"].push_back({{"children", {0}}});
    b.doc["nodes"].push_back({{"children", {1}}});
    b.doc["scenes"][0]["nodes"] = {2};
    b.doc["nodes"][0]["weights"] = {0, 0};
    b.prim()["targets"] =
        Json::array({{{"POSITION", b.sparse(1, {.75f, 0, 0})}}, {{"POSITION", b.sparse(2, {0, .5f, 0})}}});
    const Floats clockA{.25f, .5f, 1.25f}, clockB{0, .5f, std::nextafter(.5f, 1.f), 2}, clockC{.75f};
    b.track("Clocks", 1, "translation", clockA, {0, 0, 0, 0, 1, 0, 0, 2, 0}, "STEP");
    b.track("", 0, "scale", clockB, {1, 1, 1, 1, 1, 1, 2, 1, 1, 2, 1.5f, 1}, "LINEAR", 0);
    b.track("", 2, "scale", clockC, {1, 1, 1}, "LINEAR", 0);
    b.track("", 0, "translation", clockA,
            {0, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 1, 0, 0, .5f, 0, 0, 2, 0, 0, 3, 0, 0, 0, 0, 0},
            "CUBICSPLINE", 0);
    b.track("", 1, "rotation", clockB, {0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 1, 0}, "LINEAR", 0);
    b.track("", 2, "translation", clockC, {0, 0, 0}, "STEP", 0);
    b.track("", 0, "weights", clockA, {0, 0, 1, .5f, .25f, 1}, "LINEAR", 0);
    b.track("", 2, "rotation", clockB, {0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0}, "STEP", 0);
    if (share) {
        auto& samplers = b.doc["animations"][0]["samplers"];
        for (size_t i = 3; i < samplers.size(); ++i)
            samplers[i]["input"] = samplers[i % 3]["input"];
    }
    return b;
}

auto bits(Vec3 v) {
    return std::bit_cast<std::array<uint32_t, 3>>(v);
}
bool sameDeformation(const Vertex& x, const Vertex& y) {
    return bits(x.position) == bits(y.position) && bits(x.normal) == bits(y.normal) &&
           bits(x.tangent) == bits(y.tangent) &&
           std::bit_cast<uint32_t>(x.handedness) == std::bit_cast<uint32_t>(y.handedness);
}
void checkIntervals(Temp& tmp) {
    const auto shared = tmp.load(mixedClocks(true)), distinct = tmp.load(mixedClocks(false));
    const std::array<double, 13> times{.5,   std::nextafter(.5f, 1.f), .25, 2,    0,     -.125,
                                       .375, std::nextafter(.5f, 0.f), .75, 1.25, 1.875, 2.125,
                                       .5};
    Pose p, q;
    for (const auto& a : {Animation{0, 1, 0, false}, Animation{0, 1, 0, true}, Animation{0, -2, .5f, true}})
        for (double t : times) {
            expect(samplePose(shared, a, t, p) && samplePose(distinct, a, t, q),
                   "Missing clock fixture pose");
            expect(bits(p.min) == bits(q.min) && bits(p.max) == bits(q.max), "Shared clock changed bounds");
            for (size_t i = 0; i < 3; ++i) {
                const auto& x = p.vertices.at(0).at(i);
                const auto& y = q.vertices.at(0).at(i);
                expect(sameDeformation(x, y), "Interleaving changed pose bits");
            }
        }
    // Independent model-space coordinates for the half-second STEP, cubic,
    // and linear morph samples, followed one float later by a doubled X scale.
    const Animation a{0, 1, 0, false};
    samplePose(shared, a, .5, p);
    position(p, 0, {0, 0, 0});
    position(p, 1, {1.375f, 0, 0});
    position(p, 2, {0, 1.125f, 0});
    samplePose(shared, a, std::nextafter(.5f, 1.f), p);
    position(p, 1, {2.75f, 0, 0});
    samplePose(shared, a, .375, p);
    position(p, 0, {-.21875f, -.5f, 0});
}

#ifdef MERIDIAN_RIG_INTERVAL_PROBE
void probeIntervals(Temp& tmp) {
    const auto searches = [](const Model& model) {
        Pose pose;
        animation_detail::intervalSearches = 0;
        for (int i = 0; i < 32; ++i)
            samplePose(model, {0, 1, 0, false}, i / 16., pose);
        return animation_detail::intervalSearches;
    };
    auto b = weightedTriangles(1200);
    const auto separate = searches(tmp.load(b));
    shareJointTimes(b);
    const auto shared = searches(tmp.load(b));
    const auto interleaved = searches(tmp.load(mixedClocks(true)));
    std::cout << "32 poses, 64 distinct clocks " << separate << ", one shared clock " << shared
              << ", three interleaved clocks " << interleaved << " interval searches\n";
    expect(separate == 2048 && shared == 32 && interleaved == 96, "Unexpected key interval search count");
}
#endif

void checkMemory(Temp& tmp) {
    constexpr int count = 1200;
    auto a = weightedTriangles(count);
    auto separate = tmp.load(a);
    shareJointTimes(a);
    auto same = tmp.load(a);
    expect(rigBytes(separate) - rigBytes(same) == 63 * (2 * sizeof(float) + sizeof(Floats)),
           "Shared time keys decoded separately");
    Pose p, q;
    samplePose(separate, {0}, 1, p);
    samplePose(same, {0}, 1, q);
    close(p.min.z, q.min.z, "Shared clip changed joint animation");
    int sparse = a.sparse(0, {5, 0, 0});
    a.doc["accessors"][sparse]["count"] = count;
    a.prim()["targets"] = Json::array({{{"POSITION", sparse}}});
    a.doc["nodes"][0]["weights"] = {1};
    auto compact = tmp.load(a);
    Floats delta(3 * count);
    delta[0] = 5;
    int dense = a.floats(delta, 3);
    a.doc["accessors"][dense]["min"] = {0, 0, 0};
    a.doc["accessors"][dense]["max"] = {5, 0, 0};
    a.prim()["targets"][0]["POSITION"] = dense;
    auto expanded = tmp.load(a);
    expect(rigBytes(expanded) - rigBytes(compact) == count * sizeof(Vec3) - sizeof(Vec3) - sizeof(uint32_t),
           "Implicit-zero sparse target expanded to a full mesh");
    samplePose(compact, {0}, 1, p);
    samplePose(expanded, {0}, 1, q);
    close(p.vertices[0][0].position.x, q.vertices[0][0].position.x, "Sparse delta changed value");
    close(p.vertices[0][541].position.x, q.vertices[0][541].position.x,
          "Sparse delta affected another vertex");
}
void benchmark(Temp& temp, int count) {
    auto b = weightedTriangles(count);
    std::array<Model, 2> models;
    models[0] = temp.load(b);
    shareJointTimes(b);
    models[1] = temp.load(std::move(b));
    constexpr int warmups = 8, frames = 120;
    std::array<Pose, 2> poses;
    std::array<std::array<double, frames>, 2> samples{};
    using Clock = std::chrono::steady_clock;
    double maxZ = 0;
    size_t vertexDifferences = 0, boundDifferences = 0;
    for (int i = -warmups; i < frames; ++i) {
        const double time = i / 60.;
        // Alternate which model samples each time first. Compare only after
        // both clocks stop, with separate reusable output buffers.
        for (int j = 0; j < 2; ++j) {
            const int side = (i + warmups + j) % 2;
            auto& pose = poses[side];
            const auto start = Clock::now();
            const bool sampled = samplePose(models[side], {0}, time, pose);
            const auto elapsed = Clock::now() - start;
            if (!sampled || pose.vertices.size() != 1 || pose.vertices[0].size() != size_t(count))
                throw std::runtime_error("Benchmark returned incomplete geometry");
            if (i >= 0)
                samples[side][i] = std::chrono::duration<double, std::milli>(elapsed).count();
        }
        if (i < 0)
            continue;
        const auto& x = poses[0];
        const auto& y = poses[1];
        maxZ = std::max(maxZ, std::abs(double(x.min.z)));
        if (bits(x.min) != bits(y.min) || bits(x.max) != bits(y.max))
            ++boundDifferences;
        for (int v = 0; v < count; ++v)
            if (!sameDeformation(x.vertices[0][v], y.vertices[0][v]))
                ++vertexDifferences;
    }
    std::cout << count << " vertices, 64 joints, 4 influences per vertex, " << frames << " CPU samples after "
              << warmups << " warm-ups per layout. No GPU upload or draw.\n";
    for (int side = 0; side < 2; ++side) {
        auto& ms = samples[side];
        std::sort(ms.begin(), ms.end());
        std::cout << (side ? "1 shared input" : "64 distinct inputs") << " median " << (ms[59] + ms[60]) * .5
                  << " ms, p95 " << ms[113] << " ms, " << rigBytes(models[side]) << " retained rig bytes.\n";
    }
    std::cout << vertexDifferences << " of " << count * frames << " vertex samples differ, "
              << boundDifferences << " of " << frames << " poses differ in bounds.\n";
    expect(maxZ > .65 && !vertexDifferences && !boundDifferences, "Benchmark deformation mismatch");
}
int main(int argc, char** argv) {
    try {
        Temp tmp;
#ifdef MERIDIAN_RIG_INTERVAL_PROBE
        if (argc != 2 || std::string_view(argv[1]) != "--interval-probe")
            throw std::runtime_error("Instrumented build requires --interval-probe");
        probeIntervals(tmp);
#else
        if (argc == 2 && std::string_view(argv[1]) == "--interval-probe")
            throw std::runtime_error("Recompile separately with MERIDIAN_RIG_INTERVAL_PROBE");
        checkHierarchy(tmp);
        checkSkin(tmp);
        checkMorph(tmp);
        checkPlaybackClock(tmp);
        checkWeightRange<int8_t>(tmp);
        checkWeightRange<int16_t>(tmp);
        checkScene();
        checkRequiredExtensions(tmp);
        checkAnimationFallbacks(tmp);
        checkImportConstraints(tmp);
        checkBad(tmp);
        checkMemory(tmp);
        checkIntervals(tmp);
        if (argc == 2 && std::string_view(argv[1]) == "--benchmark") {
            benchmark(tmp, 12000);
            benchmark(tmp, 60000);
        }
        if (argc == 3 && std::string_view(argv[1]) == "--fixtures") {
            auto dir = localFile(argv[2]);
            if (!fs::is_directory(dir))
                throw std::runtime_error("Use an existing fixture directory");
            hierarchy().save(dir / "hierarchy.glb");
            skin().save(dir / "skin.glb");
            morph().save(dir / "morph.glb");
        }
#endif
        std::cout << checks << " model animation checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << "After " << checks << " animation checks: " << e.what() << '\n';
        return 1;
    }
}
