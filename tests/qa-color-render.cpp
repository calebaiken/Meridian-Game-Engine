#include "rig-fixtures.hpp"
#include "engine/renderer.hpp"
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <array>
#include <cstring>
#include <string_view>
#include <utility>

using namespace meridian;
namespace {
using Microsoft::WRL::ComPtr;
using rigchecks::Builder;
using rigchecks::expect;
using rigchecks::Json;
using Color = std::array<float, 4>;
using Pixels = std::vector<uint8_t>;
constexpr int width = 384, height = 256;
constexpr int cx = width / 2, cy = height / 2;
constexpr Color black{}, endColor{1, .5f, .75f, 1};
constexpr Vec3 tint{192.f / 255, 224.f / 255, 208.f / 255};
constexpr uint32_t modelId = 0x70000001u, groundId = 906;
constexpr int panels[]{cx - 64, cx, cx + 64};
enum Take { Ramp, Steps, Hermite, I8, U8, I16, U16, Motion, Twin };
int frames = 0, comparisons = 0, ids = 0, failures = 0, maxDifference = 0;

Color ramp(float seconds) {
    return {seconds / 2, seconds / 4, seconds * .375f, seconds / 2};
}

// Identical initial factors on unrelated materials. In projection the outer
// two panels use material 1, the middle uses 0. Every reference is a separate
// static GLB with explicit factors, with no animation sampler or rig.
Builder plates(const char* alpha, Color outer, Color middle) {
    Builder b(false);
    b.data.clear();
    b.doc.erase("accessors");
    b.doc.erase("bufferViews");
    auto& parts = b.doc["meshes"][0]["primitives"];
    parts = Json::array();
    b.doc["extensionsUsed"] = {"KHR_materials_unlit"};
    const auto png = encodePNG({1, 1, {224, 160, 240, 204}});
    b.doc["images"] =
        Json::array({{{"bufferView", b.view(png.data(), png.size())}, {"mimeType", "image/png"}}});
    b.doc["textures"] = Json::array({{{"source", 0}}});
    for (const auto color : {middle, outer}) {
        Json mat = {
            {"pbrMetallicRoughness", {{"baseColorFactor", color}, {"baseColorTexture", {{"index", 0}}}}},
            {"alphaMode", alpha},
            {"doubleSided", true},
            {"extensions", {{"KHR_materials_unlit", Json::object()}}}};
        if (std::string_view(alpha) == "MASK")
            mat["alphaCutoff"] = .5;
        b.doc["materials"].push_back(mat);
    }
    constexpr std::array<uint8_t, 4> colors[]{
        {192, 224, 160, 191}, {255, 255, 255, 255}, {128, 96, 240, 255}};
    const auto coords = b.floats({0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1}, 2);
    for (int j = 0; j < 3; ++j) {
        const float x = (j - 1) * 2.f, l = x - .75f, r = x + .75f;
        const auto pos =
            b.floats({l, -.75f, 0, r, -.75f, 0, r, .75f, 0, l, -.75f, 0, r, .75f, 0, l, .75f, 0}, 3);
        b.doc["accessors"][pos]["min"] = {l, -.75f, 0};
        b.doc["accessors"][pos]["max"] = {r, .75f, 0};
        std::vector<uint8_t> vertex;
        for (int k = 0; k < 6; ++k)
            vertex.insert(vertex.end(), colors[j].begin(), colors[j].end());
        const int color = b.bytes(vertex, true);
        parts.push_back({{"material", j == 1 ? 0 : 1},
                         {"attributes", {{"POSITION", pos}, {"TEXCOORD_0", coords}, {"COLOR_0", color}}}});
    }
    return b;
}

void pointerTrack(Builder& b, Take index, int material, int output, const char* mode = "LINEAR") {
    auto& clip = b.doc["animations"][int(index)];
    clip["name"] = "Controls " + std::to_string(int(index));
    const auto times = b.floats(index == Steps ? rigchecks::Floats{0, 1, 2} : rigchecks::Floats{0, 2}, 1);
    b.doc["accessors"][times]["min"] = {0};
    b.doc["accessors"][times]["max"] = {2};
    auto& tracks = clip["samplers"];
    const std::string path =
        "/materials/" + std::to_string(material) + "/pbrMetallicRoughness/baseColorFactor";
    Json target = {{"path", "pointer"}, {"extensions", {{"KHR_animation_pointer", {{"pointer", path}}}}}};
    clip["channels"].push_back({{"sampler", tracks.size()}, {"target", target}});
    tracks.push_back({{"input", times}, {"output", output}, {"interpolation", mode}});
}
template <class Int> void normalizedTrack(Builder& b, Take index, int component) {
    constexpr Int peak = std::numeric_limits<Int>::max();
    constexpr Int keys[]{0, peak, 0, peak, peak, 0, Int(peak / 3), peak};
    const int view = b.view(keys, sizeof(keys));
    auto& streams = b.doc["accessors"];
    streams.push_back({{"bufferView", view},
                       {"componentType", component},
                       {"count", 2},
                       {"normalized", true},
                       {"type", "VEC4"}});
    pointerTrack(b, index, 1, int(streams.size()) - 1);
}
Builder moving(const char* alpha, Color initial = black) {
    auto b = plates(alpha, initial, initial);
    b.doc["extensionsUsed"].push_back("KHR_animation_pointer");
    const auto linear = b.floats({0, 0, 0, 0, 1, .5f, .75f, 1}, 4);
    pointerTrack(b, Ramp, 1, linear);
    pointerTrack(b, Steps, 0, b.floats({1, 0, .125f, .5f, .125f, 1, 0, .5f, 0, .125f, 1, 1}, 4), "STEP");
    const auto cubic = b.floats({0,    0,    0, 0, .125f, .25f, .875f, .5f,  .5f, -.5f, 4, -4,
                                 -.5f, .25f, 0, 0, .625f, .75f, .375f, .25f, 0,   0,    0, 0},
                                4);
    pointerTrack(b, Hermite, 1, cubic, "CUBICSPLINE");
    normalizedTrack<int8_t>(b, I8, 5120);
    normalizedTrack<uint8_t>(b, U8, 5121);
    normalizedTrack<int16_t>(b, I16, 5122);
    normalizedTrack<uint16_t>(b, U16, 5123);
    pointerTrack(b, Motion, 1, linear);
    b.track("", 0, "translation", {0, 2}, {0, 0, 0, .5f, 0, 0}, "LINEAR", Motion);
    pointerTrack(b, Twin, 1, linear);
    pointerTrack(b, Twin, 0, b.floats({1, .5f, .25f, 1, 0, 1, .75f, 1}, 4));
    return b;
}

Scene setup(const std::string& path) {
    Scene s;
    s.dimension = Dimension::Flat;
    s.style = Style::Clean;
    s.camera = {{0, 0, -8}, {}, 45, 8};
    s.environment.background = {};
    s.environment.shadows = false;
    Entity e;
    e.shape = Shape::Model;
    e.path = path;
    e.id = modelId;
    e.color = tint;
    e.size = {5.5f, 1.5f, .01f};
    s.entities.push_back(e);
    return s;
}
void overhead(Scene& s) {
    s.dimension = Dimension::Space;
    s.camera.view = CameraView::TopDown;
    s.entities.front().rotation.x = 90;
}
struct Device {
    ComPtr<ID3D11Device> gpu;
    ComPtr<ID3D11DeviceContext> context;
    Renderer renderer, reference;
    rigchecks::Temp files;
    explicit Device(std::string_view option) {
        ComPtr<IDXGIAdapter1> chosen;
        if (option == "--amd") {
            ComPtr<IDXGIFactory1> factory;
            if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
                throw std::runtime_error("Cannot enumerate graphics adapters");
            for (UINT i = 0;; ++i) {
                if (FAILED(factory->EnumAdapters1(i, chosen.ReleaseAndGetAddressOf())))
                    throw std::runtime_error("AMD adapter unavailable");
                DXGI_ADAPTER_DESC1 desc{};
                if (SUCCEEDED(chosen->GetDesc1(&desc)) && desc.VendorId == 0x1002 &&
                    !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
                    break;
            }
        }
        auto create = [&](D3D_DRIVER_TYPE type) {
            const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
            return D3D11CreateDevice(chosen.Get(), type, nullptr, 0, &level, 1, D3D11_SDK_VERSION,
                                     gpu.ReleaseAndGetAddressOf(), nullptr, context.ReleaseAndGetAddressOf());
        };
        bool warp = option == "--warp";
        if (!warp && FAILED(create(chosen ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE))) {
            if (!option.empty())
                throw std::runtime_error("Requested hardware unavailable");
            warp = true;
        }
        if (warp && FAILED(create(D3D_DRIVER_TYPE_WARP)))
            throw std::runtime_error("WARP unavailable");
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC desc{};
        if (FAILED(gpu.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&desc)))
            throw std::runtime_error("Cannot identify the D3D11 adapter");
        std::cout << "Color QA on " << (warp ? "WARP" : "hardware") << " vendor 0x" << std::hex
                  << desc.VendorId << " device 0x" << desc.DeviceId << std::dec << '\n';
        expect(option != "--amd" || desc.VendorId == 0x1002, "Unexpected adapter substitution");
        renderer.init(gpu.Get(), context.Get());
        reference.init(gpu.Get(), context.Get());
    }
    Pixels draw(const Scene& s, bool fixed = false) {
        auto& r = fixed ? reference : renderer;
        validate(s);
        r.draw(s, width, height, false);
        ++frames;
        if (!r.warning().empty())
            throw std::runtime_error(r.warning());
        const auto stats = r.stats();
        if (fixed)
            expect(!stats.rigBytes && !stats.posesEvaluated, "Static control unexpectedly used an animation");
        auto pixels = r.pixels();
        expect(pixels.size() == 4 * width * height, "Wrong RGBA readback dimensions");
        return pixels;
    }
    Pixels compare(const Scene& s, const Scene& control, int tolerance = 1) {
        const auto expected = draw(control, true);
        auto observed = draw(s);
        int worst = 0;
        size_t at = 0;
        for (size_t i = 0; i < expected.size(); ++i) {
            int delta = std::abs(int(expected[i]) - observed[i]);
            if (delta > worst) {
                worst = delta;
                at = i;
            }
        }
        ++comparisons;
        maxDifference = std::max(maxDifference, worst);
        if (worst > tolerance)
            std::cout << "  Comparison " << comparisons << " at pixel " << at / 4 % width << ','
                      << at / 4 / width << " channel " << at % 4 << " expected " << int(expected[at])
                      << " got " << int(observed[at]) << '\n';
        expect(worst <= tolerance, "Animated result differs from a static GLB");
        return observed;
    }
    void pick(const Scene& s, int x, int y, uint32_t expected) {
        const auto actual = renderer.pick(s, (x + .5f) / width, (y + .5f) / height);
        ++ids;
        if (actual != expected)
            std::cout << "  ID at " << x << ',' << y << " expected " << expected << " got " << actual << '\n';
        expect(actual == expected, "Animated ID differs from expected coverage");
    }
    // Optional observation, never a requirement on pipeline state after draw.
    // If the last affected primitive is still bound, compare the original
    // resource bytes directly. A cleared or different binding is inconclusive.
    struct Snapshot {
        ComPtr<ID3D11Buffer> buffer;
        Pixels bytes;
    };
    Snapshot observe() {
        Snapshot result;
        UINT stride = 0, offset = 0;
        context->IAGetVertexBuffers(0, 1, result.buffer.GetAddressOf(), &stride, &offset);
        if (!result.buffer || !stride || offset)
            return {};
        D3D11_BUFFER_DESC desc{};
        result.buffer->GetDesc(&desc);
        if (desc.ByteWidth != 6 * stride)
            return {};
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = desc.MiscFlags = desc.StructureByteStride = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> staging;
        if (FAILED(gpu->CreateBuffer(&desc, nullptr, &staging)))
            return {};
        result.bytes.resize(desc.ByteWidth);
        context->CopyResource(staging.Get(), result.buffer.Get());
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map)))
            return {};
        std::memcpy(result.bytes.data(), map.pData, desc.ByteWidth);
        context->Unmap(staging.Get(), 0);
        return result;
    }
};

void swatch(const Pixels& frame, int x, int y, std::array<int, 3> expected) {
    // Allow three codes for GPU sRGB conversion and intermediate R11G11B10.
    for (int k = 0; k < 3; ++k) {
        int observed = frame[4 * (y * width + x) + k];
        if (std::abs(observed - expected[k]) > 3)
            std::cout << "  Swatch " << x << ',' << y << " channel " << k << " expected " << expected[k]
                      << " got " << observed << '\n';
        expect(std::abs(observed - expected[k]) <= 3, "Linear tint or alpha product differs");
    }
}
void fixedModel(Device& d, Entity& e, const char* alpha, Color outer, Color middle = black) {
    e.path = d.files.write(plates(alpha, outer, middle));
    e.animation = {};
}

void tracks(Device& d) {
    auto s = setup(d.files.write(moving("OPAQUE")));
    const auto bind = d.draw(s);
    const auto storage = d.renderer.stats();
    expect(storage.rigBytes && storage.assetBytes && !storage.animatedBytes,
           "Missing bind mesh or animation");
    const auto initial = d.observe();
    size_t observed = 0;
    auto at = [&](Take clip, double time, Color outer, Color middle = black) {
        s.entities.front().animation = {clip, 1, 0, false};
        s.sampleTime = time;
        auto control = s;
        fixedModel(d, control.entities.front(), "OPAQUE", outer, middle);
        auto image = d.compare(s, control);
        const auto stats = d.renderer.stats();
        expect(!stats.animatedBytes && !stats.assetLoads && stats.assetBytes == storage.assetBytes &&
                   stats.rigBytes == storage.rigBytes && stats.triangles == 6 && stats.instances == 3,
               "Color-only update changed geometry, allocation or residency");
        for (int x : panels)
            d.pick(s, x, cy, modelId);
        d.pick(s, cx + 32, cy, 0);
        const auto sample = d.observe();
        if (initial.buffer && sample.buffer.Get() == initial.buffer.Get()) {
            expect(initial.bytes == sample.bytes, "A color-only sample rewrote bind vertices");
            ++observed;
        }
        return image;
    };
    expect(at(Ramp, 0, black) == bind, "Zero key differs from zero bind color");
    at(Ramp, 2, endColor);
    const auto half = at(Ramp, 1, ramp(1));
    // Independent sRGB display codes at half time. Decode the texture and
    // entity tint, multiply once by linear vertex color and (.5,.25,.375).
    swatch(half, panels[0], cy, {107, 68, 101});
    swatch(half, panels[1], cy, {0, 0, 0});
    swatch(half, panels[2], cy, {88, 43, 122});
    at(Steps, .999, black, {1, 0, .125f, .5f});
    at(Steps, 1, black, {.125f, 1, 0, .5f});
    at(Steps, 2, black, {0, .125f, 1, 1});
    // At the midpoint of the two-second cubic, add a quarter of
    // (outgoing - incoming) to the endpoint average, then clamp B and A.
    at(Hermite, 1, {.625f, .3125f, 1, 0});
    at(Twin, 1, ramp(1), {.5f, .75f, .5f, 1});
    constexpr std::pair<Take, int> encodings[]{{I8, 127}, {U8, 255}, {I16, 32767}, {U16, 65535}};
    for (auto [clip, peak] : encodings)
        at(clip, 1, {.5f, .5f, .5f * (peak / 3) / peak, 1});
    expect(at(Ramp, 1, ramp(1)) == half, "Reverse seek changed the original ramp");
    s.entities.front().animation = {};
    expect(d.draw(s) == bind, "Returning to bind retained a color factor");
    std::cout << "  Pure color asset bytes " << storage.assetBytes << " vertex uploads 0. Optional last-part"
              << " byte comparisons " << observed << " of 13\n";
}

void phases(Device& d) {
    constexpr Color initial{.5f, .25f, .75f, .5f};
    auto s = setup(d.files.write(moving("OPAQUE", initial)));
    overhead(s);
    s.style = Style::Realistic;
    const auto base = s.entities.front();
    s.entities.assign(3, base);
    for (int i = 0; i < 3; ++i) {
        s.entities[i].id += i * 256;
        s.entities[i].position.z = (1 - i) * 2.f;
    }
    d.draw(s);
    const auto bytes = d.renderer.stats().assetBytes;
    s.sampleTime = .5;
    s.entities[0].animation = s.entities[2].animation = {Ramp, 1, 0, false};
    s.entities[1].animation = {Ramp, 1, 1, false};
    auto control = s;
    fixedModel(d, control.entities[0], "OPAQUE", ramp(.5f), initial);
    fixedModel(d, control.entities[1], "OPAQUE", ramp(1.5f), initial);
    control.entities[2].path = control.entities[0].path;
    control.entities[2].animation = {};
    const auto first = d.compare(s, control);
    const auto fresh = d.renderer.stats();
    expect(!fresh.animatedBytes && fresh.posesEvaluated == 2 && !fresh.assetLoads &&
               fresh.assetBytes == bytes && fresh.instances == 9,
           "Three instances did not reuse two phases");
    for (int i = 0; i < 3; ++i)
        d.pick(s, panels[2], cy + 64 * (i - 1), s.entities[i].id);
    expect(d.draw(s) == first && !d.renderer.stats().posesEvaluated,
           "Identical phases recomputed or drifted");
    std::swap(s.entities[0].animation, s.entities[1].animation);
    std::swap(control.entities[0].path, control.entities[1].path);
    expect(d.compare(s, control) != first, "Swapped phase slots produced the same image");
    expect(!d.renderer.stats().animatedBytes && d.renderer.stats().assetBytes == bytes,
           "Phase order changed color-only allocation");

    // An override is local to an instance sharing the second phase. Choose a
    // deliberately different underlying static factor for the control.
    SurfaceMaterial library;
    library.id = 101;
    library.unlit = true;
    s.materials = control.materials = {library};
    s.entities[2].material = control.entities[2].material = library.id;
    fixedModel(d, control.entities[2], "OPAQUE", black);
    const auto overrideImage = d.compare(s, control);
    swatch(overrideImage, cx, cy + 64, {192, 224, 208});
    d.pick(s, cx, cy + 64, s.entities[2].id);
    s.entities[2].material = control.entities[2].material = 0;
    control.entities[2].path = control.entities[1].path;
    expect(d.compare(s, control) != overrideImage, "Library override persisted after removal");
    // A zero key must replace a nonzero factor, including RGB on an opaque
    // material. The other material retains its identical nonzero bind value.
    s.sampleTime = 0;
    fixedModel(d, control.entities[0], "OPAQUE", black, initial);
    for (int i = 0; i < 3; ++i) {
        s.entities[i].animation = {Ramp, 1, 0, false};
        control.entities[i].path = control.entities[0].path;
    }
    const auto zero = d.compare(s, control);
    swatch(zero, panels[0], cy, {0, 0, 0});
    d.pick(s, panels[0], cy, s.entities[1].id);
    std::cout << "  Three instances, fresh poses " << fresh.posesEvaluated << " bind payload " << bytes
              << '\n';
}

void motion(Device& d) {
    auto s = setup(d.files.write(moving("OPAQUE")));
    s.sampleTime = 1;
    auto control = s;
    fixedModel(d, control.entities[0], "OPAQUE", ramp(1));
    Pixels first;
    for (int i = 0; i < 3; ++i) {
        const bool movingNow = i != 1;
        s.entities[0].animation = {movingNow ? Motion : Ramp, 1, 0, false};
        control.entities[0].position.x = movingNow ? .25f : 0;
        const auto observed = d.compare(s, control);
        d.pick(s, cx - 84, cy, movingNow ? 0u : modelId);
        d.pick(s, cx + 92, cy, movingNow ? modelId : 0u);
        expect((d.renderer.stats().animatedBytes != 0) == movingNow,
               "Switching mixed and pure color clips retained the wrong vertex upload path");
        if (!i)
            first = observed;
        else
            expect((first == observed) == movingNow, "Motion slot did not restore the expected silhouette");
    }
}

void inactivePhases(Device& d) {
    auto s = setup(d.files.write(moving("OPAQUE")));
    overhead(s);
    const auto original = s;
    d.draw(s);
    const auto bindBytes = d.renderer.stats().assetBytes;

    // 1024 distinct, exactly representable times in [.25, 1.25). All
    // instances are well outside the view and the shadow pass is disabled.
    constexpr unsigned count = 1024, chosen = 768;
    s.sampleTime = .25;
    s.entities.assign(count, original.entities.front());
    for (unsigned i = 0; i < count; ++i) {
        auto& e = s.entities[i];
        e.id += i;
        e.position.x = 64.f + i % 64;
        e.animation = {Ramp, 1, float(i) / count, false};
    }
    d.draw(s);
    const auto hidden = d.renderer.stats();
    d.pick(s, cx, cy, 0);
    s.entities[chosen].position.x = 0;
    auto control = original;
    fixedModel(d, control.entities[0], "OPAQUE", ramp(1));
    const auto visible = d.compare(s, control);
    const auto shown = d.renderer.stats();
    swatch(visible, panels[0], cy, {107, 68, 101});
    d.pick(s, panels[0], cy, s.entities[chosen].id);

    // All visible instances use the library surface. Each has a different
    // phase, so a shared phase cache cannot explain zero evaluations.
    s.entities.resize(3);
    SurfaceMaterial library;
    library.id = 109;
    library.unlit = true;
    s.materials = {library};
    for (int i = 0; i < 3; ++i) {
        auto& e = s.entities[i];
        e.position = {0, 0, (1 - i) * 2.f};
        e.material = library.id;
        e.animation.offset = (i + 1) * .375f;
    }
    auto overrideControl = s;
    for (auto& e : overrideControl.entities) {
        e.path = control.entities[0].path;
        e.animation = {};
    }
    const auto replaced = d.compare(s, overrideControl);
    const auto overridden = d.renderer.stats();
    swatch(replaced, cx, cy, {192, 224, 208});

    // Reuse slot zero for movement and then pure color. Neither scene has
    // an override, so the only extra resident payload is the motion stream.
    s = original;
    s.sampleTime = 1;
    s.entities[0].animation = {Motion, 1, 0, false};
    d.draw(s);
    const auto mixed = d.renderer.stats();
    s.entities[0].animation.clip = Ramp;
    d.compare(s, control);
    const auto pure = d.renderer.stats();

    // Emit all counters before asserting so a failed baseline retains each symptom.
    std::cout << "  Evaluations for " << count << " hidden phases " << hidden.posesEvaluated
              << ", one visible " << shown.posesEvaluated << ", all overridden " << overridden.posesEvaluated
              << ". Bind, mixed and pure bytes " << bindBytes << ' ' << mixed.assetBytes << ' '
              << pure.assetBytes << '\n';
    expect(hidden.culled == count && !hidden.visible && !hidden.shadowInstances && !hidden.instances &&
               !hidden.posesEvaluated && !hidden.animatedBytes,
           "Invisible color tracks were sampled");
    expect(shown.visible == 1 && shown.culled == count - 1 && shown.posesEvaluated == 1 &&
               !shown.animatedBytes,
           "First visible color phase was not isolated");
    expect(overridden.visible == 3 && !overridden.posesEvaluated && !overridden.animatedBytes,
           "Fully overridden material colors were sampled");
    expect(mixed.animatedBytes && mixed.assetBytes > bindBytes && !pure.animatedBytes &&
               pure.assetBytes == bindBytes,
           "Pure color playback retained the previous motion buffers");
}

void coverage(Device& d, bool blend) {
    const char* mode = blend ? "BLEND" : "MASK";
    auto s = setup(d.files.write(moving(mode)));
    Entity behind;
    behind.id = groundId;
    behind.position = {0, 0, 1};
    behind.size = {11, 7, .1f};
    behind.color = {64.f / 255, 128.f / 255, 32.f / 255};
    s.entities.insert(s.entities.begin(), behind);
    auto at = [&](Take take, float time, Color value, bool left, bool right) {
        s.entities[1].animation = {take, 1, 0, false};
        s.sampleTime = time;
        auto control = s;
        fixedModel(d, control.entities[1], mode, value);
        auto image = d.compare(s, control);
        expect(!d.renderer.stats().animatedBytes, "Alpha-only change uploaded vertices");
        d.pick(s, panels[0], cy, left ? modelId : groundId);
        d.pick(s, panels[1], cy, groundId);
        d.pick(s, panels[2], cy, right ? modelId : groundId);
        return image;
    };
    // Outer opacities include texture alpha 204/255. The left panel
    // contributes an additional vertex alpha of 191/255.
    const auto empty = at(Ramp, 0, black, false, false);
    const auto mid = at(Ramp, 1, ramp(1), blend, blend);
    if (!blend) {
        expect(mid == empty, "Below-cutoff mask changed the background");
        at(Ramp, 1.249f, ramp(1.249f), false, false);
        at(Ramp, 1.251f, ramp(1.251f), false, true);
    }
    const auto partial = at(Ramp, 1.5f, ramp(1.5f), blend, true);
    if (blend) {
        // Linear source-over on the opaque (64,128,32) sRGB control.
        swatch(mid, panels[0], cy, {80, 114, 62});
        swatch(mid, panels[2], cy, {75, 104, 83});
        swatch(partial, panels[0], cy, {100, 111, 87});
        swatch(partial, panels[2], cy, {93, 93, 118});
    }
    at(Ramp, 2, endColor, true, true);
    expect(at(Hermite, 1, {.625f, .3125f, 1, 0}, false, false) == empty,
           "Negative cubic alpha leaked coverage");
}

void shadows(Device& d, bool blend) {
    const char* mode = blend ? "BLEND" : "MASK";
    auto s = setup(d.files.write(moving(mode)));
    overhead(s);
    s.entities[0].position = {0, 2.5f, 1.5f};
    s.entities[0].animation = {Ramp, 1, 0, false};
    s.environment.sun = {0, 1, 1};
    s.environment.sunColor = {1, 1, 1};
    s.environment.ambient = .05f;
    s.environment.intensity = 2;
    Entity floor;
    floor.id = groundId;
    floor.position = {0, -.25f, 0};
    floor.size = {11, .5f, 7};
    floor.color = {1, 1, 1};
    floor.castShadow = false;
    s.entities.push_back(floor);
    // Parallel light projects z' = z - y = -1 on the receiver. With MASK,
    // .449 and .600 straddle .50. With BLEND, .300 and .400 straddle .38.
    const auto clear = d.draw(s);
    s.environment.shadows = true;
    for (float time : {blend ? 1.f : 1.5f, 2.f, 0.f}) {
        s.sampleTime = time;
        auto control = s;
        fixedModel(d, control.entities[0], mode, ramp(time));
        const auto image = d.compare(s, control);
        const auto stats = d.renderer.stats();
        expect(stats.shadowInstances == 3 && !stats.animatedBytes, "Missing or deformed shadow caster");
        int contrast = 255, outside = 0;
        for (int i = 0; i < 3; ++i) {
            d.pick(s, panels[i], cy + 32, groundId);
            const bool blocked = (i == 0 && time == 2) || (i == 2 && time > 0);
            for (int v = -3; v <= 3; ++v)
                for (int u = -3; u <= 3; ++u) {
                    const int at = 4 * ((cy + 32 + v) * width + panels[i] + u) + 1;
                    const int loss = int(clear[at]) - image[at];
                    if (blocked)
                        contrast = std::min(contrast, loss);
                    else
                        outside = std::max(outside, std::abs(loss));
                }
        }
        std::cout << "  " << mode << " time " << time << " exposed error " << outside;
        if (time > 0)
            std::cout << " minimum shadow drop " << contrast;
        std::cout << '\n';
        expect(outside <= 3 && (!time || contrast >= 60), "Shadow did not follow animated opacity");
    }
}

template <class Run> void group(Device& d, const char* name, Run run) {
    std::cout << name << '\n';
    try {
        d.renderer.clearAssets();
        d.reference.clearAssets();
        run();
    } catch (const std::exception& error) {
        ++failures;
        std::cout << "  FAILED " << error.what() << '\n';
    }
}
struct Apartment {
    Apartment() {
        if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
            throw std::runtime_error("COM initialization failed");
    }
    ~Apartment() { CoUninitialize(); }
};
} // namespace

int main(int argc, char** argv) {
    const std::string_view option = argc > 1 ? argv[1] : "";
    if (argc > 2 || (argc == 2 && option != "--amd" && option != "--hardware" && option != "--warp")) {
        std::cerr << "Usage: test-qa-color-render [--amd|--hardware|--warp]\n";
        return 2;
    }
    try {
        Apartment apartment;
        Device d(option);
        group(d, "Interpolation, shared materials and bind payload", [&] { tracks(d); });
        group(d, "Independent phases and local override", [&] { phases(d); });
        group(d, "Mixed movement and color-only transitions", [&] { motion(d); });
        group(d, "Offscreen phases, overrides and motion storage", [&] { inactivePhases(d); });
        group(d, "Mask and picks", [&] { coverage(d, false); });
        group(d, "Blend and picks", [&] { coverage(d, true); });
        group(d, "Masked shadow", [&] { shadows(d, false); });
        group(d, "Blended shadow", [&] { shadows(d, true); });
        std::cout << "Color renderer QA ran " << rigchecks::checks << " checks, " << frames << " frames, "
                  << comparisons << " static comparisons, " << ids << " ID probes. Maximum byte error "
                  << maxDifference << ". Failed groups " << failures << '\n';
        return failures ? 1 : 0;
    } catch (const std::exception& error) {
        std::cerr << "Color renderer QA unavailable. " << error.what() << '\n';
        return 1;
    }
}
