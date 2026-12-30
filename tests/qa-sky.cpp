#include "engine/assets.hpp"
#include "engine/d3d11/sky.hpp"
#include "engine/files.hpp"
#include "engine/renderer.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string_view>

using namespace meridian;
namespace {
using Microsoft::WRL::ComPtr;
using RGB = std::array<double, 3>;
using Pixel = std::array<int, 3>;
constexpr int side = 129, w = 32, h = 16;
constexpr RGB uniform{160.5 / 512, 80.5 / 512, 32.5 / 512};
constexpr double hi = 208.5 / 512, lo = 32.5 / 512, mid = (hi + lo) / 2, blue = 176.5 / 512;
int checks = 0, worst = 0;
void expect(bool ok, const char* reason) {
    if (!ok)
        throw std::runtime_error(reason);
    ++checks;
}
int display(double x) {
    const double c = std::clamp(x * (2.51 * x + .03) / (x * (2.43 * x + .59) + .14), 0., 1.);
    const double s = c < .0031308 ? 12.92 * c : 1.055 * std::pow(c, 1 / 2.4) - .055;
    return int(std::lround(255 * s));
}
void compare(Pixel p, RGB linear, double scale, const char* context, int tolerance = 3) {
    for (int k = 0; k < 3; ++k) {
        const int reference = display(linear[k] * scale);
        const int error = std::abs(reference - p[k]);
        worst = std::max(worst, error);
        if (error > tolerance)
            std::cout << "  channel " << k << " expected " << reference << ", got " << p[k] << '\n';
        expect(error <= tolerance, context);
    }
}
struct Files {
    fs::path dir = fs::temp_directory_path() / (L"meridian-qa-sky-" + std::to_wstring(GetCurrentProcessId()));
    const std::string sky = utf8((dir / L"Δ light.hdr").wstring());
    const std::string other = utf8((dir / L"replacement.hdr").wstring());
    const std::string orm = utf8((dir / L"occlusion.png").wstring());
    Files() {
        if (!fs::create_directory(dir))
            throw std::runtime_error("Temporary sky directory collision");
    }
    ~Files() {
        std::error_code ec;
        for (const auto* path : {&sky, &other, &orm})
            fs::remove(wide(*path), ec);
        fs::remove(dir, ec);
    }
    void write(const std::string& path, bool directional) const {
        std::ofstream out(localFile(path), std::ios::binary);
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y " << h << " +X " << w << "\n";
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                // Red encodes +Z, green +X, blue +Y. Opposite hemispheres
                // have unequal values so mirrored or swapped axes are detectable.
                uint8_t pixel[] = {160, 80, 32, 127};
                if (directional) {
                    pixel[0] = x >= w / 4 && x < 3 * w / 4 ? 208 : 32;
                    pixel[1] = x >= w / 2 ? 208 : 32;
                    pixel[2] = y < h / 2 ? 224 : 128;
                }
                out.write(reinterpret_cast<const char*>(pixel), sizeof(pixel));
            }
        out.close();
    }
};
struct Device {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    Renderer r;
    bool warp;
    explicit Device(bool useWarp) {
        auto init = [&](D3D_DRIVER_TYPE type) {
            return D3D11CreateDevice(nullptr, type, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                     device.ReleaseAndGetAddressOf(), nullptr, dc.ReleaseAndGetAddressOf());
        };
        warp = useWarp || FAILED(init(D3D_DRIVER_TYPE_HARDWARE));
        if (warp && FAILED(init(D3D_DRIVER_TYPE_WARP)))
            throw std::runtime_error("No D3D11 device");
        r.init(device.Get(), dc.Get());
    }
    Pixel draw(const Scene& s, bool allowError = false) {
        r.draw(s, side, side, false);
        if (!allowError && !r.warning().empty())
            throw std::runtime_error(r.warning());
        const auto p = r.pixels();
        constexpr int k = 4 * (side * side / 2);
        return {p.at(k), p.at(k + 1), p.at(k + 2)};
    }
};
Scene scene(const std::string& sky) {
    Scene s;
    s.camera.position = {0, 0, -4};
    s.camera.target = {};
    s.style = Style::Realistic;
    auto& e = s.environment;
    e.sun = {0, 0, -1};
    e.intensity = 0;
    e.ambient = 1;
    e.shadows = false;
    e.sky = sky;
    return s;
}
Entity plane() {
    Entity e;
    e.id = 19;
    e.shape = Shape::Plane;
    e.color = {1, 1, 1};
    e.size = {2, 2, .01f};
    e.metallic = 1;
    e.roughness = 47.5f / 64;
    return e;
}
void modes(Device& t, const Files& files) {
    for (auto style :
         {Style::Clean, Style::Cartoon, Style::Pixel16, Style::Pixel32, Style::Realistic, Style::Cinematic}) {
        auto s = scene({});
        s.style = style;
        if (style >= Style::Realistic)
            s.dimension = Dimension::Flat;
        const auto reference = t.draw(s);
        s.environment.sky = files.other;
        expect(t.draw(s) == reference && t.r.stats().skyLoads == 0, "Inactive mode tried to use sky");
    }
}
void background(Device& t, const Files& files) {
    auto s = scene({});
    const auto plain = t.draw(s);
    auto& e = s.environment;
    e.sky = files.sky;
    const auto lit = t.draw(s);
    compare(lit, uniform, 1, "Sky background transfer");
    const auto stats = t.r.stats();
    constexpr uint64_t bytes =
        160 + 64 * 64 * 8 + 6 * (128 * 128 + 64 * 64 + 32 * 32 + 16 * 16 + 8 * 8 + 4 * 4) * 4 + w * h * 4;
    expect(stats.skyLoads == 1 && stats.skyBytes == bytes && stats.assetBytes >= bytes, "Sky accounting");
    expect(t.r.pick(s, .5f, .5f) == 0, "Sky wrote an object ID");
    e.ambient = 0;
    expect(t.draw(s) == lit && !t.r.stats().skyLoads && t.r.stats().skyBytes == bytes,
           "Background depends on ambient or reloads the environment");
    e.showSky = false;
    expect(t.draw(s) == plain, "Hidden sky did not restore backdrop");
    e.showSky = true;
    e.skyGain = .375f;
    e.exposure = 1.5f;
    for (auto style : {Style::Realistic, Style::Cinematic}) {
        s.style = style;
        for (auto dim : {Dimension::Layered, Dimension::Space}) {
            s.dimension = dim;
            compare(t.draw(s), uniform, .375 * 1.5, "Gain, exposure or 2.5D sky");
            expect(!t.r.stats().skyLoads, "Sky controls triggered rebake");
        }
    }
    std::cout << "  Sky payload " << stats.skyBytes << " bytes, background RGB " << lit[0] << ' ' << lit[1]
              << ' ' << lit[2] << '\n';
}
void shading(Device& t, const Files& files) {
    auto s = scene(files.sky);
    auto& e = s.environment;
    auto& p = s.entities.emplace_back(plane());
    // At normal incidence the clamped 64 x 64 DFG lookup samples the last
    // column, NoV = 63.5 / 64. Values from direct incoming-light quadrature
    // with 512 and 1024 elevation intervals, followed by Richardson extrapolation.
    struct Cell {
        int row;
        double a, b;
    };
    const Cell cells[] = {
        {32, .9094968655, .0000389074}, {47, .6379305066, .0000611493}, {63, .3162068709, .0000413464}};
    for (const auto& c : cells) {
        p.roughness = float((c.row + .5) / 64);
        p.metallic = 1;
        const auto metal = t.draw(s);
        compare(metal, uniform, c.a + c.b, "White metal DFG energy");
        expect(t.r.pick(s, .5f, .5f) == p.id, "Sky obscured the lit plane");
        p.metallic = 0;
        compare(t.draw(s), uniform, .96 + .04 * c.a + c.b, "Dielectric diffuse and DFG energy");
        std::cout << "  DFG row " << c.row << " metal red " << metal[0] << ", reference "
                  << display(uniform[0] * (c.a + c.b)) << '\n';
    }
    p.metallic = 1;
    p.roughness = 47.5f / 64;
    const double response = cells[1].a + cells[1].b;
    e.ambient = .5f;
    e.skyGain = 1.5f;
    auto visible = t.draw(s);
    compare(visible, uniform, .75 * response, "Sky lighting gain or ambient");
    e.showSky = false;
    expect(t.draw(s) == visible, "Hidden background changed lighting");
    e.ambient = 0;
    compare(t.draw(s), uniform, 0, "Light with zero ambient");
    e.ambient = 1;
    e.skyGain = 0;
    compare(t.draw(s), uniform, 0, "Light with zero sky gain");
    e.skyGain = 1;
    SurfaceMaterial m{7, "Occluded"};
    m.orm = files.orm;
    s.materials = {m};
    p.material = 7;
    compare(t.draw(s), uniform, response * 64 / 255, "ORM occlusion missing");
    s.materials[0].occlusion = 0;
    compare(t.draw(s), uniform, response, "Disabled occlusion still attenuates lighting");
    s.materials[0].unlit = true;
    p.color = {.25f, .5f, .75f};
    const auto unlit = t.draw(s);
    e.skyGain = 6;
    e.showSky = true;
    e.ambient = 4;
    expect(t.draw(s) == unlit, "Unlit material receives sky lighting");
    for (auto dimension : {Dimension::Space, Dimension::Flat}) {
        s.dimension = dimension;
        for (auto style : {Style::Realistic, Style::Cinematic, Style::Clean, Style::Cartoon, Style::Pixel16,
                           Style::Pixel32}) {
            s.style = style;
            // Thirds lie exactly on both retro palettes, so their quantization
            // cannot explain any filmic transfer or unexpected lighting.
            p.color = style <= Style::Pixel32 ? Vec3{1.f / 3, 2.f / 3, 1} : Vec3{.25f, .5f, .75f};
            const auto color = t.draw(s);
            for (int k = 0; k < 3; ++k) {
                const int error = std::abs(color[k] - int(std::lround(255 * p.color[k])));
                worst = std::max(worst, error);
                expect(error <= 2, "Unlit sRGB color changed");
            }
        }
    }
}
void direction(Device& t, const Files& files) {
    auto s = scene(files.sky);
    auto& e = s.environment;
    auto& p = s.entities.emplace_back(plane());
    p.roughness = .125f;
    t.draw(s);
    files.write(files.sky, true);
    t.r.reloadAsset(files.orm);
    t.draw(s);
    expect(!t.r.stats().skyLoads, "Unrelated map reload flushed the sky");
    t.r.reloadAsset(files.sky);
    const auto axis = t.draw(s);
    expect(t.r.stats().skyLoads == 1 && t.r.stats().assetLoads == 0, "Sky reload touched mesh geometry");
    compare(axis, {lo, mid, blue}, 1, "Back-facing reflection");
    for (float metal : {1.f, 0.f}) {
        p.metallic = metal;
        for (auto yaw : {90, -90, 180}) {
            e.skyYaw = float(yaw);
            RGB expected = yaw == 180 ? RGB{hi, mid, blue} : RGB{mid, yaw == 90 ? hi : lo, blue};
            compare(t.draw(s), expected, 1, "Lighting yaw on cardinal hemispheres");
            expect(!t.r.stats().skyLoads, "Yaw triggered a rebake");
        }
    }
    s.entities.clear();
    s.camera.position = {};
    s.camera.target = {0, 0, 1};
    e.skyYaw = 0;
    compare(t.draw(s), {hi, mid, blue}, 1, "Forward background");
    s.camera.target = {1, 0, 0};
    compare(t.draw(s), {mid, hi, blue}, 1, "Right background");
    e.skyYaw = 90;
    compare(t.draw(s), {hi, mid, blue}, 1, "Positive yaw must move +Z to +X");
    e.skyYaw = 0;
    s.camera.target = {0, 1, 1};
    compare(t.draw(s), {hi, mid, 224.5 / 512}, 1, "Upper latitude flipped");
    s.camera.target = {0, -1, 1};
    compare(t.draw(s), {hi, mid, 128.5 / 512}, 1, "Lower latitude flipped");
    s.camera.target = {0, 0, -1};
    compare(t.draw(s), {lo, mid, blue}, 1, "Background seam must wrap horizontally");
}
void recovery(Device& t, const Files& files) {
    auto s = scene(files.other);
    s.entities.push_back(plane());
    const auto failed = t.draw(s, true);
    expect(!t.r.warning().empty() && t.r.stats().skyLoads == 0, "Missing sky did not warn");
    const auto failedPixels = t.r.pixels();
    files.write(files.other, false);
    expect(t.draw(s, true) == failed && !t.r.warning().empty(), "Missing sky cache lost its error");
    t.r.reloadAsset(files.other);
    const auto repaired = t.draw(s);
    expect(repaired != failed && t.r.stats().skyLoads == 1, "Targeted sky recovery failed");
    t.r.clearAssets();
    expect(t.draw(s) == repaired && t.r.stats().skyLoads == 1 && t.r.stats().assetLoads == 1,
           "Full cache clear did not rebuild sky and geometry");
    s.environment.sky.clear();
    t.draw(s);
    expect(t.r.pixels() == failedPixels, "Missing sky differs from no-sky fallback");
}
void translatedSky(Device& t, const Files& files) {
    constexpr int size = 257, center = size / 2;
    constexpr RGB sun{224.5 / 256, 128.5 / 256, 64.5 / 256};
    files.write(files.sky, false);
    t.r.reloadAsset(files.sky);
    // Put a two-texel strip astride longitude zero (+Z). For a 90 degree
    // square view, longitude is atan((x-128)/128.5 - pupilShiftX). The two
    // pupil offsets have |x| = 0.02918 m, so at 1 m focus the bright lobes
    // center on 128 +/- 3.75 pixels. At columns 124 and 132 one of the two
    // rays hits the flat top of the strip. The pinhole sees neither there.
    std::ofstream out(localFile(files.other), std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 16 +X 1024\n";
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 1024; ++x) {
            std::array<uint8_t, 4> pixel{};
            if (x == 511 || x == 512)
                pixel = {224, 128, 64, 128};
            out.write(reinterpret_cast<const char*>(pixel.data()), pixel.size());
        }
    out.close();
    t.r.reloadAsset(files.other);
    for (bool strip : {false, true}) {
        auto s = scene(strip ? files.other : files.sky);
        s.camera.fov = 90;
        s.camera.focusMeters = 1;
        for (float aperture : {0.f, 100.f}) {
            s.camera.apertureMm = aperture;
            std::vector<uint8_t> reference;
            int peak = 0;
            for (float origin : {0.f, 524288.f}) {
                s.camera.position = {origin, 0, 0};
                s.camera.target = {origin, 0, 1};
                t.r.drawStill(s, size, size, 2);
                if (!t.r.warning().empty())
                    throw std::runtime_error(t.r.warning());
                const auto pixels = t.r.pixels();
                expect(pixels.size() == 4 * size * size, "Incomplete translated sky");
                expect(t.r.stats().exposureViews == (aperture ? 2u : 1u), "Wrong sky pupil count");
                for (int x : {0, 120, 124, 128, 132, 136, 256}) {
                    const int k = 4 * (size * center + x);
                    const double weight = aperture ? (std::abs(x - center) == 4 ? .5 : 0.)
                                                   : (x == center ? 1. : 0.);
                    compare({pixels[k], pixels[k + 1], pixels[k + 2]}, strip ? sun : uniform,
                            strip ? weight : 1., "Wrong sky ray or lost pupil binding");
                }
                if (reference.empty())
                    reference = pixels;
                else
                    for (size_t i = 0; i < pixels.size(); ++i)
                        peak = std::max(peak, std::abs(int(reference[i]) - pixels[i]));
            }
            std::cout << "  " << (strip ? "Sun strip" : "Constant sky") << ", " << aperture
                      << " mm, peak code shift at 524288 m " << peak << '\n';
            expect(peak <= 2, "Camera translation changed the sky image");
        }
    }
}
void packedSky(Device& t, const Files& files) {
    // Each destination row spans 1.5 source rows. The first polar cap
    // contributes (sin(pi/6144)/sin(pi/4096))^2 of the first row's solid
    // angle, about 4/9. Ordinary image averaging would use 2/3.
    std::ofstream out(localFile(files.other), std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 3072 +X 1\n";
    for (int y = 0; y < 3072; ++y) {
        std::array<uint8_t, 4> pixel{};
        if (y == 0)
            pixel = {143, 143, 143, 128};
        if (y >= 3 && y <= 5)
            pixel = {8, 9, 10, 116};
        if (y == 3071)
            pixel = {255, 255, 255, 151};
        out.write(reinterpret_cast<const char*>(pixel.data()), pixel.size());
    }
    out.close();
    d3d::Sky sky;
    RenderStats stats{};
    std::string warning;
    expect(sky.bind({t.device, t.dc}, scene(files.other).environment, stats, warning) && warning.empty(),
           "Narrow panorama failed to bind");
    auto resource = [&](UINT slot) {
        ComPtr<ID3D11ShaderResourceView> view;
        t.dc->PSGetShaderResources(slot, 1, &view);
        return view;
    };
    const auto view = resource(12);
    expect(view && resource(13) && resource(14), "Missing sky shader resource");
    ComPtr<ID3D11Resource> source;
    view->GetResource(&source);
    ComPtr<ID3D11Texture2D> image, copy;
    expect(SUCCEEDED(source.As(&image)), "Unexpected panorama resource type");
    D3D11_TEXTURE2D_DESC desc{};
    image->GetDesc(&desc);
    expect(desc.Width == 1 && desc.Height == 2048 && desc.Format == DXGI_FORMAT_R11G11B10_FLOAT,
           "Panorama upload size or format");
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    expect(SUCCEEDED(t.device->CreateTexture2D(&desc, nullptr, &copy)), "Staging texture creation failed");
    t.dc->CopyResource(copy.Get(), image.Get());
    D3D11_MAPPED_SUBRESOURCE read{};
    expect(SUCCEEDED(t.dc->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &read)), "Panorama readback failed");
    auto word = [&](int y) {
        uint32_t pixel;
        std::memcpy(&pixel, static_cast<const uint8_t*>(read.pData) + y * read.RowPitch, sizeof(pixel));
        return pixel;
    };
    const auto pole = word(0), subnormal = word(2), bright = word(2047);
    t.dc->Unmap(copy.Get(), 0);
    auto codes = [](uint32_t r, uint32_t g, uint32_t b) { return r | (g << 11) | (b << 22); };
    // 143.5 / 256 times the polar area fraction rounds to 0.25 in each
    // unsigned format. Its biased exponent is 13 and the mantissa is zero.
    expect(pole == codes(13 * 64, 13 * 64, 13 * 32), "Polar solid angle changed");
    expect(subnormal == codes(8, 10, 5), "Subnormal ties must round to even");
    expect(bright == codes(1983, 1983, 991), "Packed overflows must saturate to finite values");
    sky.clear();
    expect(!resource(12) && !resource(13) && !resource(14), "Clearing sky retained shader resources");
}
} // namespace

int main(int argc, char** argv) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 1;
    int failed = 0;
    try {
        Files files;
        files.write(files.sky, false);
        savePNG({1, 1, {64, 255, 0, 255}}, files.orm);
        Device t(argc > 1 && std::string_view(argv[1]) == "--warp");
        std::cout << "D3D11 sky checks on " << (t.warp ? "WARP" : "hardware") << '\n';
        auto run = [&](const char* label, auto test) {
            try {
                test(t, files);
                std::cout << "PASS " << label << '\n';
            } catch (const std::exception& e) {
                ++failed;
                std::cout << "FAIL " << label << " | " << e.what() << '\n';
            }
        };
        run("Inactive modes", modes);
        run("Background and memory", background);
        run("Surface energy and isolation", shading);
        run("Orientation and targeted reload", direction);
        run("Fallback and recovery", recovery);
        run("Translated pinhole and finite aperture sky", translatedSky);
        run("Packed polar readback", packedSky);
    } catch (const std::exception& e) {
        ++failed;
        std::cout << "FAIL Sky test setup | " << e.what() << '\n';
    }
    CoUninitialize();
    std::cout << "  Largest RGB code difference " << worst << '\n';
    std::cout << checks << " sky assertions passed, " << failed << " cases failed\n";
    return failed ? 1 : 0;
}
