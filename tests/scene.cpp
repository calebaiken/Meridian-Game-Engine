#include "engine/scene.hpp"
#include "engine/assets.hpp"
#include "engine/files.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <cmath>
#include <limits>

using namespace meridian;
static void expect(bool x, const char* message) {
    if (!x)
        throw std::runtime_error(message);
}
static void reject(const std::string& text) {
    try {
        parseScene(text);
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error("Accepted bad scene: " + text);
}
static void fieldDocuments() {
    expect(parseScene(R"({"version":1,"entities":[]})").fields.empty(), "Legacy scenes start without fields");
    auto s = parseScene(R"({"version":1,"entities":[{"id":3}],"fields":[
        {"id":3},{"id":1,"kind":"radial","strength":-2.25,"center":[1,2,3],"radius":5,"feather":0.2},
        {"id":2,"kind":"directional","mask":0,"start":3.125,"propagationSpeed":5,"rise":0.25},
        {"id":2147483647,"kind":"vortex","direction":[1,-2,3],"enabled":false,
         "speedLimit":0.03,"response":0.5,"accelerationLimit":250,"softening":0.3}]})");
    expect(s.fields.size() == 4 && s.fields[0] == ForceField{3} && s.fields[1].kind == FieldKind::Radial &&
               s.fields[2].kind == FieldKind::Directional && s.fields[3].kind == FieldKind::Vortex,
           "Field kinds, defaults and independent IDs");
    auto canonical = serializeScene(s);
    expect(canonical.find("\"fields\"") != std::string::npos && parseScene(canonical).fields == s.fields &&
               !s.fields[3].enabled && s.fields[1].strength == -2.25f && s.fields[2].start == 3.125f,
           "Force field round trip");
    for (const auto* invalid :
         {R"(null)", R"({})", R"([false])", R"([{}])", R"([{"id":1,"idTypo":4}])", R"([{"id":1.0}])",
          R"([{"id":1,"mask":-1}])", R"([{"id":2147483648}])", R"([{"id":1,"mask":0.5}])",
          R"([{"id":1},{"id":1,"enabled":false}])", R"([{"id":1,"kind":"warp"}])",
          R"([{"id":1,"enabled":0}])", R"([{"id":1,"center":[0,false,1]}])", R"([{"id":1,"strength":"3"}])",
          R"([{"id":1,"direction":[1,2]}])", R"([{"id":1,"radius":1e60}])", R"([{"id":1,"feather":11}])",
          R"([{"id":1,"mask":18446744073709551615}])"})
        reject(std::string(R"({"version":1,"entities":[],"fields":)") + invalid + "}");
    reject(R"({"version":1,"dimension":"2.5D","entities":[],"fields":[
               {"id":1,"kind":"directional","direction":[0,0,1]}]})");
    std::string boundary = R"({"version":1,"entities":[],"fields":[{"id":1})";
    for (int id = 2; id <= 64; ++id)
        boundary += ",{\"id\":" + std::to_string(id) + "}";
    expect(parseScene(boundary + "]}").fields.size() == 64, "64 authored field sources allowed");
    reject(boundary + ",{\"id\":65}]}");
}

static void sunDocuments() {
    const auto original = parseScene(R"({"version":1,"entities":[]})");
    expect(original.environment.sunDiameter == 0, "Unexpected legacy sun diameter");
    expect(serializeScene(original).find("\"sunDiameter\"") != std::string::npos,
           "Expanded scene must support a sun diameter patch");
    expect(sceneDocument(Scene(original)).find("\"sunDiameter\"") == std::string::npos,
           "Zero diameter changed a legacy scene document");
    const auto document = [](const char* value) {
        return std::string(R"({"version":1,"entities":[],"environment":{"sunDiameter":)") + value + "}}";
    };
    for (const char* value : {"0", "0.53", "5", "1.25e-2"}) {
        const Scene input = parseScene(document(value));
        const float angle = std::stof(value);
        expect(input.environment.sunDiameter == angle, "Wrong sun diameter");
        expect(parseScene(sceneDocument(Scene(input))).environment.sunDiameter == angle,
               "Sun diameter lost on compact save");
        expect(parseScene(serializeScene(input)).environment.sunDiameter == angle,
               "Sun diameter lost on expanded save");
    }
    for (const char* value :
         {"-0.0001", "-1e-60", "1e-60", "5.00000001", "1e60", "null", "true", R"("0.53")", "{}", "[]"})
        reject(document(value));
}

static void transformTracks() {
    Entity moving;
    moving.id = 1;
    moving.position = {8, 6, 4};
    moving.rotation = {720, -360, 180};
    moving.size = {3, 4, 2};
    setTransformKey(moving, 5.00005f, true);
    setTransformKey(moving, 5);
    moving.position = {};
    moving.rotation = {};
    moving.size = {1, 1, 1};
    setTransformKey(moving, 1);
    moving.position.x = -4;
    setTransformKey(moving, 7, true);
    moving.position.x = 123;
    moving.velocity.y = 9;
    expect(moving.keys.size() == 3 && moving.keys[0].time == 1 && moving.keys[1].time == 5 &&
               !moving.keys[1].cut && moving.keys[2].cut,
           "Sorted transform keys and replacement tolerance");
    Entity untracked;
    untracked.id = 2;
    untracked.position.z = -21;
    Entity single;
    single.id = 3;
    single.rotation.y = 47;
    setTransformKey(single, 3);
    single.rotation.y = 0;
    Scene source;
    source.entities = {moving, untracked, single};
    const auto text = serializeScene(source);
    auto preview = parseScene(text);
    expect(serializeScene(preview) == text, "Transform key JSON round trip");
    const auto& e = preview.entities[0];
    sampleTransforms(preview, 0);
    expect(e.position.x == 0 && preview.entities[2].rotation.y == 47, "Hold first pose and single key");
    sampleTransforms(preview, 2);
    expect(e.position.x == 1.25f && e.rotation.x == 112.5f && e.size.y == 1.46875f,
           "Smooth transform interpolation");
    sampleTransforms(preview, 3);
    expect(e.rotation.x == 360 && e.rotation.y == -180 && e.rotation.z == 90 && e.size.x == 2,
           "Preserve unwrapped Euler rotations and full extents");
    sampleTransforms(preview, 6.999f);
    expect(e.position.x == 8 && e.rotation.x == 720, "Hold pose before cut");
    sampleTransforms(preview, 7);
    expect(e.position.x == -4 && e.size.x == 1, "Exact cut time");
    sampleTransforms(preview, 8);
    expect(e.position.x == -4 && preview.entities[2].rotation.y == 47, "Hold last pose");
    sampleTransforms(preview, 3);
    expect(e.position.x == 4 && e.velocity.y == 9 && preview.entities[1].position.z == -21 &&
               e.keys[1].rotation.x == 720 && source.entities[0].position.x == 123,
           "Scrubbing preserves source, velocity, untracked entities and keys");
    bool badTime = false;
    try {
        setTransformKey(moving, std::numeric_limits<float>::quiet_NaN());
    } catch (const std::exception&) {
        badTime = true;
    }
    expect(badTime && moving.keys.size() == 3, "Reject invalid time before insertion");
    reject(R"({"version":1,"entities":[{"id":1,"keys":[{"time":-1}]}]})");
    reject(R"({"version":1,"duration":2,"entities":[{"id":1,"keys":[{"time":3}]}]})");
    reject(R"({"version":1,"entities":[{"id":1,"keys":[{"time":1},{"time":1}]}]})");
    reject(R"({"version":1,"entities":[{"id":1,"keys":[{"time":2},{"time":1}]}]})");
    reject(R"({"version":1,"entities":[{"id":1,"keys":[{"size":[1,0,1]}]}]})");
    reject(R"({"version":1,"entities":[{"id":1,"keys":[{"rotation":[1,2]}]}]})");
    reject(R"({"version":1,"entities":[{"id":1,"keys":[{"cut":1}]}]})");
    reject(R"({"version":1,"entities":[{"id":1,"keys":[{"typo":1}]}]})");
}
static void glb(const fs::path& path) {
    const float v[] = {-2, -1, 0, 2, -1, 0, 0, 1, 0};
    std::string json =
        R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":36}],"bufferViews":[{"buffer":0,"byteLength":36}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","max":[2,1,0],"min":[-2,-1,0]}],"meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],"nodes":[{"mesh":0,"translation":[5,4,3]}],"scenes":[{"nodes":[0]}],"scene":0})";
    while (json.size() % 4)
        json += ' ';
    uint32_t h[] = {0x46546c67, 2, uint32_t(28 + json.size() + sizeof(v)), uint32_t(json.size()), 0x4e4f534a};
    uint32_t b[] = {sizeof(v), 0x004e4942};
    std::ofstream f(path, std::ios::binary);
    f.write((char*)h, sizeof(h));
    f << json;
    f.write((char*)b, sizeof(b));
    f.write((char*)v, sizeof(v));
    f.close();
}
int main() {
    try {
        sunDocuments();
        transformTracks();
        Scene s;
        for (auto d : {Dimension::Flat, Dimension::Layered, Dimension::Space}) {
            s.dimension = d;
            s.camera = defaultCamera(d);
            for (int i = 0; i < 6; i++) {
                s.style = Style(i);
                auto data = serializeScene(s);
                expect(serializeScene(parseScene(data)) == data, "Round trip");
            }
        }
        fieldDocuments();
        reject("{}");
        auto sparse = parseScene(R"({"version":1,"entities":[{"id":2147483647},{"id":1}]})");
        expect(nextId(sparse) == 2, "Recover a free ID at the integer limit");
        reject(R"({"entities":[{"id":1},{"id":1}],"version":1})");
        reject(R"({"entities":[{"id":1,"body":"oops"}],"version":1})");
        reject(R"({"entities":[{"id":1,"size":[1,0,2]}],"version":1})");
        reject(R"({"entities":[],"physics":{"hz":120.1},"version":1})");
        reject(R"({"entities":[],"version":1,"physics":{"graviity":[1,2,3]}})");
        reject(R"({"entities":[],"version":1,"renderScale":0.0})");
        reject(R"({"version":1,"entities":[{"id":1,"category":0}]})");
        reject(R"({"version":1,"entities":[{"id":1,"mask":4294967295}]})");
        reject(R"({"version":1,"entities":[{"id":1,"sensor":2}]})");
        reject(R"({"version":1,"entities":[],"environment":{"skyGain":-1}})");
        reject(R"({"version":1,"entities":[{"id":1,"material":12}]})");
        Camera b = s.camera;
        b.position.x += 5;
        setKey(s, 2, b);
        setKey(s, 0, s.camera);
        expect(std::abs(sampleCamera(s, 1).position.x - s.camera.position.x - 2.5f) < .001f, "Interpolation");
        setKey(s, 2, b, true);
        expect(sampleCamera(s, 1.999f).position.x == s.camera.position.x, "Cut before");
        expect(sampleCamera(s, 2).position.x == b.position.x && s.keys.size() == 2, "Cut at");
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto folder = fs::current_path() / ("meridian-test-" + std::to_string(stamp));
        expect(fs::create_directory(folder), "Test directory");
        const auto assets = folder / nativePath("素材");
        expect(fs::create_directory(assets), "Asset directory");
        const auto asset = assets / nativePath("trial Δ.glb"), scene = folder / nativePath("δοκιμή.meridian");
        expect(hasExtension(asset, ".GlB") && !hasExtension(scene, ".glb") &&
                   !hasExtension(nativePath("suffix.glb.bak"), ".glb"),
               "Case-insensitive format suffix");
        glb(asset);
        auto model = loadModel(utf8(asset.native()));
        expect(model.meshes.size() == 1 && model.meshes[0].indices.size() == 3 && model.size.x == 4 &&
                   model.size.y == 2,
               "GLB size");
        expect(model.meshes[0].vertices[0].position.x == -.5f, "GLB normalized");
        Entity e;
        e.id = 1;
        e.shape = Shape::Model;
        e.path = utf8(asset.native());
        setTransformKey(e, 0);
        s.entities.push_back(e);
        const auto filename = utf8(scene.native());
        saveScene(s, filename);
        auto copy = loadScene(filename);
        expect(serializeScene(s) == serializeScene(copy), "UTF8 round trip and paths");
        expect(referencesAsset(copy, e.path) && !referencesAsset(copy, filename), "Asset path identity");
        const auto before = readBytes(filename, maxSceneBytes);
        expect(std::string(before.begin(), before.end()).find("素材/trial Δ.glb") != std::string::npos,
               "Portable relative path in scene document");
        bool refused = false;
        try {
            saveScene(s, filename, true, before.size() - 1);
        } catch (const std::runtime_error&) {
            refused = true;
        }
        expect(refused && readBytes(filename, maxSceneBytes) == before,
               "Oversize save must preserve old bytes");
        saveScene(s, filename, true, before.size());
        expect(readBytes(filename, maxSceneBytes) == before, "Exact scene budget");
        Scene crowded;
        crowded.entities.resize(100000);
        for (uint32_t i = 0; i < crowded.entities.size(); ++i)
            crowded.entities[i].id = i + 1;
        crowded.entities.front().keys.push_back({});
        crowded.entities.back().name = "Δ";
        crowded.entities.back().angularVelocity.z = 123.4567f;
        crowded.entities[42].light.kind = LightKind::Point;
        crowded.materials.push_back({17, "Linen"});
        crowded.entities[42].material = 17;
        crowded.entities[42].category = 8;
        crowded.entities[42].mask = 15;
        crowded.entities[42].sensor = true;
        crowded.fields.push_back({71, FieldKind::Directional});
        crowded.fields.back().rise = 0.125f;
        saveScene(crowded, filename);
        const auto bytes = fs::file_size(scene);
        expect(bytes < 3u * 1024 * 1024, "Default entities should stay compact");
        const auto restored = loadScene(filename);
        expect(restored.fields == crowded.fields, "Compact file restores omitted field defaults");
        expect(restored.entities[42].category == 8 && restored.entities[42].mask == 15 &&
                   restored.entities[42].sensor,
               "Collision filters survived serialization");
        expect(restored.entities.size() == 100000 && restored.entities[42].material == 17 &&
                   restored.entities[42].light.kind == LightKind::Point &&
                   restored.entities.front().keys.size() == 1 && restored.entities.back().id == 100000 &&
                   restored.entities.back().name == "Δ" &&
                   restored.entities.back().angularVelocity.z == 123.4567f,
               "Maximum entity scene must reload with keys and overrides");
        std::cout << "100,000-object scene saved and loaded in " << bytes << " bytes.\n";
        fs::remove(asset);
        fs::remove(assets);
        fs::remove(scene);
        fs::remove(folder);
        std::cout << "Scene round trips, transform tracks, invalid input, cuts, interpolation, asset paths "
                     "and GLB passed.\n";
    } catch (const std::exception& err) {
        std::cerr << err.what() << '\n';
        return 1;
    }
}
