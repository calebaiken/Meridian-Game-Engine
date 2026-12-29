#include "engine/renderer.hpp"
#include "engine/files.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <string_view>
#include <thread>

using namespace meridian;
using Microsoft::WRL::ComPtr;

namespace {
void expect(bool ok, const char* reason) {
    if (!ok)
        throw std::runtime_error(reason);
}
struct Device {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    bool warp;
    explicit Device(bool software) : warp(software) {
        D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        auto create = [&](D3D_DRIVER_TYPE driver) {
            return D3D11CreateDevice(nullptr, driver, nullptr, 0, &level, 1, D3D11_SDK_VERSION,
                                     device.ReleaseAndGetAddressOf(), nullptr,
                                     context.ReleaseAndGetAddressOf());
        };
        if (software || FAILED(create(D3D_DRIVER_TYPE_HARDWARE))) {
            warp = true;
            expect(SUCCEEDED(create(D3D_DRIVER_TYPE_WARP)), "D3D11 unavailable on both hardware and WARP");
        }
        ComPtr<IDXGIDevice> gpu;
        ComPtr<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC info{};
        expect(SUCCEEDED(device.As(&gpu)) && SUCCEEDED(gpu->GetAdapter(&adapter)) &&
                   SUCCEEDED(adapter->GetDesc(&info)),
               "DXGI adapter query failed");
        std::cout << "Device: " << utf8(info.Description) << (warp ? " (WARP)" : " (hardware)") << std::endl;
    }
};

size_t difference(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, int threshold = 8) {
    expect(a.size() == b.size(), "Output changed dimensions");
    size_t n = 0;
    for (size_t i = 0; i < a.size(); i += 4) {
        if (std::abs(int(a[i]) - b[i]) + std::abs(int(a[i + 1]) - b[i + 1]) +
                std::abs(int(a[i + 2]) - b[i + 2]) >
            threshold)
            ++n;
    }
    return n;
}
void verifyRenderer(Renderer& renderer) {
    Scene s;
    constexpr int w = 257, h = 193;
    s.environment.shadows = false;
    s.camera.position = {0, 1, -6};
    renderer.draw(s, w, h, false);
    auto empty = renderer.pixels();
    expect(empty.size() == w * h * 4 && renderer.view() != nullptr, "RGBA readback size or view");
    expect(renderer.pick(s, .5f, .5f) == 0, "Empty scene pick");
    renderer.draw(s, w, h, true);
    expect(difference(empty, renderer.pixels()) > 500, "Grid and axes absent");
    auto& e = s.entities.emplace_back();
    e.shape = Shape::Sphere;
    e.id = 0xf1234567;
    e.color = {.9f, .22f, .11f};
    e.size = {2, 2, 2};
    for (auto d : {Dimension::Flat, Dimension::Layered, Dimension::Space}) {
        s.dimension = d;
        s.camera.position = d == Dimension::Flat ? Vec3{0, 0, -6} : Vec3{0, 1, -6};
        s.camera.span = 5;
        for (auto style : {Style::Pixel16, Style::Pixel32, Style::Clean, Style::Cartoon, Style::Realistic,
                           Style::Cinematic}) {
            s.style = style;
            renderer.draw(s, w, h, false);
            auto buffer = renderer.pixels();
            expect(buffer.size() == w * h * 4, "Output dimensions after style change");
            expect(renderer.pick(s, .5f, .5f) == e.id && renderer.pick(s, .03f, .06f) == 0,
                   "32-bit object ID");
            expect(renderer.pick(s, 1, .5f) == 0 && renderer.pick(s, -.001f, .5f) == 0, "Outside pick");
            size_t center = 4 * (w * (h / 2) + w / 2);
            expect(buffer[center] > buffer[center + 2] + 20 && buffer[center + 3] == 255,
                   "Albedo, alpha or channel order");
            if (style == Style::Pixel16)
                for (size_t i = 0; i < buffer.size(); ++i)
                    expect(buffer[i] % 17 == 0, "Pixel16 quantization");
        }
    }
    s.style = Style::Realistic;
    for (auto shape : {Shape::Box, Shape::Cylinder, Shape::Sphere, Shape::Plane}) {
        e.shape = shape;
        e.segments = 6;
        renderer.draw(s, w, h, false);
        const auto coarse = renderer.pixels();
        expect(renderer.pick(s, .5f, .5f) == e.id, "Primitive missing");
        renderer.draw(s, w, h, false, e.id);
        expect(difference(coarse, renderer.pixels()) > 80, "Selection outline absent");
        const std::unordered_set<uint32_t> group{e.id, 0xffffffffu};
        renderer.draw(s, w, h, false, 0xffffffffu, &group);
        expect(renderer.pick(s, .5f, .5f) == e.id && difference(coarse, renderer.pixels()) > 80,
               "Grouped selection lost full 32-bit ID or secondary outline");
        renderer.draw(s, w, h, false, e.id, &group);
        expect(renderer.pick(s, .5f, .5f) == e.id, "Grouped primary ID");
        renderer.draw(s, w, h, false);
        expect(renderer.pick(s, .5f, .5f) == e.id, "Selection table persisted across frames");
        if (shape == Shape::Cylinder || shape == Shape::Sphere) {
            e.segments = 128;
            renderer.draw(s, w, h, false);
            expect(difference(coarse, renderer.pixels()) > 90, "Mesh subdivision did not affect image");
        }
    }
    e.shape = Shape::Model;
    e.path = "missing-model-for-renderer-test.glb";
    renderer.draw(s, w, h, false);
    expect(!renderer.warning().empty() && renderer.pick(s, .5f, .5f) == e.id, "Missing model fallback");
    e.enabled = false;
    renderer.draw(s, w, h, false);
    expect(renderer.warning().empty() && !renderer.pick(s, .5f, .5f), "Disabled entity visibility");
    e.enabled = true;
    e.shape = Shape::Box;
    e.size = {1.5f, 2, 1.5f};
    s.camera.position = {3, 3, -6};
    Entity ground;
    ground.id = 2;
    ground.size = {12, .2f, 12};
    ground.position.y = -1.1f;
    ground.color = {.7f, .7f, .7f};
    s.entities.push_back(ground);
    s.environment.sun = {-.96f, .56f, .3f};
    renderer.draw(s, w, h, false);
    auto unshadowed = renderer.pixels();
    s.environment.shadows = true;
    renderer.draw(s, w, h, false);
    auto shadowed = renderer.pixels();
    size_t darker = 0;
    for (size_t i = 0; i < shadowed.size(); i += 4)
        if (unshadowed[i] > shadowed[i] + 20)
            ++darker;
    expect(darker > 100, "Sun shadow absent on receiver");
    s.environment.shadows = false;
    s.renderScale = .25f;
    renderer.draw(s, w, h, false);
    expect(difference(unshadowed, renderer.pixels()) > 100, "Render scale did not affect image");
    s.renderScale = 2;
    renderer.draw(s, 319, 177, false);
    expect(renderer.pixels().size() == 319u * 177 * 4 && renderer.pick(s, .5f, .5f) == s.entities.front().id,
           "Supersampled readback or pick after resize");
}

void verifyCulling(Renderer& renderer) {
    Scene s;
    s.camera.position = {0, 0, -6};
    s.environment.sun = {-1, 0, -.6f};
    s.environment.shadows = true;
    Entity plane;
    plane.id = 1;
    plane.shape = Shape::Plane;
    plane.size = {12, 8, .1f};
    Entity box;
    box.id = 2;
    box.position = {-4, 0, -2.4f}; // outside camera; shadow projects onto (0,0,0)
    Entity missing;
    missing.id = 3;
    missing.shape = Shape::Model;
    missing.path = "must-not-be-decoded.glb";
    missing.position = {9000, 0, 0};
    s.entities = {plane, box, missing};
    renderer.draw(s, 320, 240, false);
    auto stats = renderer.stats();
    expect(renderer.warning().empty(), "Off-screen file was loaded");
    expect(stats.width == 320 && stats.height == 240 && stats.shadowSize == 2048, "Internal target sizes");
    expect(stats.visible == 1 && stats.culled == 2 && stats.draws == 1 && stats.shadowDraws == 2 &&
               stats.triangles == 2,
           "Independent camera and light frustum counts");
    const auto withCaster = renderer.pixels();
    s.entities[1].enabled = false;
    renderer.draw(s, 320, 240, false);
    expect(difference(withCaster, renderer.pixels(), 20) > 100, "Off-camera caster shadow lost");
    s.environment.shadows = false;
    s.renderScale = .5f;
    s.entities[1].enabled = true;
    s.entities[1].position = {4.5f, .45f, 0};
    s.entities[1].size = {4, .35f, .1f};
    s.entities[1].rotation.z = 45;
    renderer.draw(s, 320, 240, false);
    stats = renderer.stats();
    expect(stats.shadowSize == 0 && stats.shadowDraws == 0 && stats.width == 160 && stats.height == 120,
           "Shadow allocation persisted or render scale ignored");
    expect(stats.draws == 2 && stats.visible == 2 && stats.culled == 1 && stats.triangles == 14,
           "Partially visible rotated box rejected");
    s.entities[1].position = {0, 0, -6};
    s.entities[1].size = {1, 1, 1};
    s.entities[0].position.z = 6000;
    s.entities[2].position = {0, 0, -9};
    renderer.draw(s, 320, 240, false);
    expect(renderer.stats().visible == 1 && renderer.stats().culled == 2 && renderer.warning().empty(),
           "Near plane crossing, behind-eye or far-plane culling");
}

void verifyInstances(Renderer& r) {
    Scene s;
    s.style = Style::Clean;
    s.dimension = Dimension::Flat;
    s.camera = defaultCamera(s.dimension);
    s.camera.span = 8;
    // More than a single upload page. Every object has independent position,
    // tint and a full-width identifier, including a high bit and low byte 0.
    for (int y = 0; y < 20; ++y)
        for (int x = 0; x < 20; ++x) {
            auto& e = s.entities.emplace_back();
            e.id = 0xa0000000u + y * 20 + x;
            e.size = {.29f, .30f, .04f};
            e.position = {(x - 9.5f) * .4f, (9.5f - y) * .4f, 0};
            e.color = {x / 19.f, y / 19.f, .5f};
            e.rotation.z = float(x * y);
        }
    r.draw(s, 400, 400, false);
    auto stats = r.stats();
    expect(stats.draws == 1 && stats.instances == 400 && stats.triangles == 4800 && !stats.shadowInstances,
           "Repeated geometry did not form one GPU draw");
    auto pixels = r.pixels();
    for (int y = 0; y < 20; ++y)
        for (int x = 0; x < 20; ++x) {
            int i = 4 * ((20 * y + 10) * 400 + 20 * x + 10);
            expect(std::abs(pixels[i] - 255 * x / 19.f) < 1 && std::abs(pixels[i + 1] - 255 * y / 19.f) < 1,
                   "Instance tint or transform changed");
            if ((y * 20 + x) % 37 == 0)
                expect(r.pick(s, (x + .5f) / 20, (y + .5f) / 20) == s.entities[y * 20 + x].id,
                       "ID lost in instance stream");
        }
    // Crossing a mesh boundary must not reorder coplanar 2D layers.
    s.entities.resize(3);
    for (auto& e : s.entities) {
        e.position = {};
        e.size = {2, 2, .1f};
    }
    s.entities[0].shape = Shape::Plane;
    s.entities[1].shape = Shape::Box;
    s.entities[2].shape = Shape::Plane;
    s.entities[1].position.z = .05f;
    r.draw(s, 160, 160, false);
    expect(r.stats().draws == 3 && r.pick(s, .5f, .5f) == s.entities.back().id, "Planar layer order changed");
    s.dimension = Dimension::Space;
    s.camera = {};
    s.entities[1].position.x = 1.7f;
    s.entities[2].position.x = -1.7f;
    r.draw(s, 160, 160, false);
    stats = r.stats();
    expect(stats.draws == 2 && stats.shadowDraws == 2 && stats.instances == 3 && stats.shadowInstances == 3,
           "Opaque instancing not shared across independent camera and shadow passes");
    s.entities.clear();
    r.draw(s, 160, 160, false);
    expect(!r.stats().uploadBytes && !r.pick(s, .5f, .5f), "Stale instances survived clearing scene");
}
void verifySprite(Renderer& renderer) {
    // Tiny, asymmetric fixture to detect vertical flips, mirroring and channel swaps.
    auto file =
        fs::temp_directory_path() / (L"meridian-render-" + std::to_wstring(GetCurrentProcessId()) + L".bmp");
    expect(!fs::exists(file), "Test file collision");
    BITMAPFILEHEADER header{};
    BITMAPINFOHEADER image{};
    header.bfType = 0x4d42;
    header.bfOffBits = sizeof(header) + sizeof(image);
    header.bfSize = header.bfOffBits + 16;
    image.biSize = sizeof(image);
    image.biWidth = 2;
    image.biHeight = 2;
    image.biPlanes = 1;
    image.biBitCount = 24;
    image.biSizeImage = 16;
    const unsigned char rows[] = {255, 0, 0, 0, 255, 0, 0, 0, 0, 0, 255, 255, 255, 255, 0, 0};
    {
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(&header), sizeof(header));
        out.write(reinterpret_cast<const char*>(&image), sizeof(image));
        out.write(reinterpret_cast<const char*>(rows), sizeof(rows));
        expect(bool(out), "Writing sprite fixture");
    }
    Scene s;
    s.dimension = Dimension::Flat;
    s.style = Style::Pixel16;
    s.camera.span = 1;
    s.camera.position = {0, 0, -4};
    auto& e = s.entities.emplace_back();
    e.id = 17;
    e.shape = Shape::Sprite;
    e.color = {1, 1, 1};
    e.path = utf8(file.wstring());
    try {
        renderer.draw(s, 64, 64, false);
    } catch (...) {
        fs::remove(file);
        throw;
    }
    fs::remove(file);
    expect(renderer.warning().empty(), "WIC sprite upload");
    auto rgba = renderer.pixels();
    auto at = [&](int x, int y) { return &rgba[4 * (64 * y + x)]; };
    expect(at(16, 16)[0] == 255 && at(16, 16)[2] == 0 && at(16, 48)[2] == 255 && at(48, 48)[1] == 255,
           "Sprite UV or channel orientation");
}

void benchmark(Renderer& r, Device& gpu, int outside, int side = 0, bool shadows = true) {
    Scene s;
    s.style = Style::Realistic;
    s.environment.shadows = shadows;
    s.camera.position = side ? Vec3{0, 0, -15} : Vec3{0, 9, -15};
    const int inside = side ? side * side : 100;
    for (int i = 0; i < inside; i++) {
        auto& e = s.entities.emplace_back();
        e.id = i + 1;
        if (side) {
            float pitch = 11.f / side;
            e.position = {pitch * (i % side - .5f * (side - 1)), pitch * (i / side - .5f * (side - 1)), 0};
            e.size = {.78f * pitch, .78f * pitch, .78f * pitch};
            e.color = {.2f + .7f * (i % side) / side, .35f, .2f + .7f * (i / side) / side};
        } else {
            e.position = {1.15f * (i % 10 - 4.5f), 0, 1.15f * (i / 10 - 4.5f)};
            e.shape = Shape(i % 3);
        }
    }
    for (int i = 0; i < outside; i++) {
        auto& e = s.entities.emplace_back();
        e.id = inside + 1 + i;
        e.position = {500.f + i % 100, 0, float(i / 100)};
        e.shape = Shape(i % 3);
    }
    D3D11_QUERY_DESC desc{D3D11_QUERY_EVENT, 0};
    ComPtr<ID3D11Query> event;
    expect(SUCCEEDED(gpu.device->CreateQuery(&desc, &event)), "GPU event query");
    const int w = gpu.warp ? 640 : 1280, h = gpu.warp ? 360 : 720, count = gpu.warp ? 12 : 60;
    using Clock = std::chrono::steady_clock;
    std::vector<double> times, submission;
    for (int i = -5; i < count; i++) {
        auto start = Clock::now();
        s.camera.position.x = .01f * i;
        if (side)
            s.entities[i + 5].rotation.y = float(i + 6);
        r.draw(s, w, h, false);
        if (i >= 0)
            submission.push_back(std::chrono::duration<double, std::milli>(Clock::now() - start).count());
        gpu.context->End(event.Get());
        gpu.context->Flush();
        HRESULT hr;
        while ((hr = gpu.context->GetData(event.Get(), nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH)) ==
               S_FALSE) {
            expect(Clock::now() - start < std::chrono::seconds(15), "GPU sync timeout");
            std::this_thread::yield();
        }
        expect(hr == S_OK, "GPU sync failed");
        if (i >= 0)
            times.push_back(std::chrono::duration<double, std::milli>(Clock::now() - start).count());
    }
    double sum = 0;
    for (double t : times)
        sum += t;
    std::sort(times.begin(), times.end());
    std::sort(submission.begin(), submission.end());
    const auto stats = r.stats();
    expect(stats.visible == unsigned(inside) && stats.culled == unsigned(outside),
           "Benchmark visibility counts changed");
    std::cout << s.entities.size() << (side ? " boxes, " : " primitives (32 segments), ") << stats.draws
              << " draws, " << stats.triangles << " triangles, " << stats.culled << " culled, Realistic, "
              << stats.shadowSize << " shadow map, " << w << "x" << h << ", 5 warmups + " << count
              << " frames, synchronized after each draw, no presentation or readback\n"
              << "Submission median " << (submission[count / 2 - 1] + submission[count / 2]) * .5 << " ms\n"
              << "Mean " << sum / count << " ms, median " << (times[count / 2 - 1] + times[count / 2]) * .5
              << " ms, p95 " << times[size_t(std::ceil(count * .95)) - 1] << " ms, " << 1000 * count / sum
              << " fps\n";
}
} // namespace

int main(int argc, char** argv) {
    bool warp = false, bench = false, dense = false;
    for (int i = 1; i < argc; ++i) {
        warp |= std::string_view(argv[i]) == "--warp";
        bench |= std::string_view(argv[i]) == "--bench";
        dense |= std::string_view(argv[i]) == "--dense";
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 1;
    try {
        Device gpu(warp);
        Renderer renderer;
        renderer.init(gpu.device.Get(), gpu.context.Get());
        verifyRenderer(renderer);
        verifyCulling(renderer);
        verifyInstances(renderer);
        verifySprite(renderer);
        std::cout << "All 18 style/dimension pairs, mesh detail, sprite, grid, shadows, culling, selection, "
                     "IDs and scaling passed."
                  << std::endl;
        if (bench) {
            benchmark(renderer, gpu, 0);
            benchmark(renderer, gpu, 10000);
        }
        if (dense) {
            benchmark(renderer, gpu, 0, 100, false);
            benchmark(renderer, gpu, 0, 100, true);
        }
    } catch (const std::exception& err) {
        std::cerr << err.what() << '\n';
        CoUninitialize();
        return 1;
    }
    CoUninitialize();
    return 0;
}
