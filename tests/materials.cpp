#include "engine/assets.hpp"
#include "engine/files.hpp"
#include "engine/renderer.hpp"
#include "vendor/json.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <cmath>
#include <iostream>
#include <string_view>

using namespace meridian;
using json = nlohmann::json;
using Microsoft::WRL::ComPtr;
namespace {
int checks = 0;
void expect(bool ok, const char* description) {
    if (!ok)
        throw std::runtime_error(description);
    ++checks;
}
using Pixel = std::array<uint8_t, 4>;
Image solid(Pixel v) {
    return {1, 1, std::vector<uint8_t>(v.begin(), v.end())};
}
struct Bundle {
    json root = {{"asset", {{"version", "2.0"}}},
                 {"nodes", {{{"mesh", 0}}}},
                 {"scenes", {{{"nodes", {0}}}}},
                 {"scene", 0}};
    std::vector<uint8_t> payload;
    json attributes;
    int add(const void* data, size_t count) {
        auto& views = root["bufferViews"];
        views.push_back({{"buffer", 0}, {"byteOffset", payload.size()}, {"byteLength", count}});
        auto p = static_cast<const uint8_t*>(data);
        payload.insert(payload.end(), p, p + count);
        while (payload.size() % 4)
            payload.push_back(0);
        return int(views.size()) - 1;
    }
    int texture(Image image) {
        auto data = encodePNG(image);
        int idx = add(data.data(), data.size());
        auto& images = root["images"];
        images.push_back({{"bufferView", idx}, {"mimeType", "image/png"}});
        int index = int(images.size()) - 1;
        root["textures"].push_back({{"source", index}});
        return index;
    }
    void stream(const char* key, int components, const std::vector<float>& v) {
        int view = add(v.data(), v.size() * 4);
        auto& accessors = root["accessors"];
        accessors.push_back({{"bufferView", view},
                             {"count", v.size() / components},
                             {"componentType", 5126},
                             {"type", "VEC" + std::to_string(components)}});
        attributes[key] = int(accessors.size()) - 1;
    }
    Bundle(bool tangent = true) {
        stream("POSITION", 3, {-1, 1, 0, -1, -1, 0, 1, 1, 0, 1, 1, 0, -1, -1, 0, 1, -1, 0});
        root["accessors"][0]["min"] = {-1, -1, 0};
        root["accessors"][0]["max"] = {1, 1, 0};
        stream("NORMAL", 3, {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1});
        stream("TEXCOORD_0", 2, {0, 0, 0, 1, 1, 0, 1, 0, 0, 1, 1, 1});
        stream("TEXCOORD_1", 2, {1, 0, 1, 1, 0, 0, 0, 0, 1, 1, 0, 1});
        if (tangent)
            stream("TANGENT", 4,
                   {1, 0, 0, -1, 1, 0, 0, -1, 1, 0, 0, -1, 1, 0, 0, -1, 1, 0, 0, -1, 1, 0, 0, -1});
    }
    void write(const fs::path& path, const json& material) {
        root["buffers"] = {{{"byteLength", payload.size()}}};
        root["materials"] = json::array({material});
        root["meshes"] = {{{"primitives", {{{"attributes", attributes}, {"material", 0}}}}}};
        writeDocument(path);
    }
    void writeDocument(const fs::path& path) {
        auto doc = root.dump();
        while (doc.size() % 4)
            doc += " ";
        uint32_t h[] = {0x46546c67, 2, uint32_t(28 + doc.size() + payload.size()), uint32_t(doc.size()),
                        0x4e4f534a};
        uint32_t b[] = {uint32_t(payload.size()), 0x004e4942};
        std::ofstream f(path, std::ios::binary);
        f.write((char*)h, sizeof(h));
        f << doc;
        f.write((char*)b, sizeof(b));
        f.write((char*)payload.data(), payload.size());
        if (!f)
            throw std::runtime_error("Writing temporary GLB");
    }
};
void materialExtensions(const fs::path& file) {
    const auto path = utf8(file.wstring());
    Bundle glb;
    const int texture = glb.texture(solid({16, 32, 64, 255}));
    json map = {{"index", texture},
                {"extensions", {{"KHR_texture_transform", {{"offset", {.25, .5}}, {"texCoord", 1}}}}}};
    json material = {{"pbrMetallicRoughness", {{"baseColorTexture", map}, {"metallicFactor", .25}}},
                     {"emissiveFactor", {.5, .25, 0}},
                     {"extensions",
                      {{"KHR_materials_emissive_strength", {{"emissiveStrength", 4}}},
                       {"KHR_materials_clearcoat", {{"clearcoatFactor", .75}}}}}};
    glb.root["extensionsUsed"] = {"KHR_texture_transform", "KHR_materials_emissive_strength",
                                  "KHR_materials_clearcoat"};
    glb.root["extensionsRequired"] = {"KHR_texture_transform", "KHR_materials_emissive_strength"};
    glb.write(file, material);
    const auto model = loadModel(path);
    const auto& surface = model.meshes.at(0).material;
    const auto& base = surface.maps[Base];
    expect(base.image && base.channel == 1 && base.u.z == .25f && base.v.z == .5f,
           "Required texture transform did not override the UV channel");
    expect(surface.emissive.x == 2 && surface.emissive.y == 1 && surface.metallic == .25f,
           "Optional clearcoat dropped core PBR or emissive strength");
    glb.root["extensionsRequired"].push_back("KHR_materials_clearcoat");
    glb.write(file, material);
    bool named = false;
    try {
        loadModel(path);
    } catch (const std::runtime_error& error) {
        named = std::string_view(error.what()).find("KHR_materials_clearcoat") != std::string_view::npos;
    }
    expect(named, "Unsupported required PBR extension was accepted or left unnamed");
    glb.root.erase("extensionsRequired");
    material["emissiveFactor"] = {1.25, 0, 0};
    glb.write(file, material);
    bool rejected = false;
    try {
        loadModel(path);
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    expect(rejected, "Out-of-range emissive factor accepted");
}
void atlasPreview(Renderer& r, ID3D11DeviceContext* context, const fs::path& folder) {
    const auto path = utf8((folder / L"sheet.png").wstring());
    savePNG(Image{2, 1, {255, 0, 0, 255, 0, 0, 255, 255}}, path);
    int w = 42, h = 17;
    expect(imageDimensions(path, w, h) && w == 2 && h == 1, "Header-only sheet dimensions");
    for (const auto& invalid : {std::string(), path + ".missing", path + '\0' + "ignored",
                                utf8(folder.wstring()), std::string("\xff")}) {
        w = 42;
        h = 17;
        expect(!imageDimensions(invalid, w, h) && !w && !h, "Invalid image header returned a grid");
    }
    expect(!Renderer().spriteView(path, w, h) && !w && !h, "Uninitialized renderer returned a preview");
    expect(!r.spriteView(path, w, h) && !w && !h, "A preview request implicitly loaded an asset");
    Scene s;
    s.dimension = Dimension::Flat;
    s.style = Style::Clean;
    s.camera = defaultCamera(s.dimension);
    s.spriteClips.push_back({1, "Sheet", 2, 1, 12});
    auto& e = s.entities.emplace_back();
    e.id = 11;
    e.shape = Shape::Sprite;
    e.size = {5, 5, 1};
    e.path = path;
    e.color = {1, 1, 1};
    e.spriteClip = 1;

    const auto center = [&] {
        r.draw(s, 32, 32, false);
        expect(r.warning().empty() && r.pick(s, .5f, .5f) == e.id, "Sprite preview fixture failed");
        const auto p = r.pixels();
        const size_t k = (16 * 32 + 16) * 4;
        return Pixel{p[k], p[k + 1], p[k + 2], p[k + 3]};
    };
    e.position.x = 2000;
    r.draw(s, 32, 32, false);
    const auto before = r.pixels();
    expect(!r.spriteView(path, w, h) && !r.stats().assetLoads, "Culled sprite should not load implicitly");
    for (const auto& invalid : {std::string(), path + ".missing"}) {
        bool rejected = false;
        try {
            r.prepareSprite(invalid);
        } catch (const std::runtime_error&) {
            rejected = true;
        }
        expect(rejected && !r.spriteView(invalid, w, h) && !w && !h, "Invalid sheet primed the cache");
    }
    r.prepareSprite(path);
    ComPtr<ID3D11ShaderResourceView> early = r.spriteView(path, w, h);
    expect(early && w == 2 && h == 1 && !r.stats().assetLoads && !r.stats().assetBytes &&
               before == r.pixels() && !r.pick(s, .5f, .5f),
           "Explicit sheet load disturbed the last render");
    r.prepareSprite(path);
    e.position.x = 0;
    const auto red = center();
    expect(early.Get() == r.spriteView(path, w, h) && !r.stats().assetLoads,
           "Draw reloaded a prepared sheet");
    expect(red[0] >= 250 && red[1] < 2 && red[2] < 2, "Wrong initial sprite color");
    const auto bytes = r.stats().assetBytes;
    ComPtr<ID3D11ShaderResourceView> preview = r.spriteView(path, w, h);
    expect(preview && w == 2 && h == 1 && bytes, "Preview lost the original sheet dimensions");
    expect(preview.Get() == r.spriteView(path, w, h), "Repeated preview request allocated another view");
    D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
    preview->GetDesc(&desc);
    expect(desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM && desc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D &&
               desc.Texture2D.MostDetailedMip == 0 && desc.Texture2D.MipLevels == 1,
           "Editor preview needs the original encoded colors at mip zero");

    // Modify exactly one texel of this disposable preview fixture through the
    // editor view. The renderer sees it only if the views share GPU storage.
    ComPtr<ID3D11Resource> original;
    preview->GetResource(&original);
    const D3D11_BOX first{0, 0, 0, 1, 1, 1};
    const Pixel green{0, 255, 0, 255};
    context->UpdateSubresource(original.Get(), 0, &first, green.data(), 4, 0);
    const auto live = center();
    expect(live[1] >= 250 && live[0] < 2 && live[2] < 2, "Editor preview duplicated the sheet texture");
    expect(!r.stats().assetLoads && bytes == r.stats().assetBytes, "Sheet preview changed GPU asset usage");
    r.reloadAsset(path);
    expect(!r.spriteView(path, w, h) && !w && !h, "Stale preview survived asset reload");
    expect(center() == red && r.stats().assetLoads == 1, "Reload failed to restore the on-disk sheet");
    auto* renewed = r.spriteView(path, w, h);
    expect(renewed && renewed != preview.Get(), "Reuse of the stale preview on reimport");
    ComPtr<ID3D11Resource> reloaded;
    renewed->GetResource(&reloaded);
    expect(original.Get() != reloaded.Get(), "Old retained preview changed across reimport");
    // The active material can substitute a layout different from e.path.
    // Check the actual bound color map and avoid loading an extra sprite.
    const auto overridePath = utf8((folder / L"override.png").wstring());
    savePNG(Image{3, 1, {0, 0, 255, 255, 0, 255, 0, 255, 255, 0, 0, 255}}, overridePath);
    s.spriteClips[0].columns = 3;
    e.material = 1;
    s.materials.push_back(SurfaceMaterial{1, "Color override"});
    s.materials[0].albedo = overridePath;
    s.materials[0].unlit = true;
    expect(center()[2] >= 250 && r.stats().mapLoads == 1, "Active color sheet did not override the original");
    const auto occupied = r.stats().assetBytes;
    ComPtr<ID3D11ShaderResourceView> color = r.spriteView(overridePath, w, h);
    expect(color && w == 3 && h == 1, "Color map dimensions are unavailable to the sheet editor");
    ComPtr<ID3D11Resource> bound;
    color->GetResource(&bound);
    context->UpdateSubresource(bound.Get(), 0, &first, green.data(), 4, 0);
    expect(center()[1] >= 250 && !r.stats().mapLoads && !r.stats().assetLoads &&
               r.stats().assetBytes == occupied && r.spriteView(overridePath, w, h) == color.Get(),
           "Color map preview duplicated a resident image");
    r.reloadAsset(overridePath);
    expect(!r.spriteView(overridePath, w, h) && !w && !h, "Color map reload retained an old view");
    expect(center()[2] >= 250 && r.stats().mapLoads == 1, "Color override failed to reload");
    r.clearAssets();
    expect(!r.spriteView(path, w, h) && !w && !h, "Preview remained cached across project close");
    ComPtr<ID3D11Resource> retained;
    preview->GetResource(&retained);
    expect(retained.Get() == original.Get(), "Preview held by the UI was invalidated mid-frame");
}
void modelLayers(Renderer& r, const fs::path& folder) {
    // Two independent primitives occupy the same projected area. Submit the
    // red front part before the blue rear part, so painter order alone fails.
    Bundle glb;
    auto& doc = glb.root;
    doc["buffers"] = {{{"byteLength", glb.payload.size()}}};
    doc["nodes"] = {{{"mesh", 0}, {"translation", {0, 0, .5}}}, {{"mesh", 1}, {"translation", {0, 0, -.5}}}};
    doc["scenes"][0]["nodes"] = {0, 1};
    for (int i = 0; i < 2; ++i) {
        doc["materials"].push_back(
            {{"doubleSided", true}, {"pbrMetallicRoughness", {{"baseColorFactor", {1 - i, 0, i, 1}}}}});
        doc["meshes"].push_back({{"primitives", {{{"attributes", glb.attributes}, {"material", i}}}}});
    }
    const auto file = folder / L"layer.glb";
    glb.writeDocument(file);
    Scene s;
    s.dimension = Dimension::Flat;
    s.camera = defaultCamera(s.dimension);
    s.style = Style::Clean;
    Entity model;
    model.id = 1;
    model.shape = Shape::Model;
    model.path = utf8(file.wstring());
    model.size = {2, 2, 2};
    model.color = {1, 1, 1};
    auto checkLayer = [&](uint32_t id, int red, int green, bool hasModel = true) {
        r.draw(s, 64, 64, false);
        const auto image = r.pixels();
        const int k = 4 * (32 * 64 + 32);
        expect(r.warning().empty() && r.pick(s, .5f, .5f) == id, "Flat model layer picked the wrong object");
        expect(std::abs(int(image[k]) - red) <= 2 && std::abs(int(image[k + 1]) - green) <= 2 &&
                   image[k + 2] <= 2,
               "Incorrect depth between model parts or adjacent layers");
        expect(r.stats().targetBytes == 64ull * 64 * (hasModel ? 16 : 12), "Flat model depth allocation");
    };
    s.entities.push_back(model);
    checkLayer(1, 255, 0);
    model.id = 2;
    model.position.z = 3;
    model.color = {.5f, 1, 1};
    s.entities.push_back(model);
    checkLayer(2, 128, 0);
    Entity card;
    card.shape = Shape::Plane;
    card.id = 3;
    card.position.z = 7;
    card.color = {0, 1, 0};
    s.entities.push_back(card);
    checkLayer(3, 0, 255);
    std::swap(s.entities[1], s.entities[2]);
    checkLayer(2, 128, 0);
    s.entities[0].enabled = s.entities[2].enabled = false;
    checkLayer(3, 0, 255, false);
    r.clearAssets();
}
void test(Renderer& r, const fs::path& folder) {
    auto png = utf8((folder / L"map.png").wstring());
    Image pattern{2, 1, {255, 0, 0, 255, 0, 0, 255, 127}};
    savePNG(pattern, png);
    expect(loadImage(png).rgba == pattern.rgba, "PNG alpha, channel order or lossless round trip");
    bool collision = false;
    try {
        savePNG(solid({0, 0, 0, 0}), png);
    } catch (...) {
        collision = true;
    }
    expect(collision && loadImage(png).rgba == pattern.rgba, "Existing PNG replaced");
    Scene scene;
    scene.camera.position = {0, 0, -3};
    scene.environment.intensity = 0;
    scene.environment.ambient = 0;
    scene.environment.shadows = false;
    scene.environment.background = {0, 0, 0};
    auto& e = scene.entities.emplace_back();
    auto file = folder / L"model.glb";
    materialExtensions(file);
    e.id = 27;
    e.path = utf8(file.wstring());
    e.color = {1, 1, 1};
    e.shape = Shape::Model;
    e.metallic = 0;
    e.roughness = 1;
    e.size = {2, 2, .001f};
    Bundle glb;
    int base = glb.texture(solid({128, 64, 32, 64}));
    int normal = glb.texture(solid({250, 128, 165, 255}));
    int orm = glb.texture(solid({0, 128, 255, 255}));
    int glow = glb.texture(solid({16, 248, 8, 255}));
    int split = glb.texture(pattern);
    json pbr = {{"baseColorTexture", {{"index", base}}}, {"metallicFactor", 0}};
    json m = {{"pbrMetallicRoughness", pbr}, {"extensions", {{"KHR_materials_unlit", json::object()}}}};
    auto render = [&](const json& material, int x = 64) {
        glb.write(file, material);
        r.clearAssets();
        r.draw(scene, 128, 128, false);
        if (!r.warning().empty())
            throw std::runtime_error(r.warning());
        auto p = r.pixels();
        Pixel at;
        std::copy_n(&p[(64 * 128 + x) * 4], 4, at.data());
        return at;
    };
    glb.root["extensionsUsed"] = {"KHR_materials_unlit"};
    glb.root["extensionsRequired"] = {"KHR_materials_unlit"};
    auto pixel = render(m);
    glb.root.erase("extensionsRequired");
    glb.root.erase("extensionsUsed");
    expect(std::abs(pixel[0] - 128) <= 1 && std::abs(pixel[1] - 64) <= 1 && std::abs(pixel[2] - 32) <= 1 &&
               r.pick(scene, .5f, .5f) == e.id,
           "Opaque GLB base texture sRGB, culling or ignored alpha");
    m["alphaMode"] = "MASK";
    render(m);
    expect(!r.pick(scene, .5f, .5f), "Mask omitted from object ID pass");
    m["alphaCutoff"] = .2;
    pixel = render(m);
    expect(r.pick(scene, .5f, .5f) == e.id && std::abs(pixel[0] - 128) <= 1,
           "Alpha threshold or binary mask");
    m["alphaMode"] = "BLEND";
    pixel = render(m);
    expect(pixel[0] > 15 && pixel[0] < 110 && r.pick(scene, .5f, .5f) == e.id, "BLEND coverage");
    m["alphaMode"] = "OPAQUE";
    m["pbrMetallicRoughness"]["baseColorTexture"] = {{"index", split}, {"texCoord", 1}};
    // Put sample (40.5,64.5) exactly on the center of texel 1. This is a
    // two-texel texture and even a small offset causes bilinear mixing.
    scene.camera.fov = 2.f * std::atan(128.f / (4.f * 23.5f * 3.f)) * 180.f / 3.14159265f;
    auto blue = render(m, 40);
    std::cout << "UV1 sample " << int(blue[0]) << ' ' << int(blue[1]) << ' ' << int(blue[2]) << '\n';
    expect(blue[2] > 240 && blue[0] < 12, "Second UV channel");
    m["pbrMetallicRoughness"]["baseColorTexture"]["extensions"] = {
        {"KHR_texture_transform", {{"offset", {.5, 0}}}}};
    pixel = render(m, 40);
    expect(pixel[0] > 240 && pixel[2] < 12, "Affine UV texture transform");
    m = {{"pbrMetallicRoughness", {{"metallicFactor", 0}}},
         {"emissiveFactor", {.5, .5, .5}},
         {"emissiveTexture", {{"index", glow}}},
         {"extensions", {{"KHR_materials_emissive_strength", {{"emissiveStrength", 4}}}}}};
    pixel = render(m);
    expect(pixel[1] > 220 && pixel[0] < 30 && pixel[2] < 25,
           "Emissive texture or KHR_materials_emissive_strength");
    m = {{"pbrMetallicRoughness", {{"metallicFactor", 0}}}};
    scene.environment.intensity = 2;
    scene.environment.sun = {1, 0, -.03f};
    auto flat = render(m);
    m["normalTexture"] = {{"index", normal}};
    auto raised = render(m);
    expect(raised[0] > flat[0] + 80, "Tangent-space normal under grazing illumination");
    m["normalTexture"]["scale"] = 0;
    auto smooth = render(m);
    expect(std::abs(smooth[0] - flat[0]) < 2, "Normal scale zero must remove perturbation");
    m.erase("normalTexture");
    scene.environment.intensity = 0;
    scene.environment.ambient = 1;
    auto noAO = render(m);
    m["occlusionTexture"] = {{"index", orm}};
    auto ao = render(m);
    expect(noAO[0] > ao[0] + 75, "Red AO channel failed to attenuate indirect light");
    m["occlusionTexture"]["strength"] = 0;
    auto noStrength = render(m);
    expect(std::abs(noAO[0] - noStrength[0]) <= 1, "AO strength zero");
    m["pbrMetallicRoughness"] = {{"metallicFactor", 1}, {"metallicRoughnessTexture", {{"index", orm}}}};
    auto metal = render(m);
    expect(std::abs(metal[0] - noAO[0]) > 5, "Metallic-roughness response");
    auto model = loadModel(e.path);
    const auto& mat = model.meshes[0].material;
    expect(mat.maps[MetalRough].image == mat.maps[Occlusion].image, "Identical texture decoded twice");
    auto& v = model.meshes.front().vertices.front();
    expect(v.tangent.x > .99f && v.handedness == 1 && v.normal.z < -.99f,
           "Tangent frame handedness after Z reflection");
    auto resident = r.stats().assetBytes;
    expect(resident > 0, "GPU payload count");
    e.position.x = 200;
    r.draw(scene, 128, 128, false);
    e.position.x = 0;
    r.draw(scene, 128, 128, false);
    expect(r.stats().assetLoads == 0 && r.stats().assetBytes == resident, "Camera edge asset thrashing");
    glb = Bundle(false);
    glb.stream("COLOR_0", 3, {0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0});
    pixel = render({{"extensions", {{"KHR_materials_unlit", json::object()}}}});
    expect(pixel[1] > 252 && pixel[0] < 3 && pixel[2] < 3, "Vertex color or vec3 alpha");
    auto generated = loadModel(e.path);
    auto& t = generated.meshes.front().vertices.front();
    expect(t.handedness == 1 && t.tangent.x > .99f && std::abs(t.tangent.z) < .001f,
           "Fallback tangent basis");
    scene.camera.position.z = 3;
    render(json::object());
    expect(!r.pick(scene, .5f, .5f), "GLB backface incorrectly rendered");
    render({{"doubleSided", true}});
    expect(r.pick(scene, .5f, .5f) == e.id, "Two-sided GLB discarded");
}
} // namespace
int main(int argc, char** argv) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 1;
    int code = 0;
    auto dir = fs::temp_directory_path() / (L"meridian-maps-" + std::to_wstring(GetCurrentProcessId()));
    if (!fs::create_directory(dir))
        return 1;
    try {
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> ctx;
        bool software = argc > 1 && std::string_view(argv[1]) == "--warp";
        auto init = [&](auto type) {
            return D3D11CreateDevice(nullptr, type, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                     device.ReleaseAndGetAddressOf(), nullptr, ctx.ReleaseAndGetAddressOf());
        };
        if (software || FAILED(init(D3D_DRIVER_TYPE_HARDWARE))) {
            software = true;
            if (FAILED(init(D3D_DRIVER_TYPE_WARP)))
                throw std::runtime_error("D3D unavailable");
        }
        Renderer renderer;
        renderer.init(device.Get(), ctx.Get());
        atlasPreview(renderer, ctx.Get(), dir);
        modelLayers(renderer, dir);
        test(renderer, dir);
        std::cout << checks << " material and image checks passed (" << (software ? "WARP" : "hardware")
                  << ")\n";
    } catch (const std::exception& e) {
        std::cerr << "After " << checks << " checks: " << e.what() << '\n';
        code = 1;
    }
    for (const auto& file : {dir / L"sheet.png", dir / L"override.png", dir / L"layer.glb", dir / L"map.png",
                             dir / L"model.glb", dir}) {
        std::error_code ec;
        fs::remove(file, ec);
        if (ec) {
            std::cerr << "Test fixture cleanup failed for " << file.filename() << " (" << ec.value() << ")\n";
            code = 1;
        }
    }
    CoUninitialize();
    return code;
}
