#include "engine/renderer.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
using namespace meridian;
using Microsoft::WRL::ComPtr;
using Pixels = std::vector<uint8_t>;
int checks = 0;
void expect(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
    ++checks;
}
struct Probe {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    Renderer r;
    explicit Probe(bool warp) {
        auto init = [&](D3D_DRIVER_TYPE driver) {
            const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
            return D3D11CreateDevice(nullptr, driver, nullptr, 0, &level, 1, D3D11_SDK_VERSION,
                                     device.ReleaseAndGetAddressOf(), nullptr,
                                     context.ReleaseAndGetAddressOf());
        };
        if (warp || FAILED(init(D3D_DRIVER_TYPE_HARDWARE))) {
            warp = true;
            expect(SUCCEEDED(init(D3D_DRIVER_TYPE_WARP)), "D3D11 unavailable");
        }
        std::cout << "Scene target and sun shadow checks on " << (warp ? "WARP" : "hardware") << '\n';
        r.init(device.Get(), context.Get());
    }
    Pixels draw(const Scene& s, int w, int h) {
        r.draw(s, w, h, false);
        if (!r.warning().empty())
            throw std::runtime_error(r.warning());
        const auto stats = r.stats();
        const uint64_t output = uint64_t(w) * h * 4;
        const bool depth = s.dimension != Dimension::Flat;
        const bool indirect = depth && s.style == Style::Cinematic && s.environment.ambient > 0;
        const int channels = (s.style <= Style::Pixel32 ? 2 : 1) + 1 + int(depth) + int(indirect);
        const uint64_t internal = uint64_t(stats.width) * stats.height * channels * 4;
        const uint64_t sun = uint64_t(stats.shadowSize) * stats.shadowSize * 4;
        expect(internal <= 96u * 1024 * 1024, "Viewport exceeded 96 MiB");
        expect(stats.targetBytes == output + internal + sun + stats.shadowAtlasBytes + stats.bloomBytes,
               "Wrong logical target payload");
        return r.pixels();
    }
};

// Every pixel column has its own neutral sRGB input. The dimensions never
// change between draws, including when a style switches the scene format.
void palettes(Probe& probe) {
    constexpr int w = 256, h = 128;
    Scene s;
    s.dimension = Dimension::Flat;
    s.camera = defaultCamera(s.dimension);
    s.camera.span = 2;
    for (int x = 0; x < w; ++x) {
        Entity& bar = s.entities.emplace_back();
        bar.id = x + 1;
        bar.shape = Shape::Plane;
        bar.size = {4.f / w, 2.25f, .01f};
        const float gray = (x + .5f) / w;
        bar.position.x = 4 * gray - 2;
        bar.color = {gray, gray, gray};
    }
    Pixels original;
    int tested = 0, tinted = 0, offPalette = 0;
    for (Style style : {Style::Clean, Style::Pixel16, Style::Clean, Style::Pixel32, Style::Realistic,
                        Style::Pixel16, Style::Pixel32, Style::Clean}) {
        s.style = style;
        const auto pixels = probe.draw(s, w, h);
        auto stats = probe.r.stats();
        expect(stats.width == w && stats.height == h, "Unexpected resolution change during style switch");
        expect(probe.r.pick(s, 87.5f / w, .5f) == 88, "Style switch changed object picking");
        if (style == Style::Clean) {
            if (original.empty())
                original = pixels;
            expect(original == pixels, "Style switch retained a different color target");
        }
        if (style > Style::Pixel32)
            continue;
        const int steps = style == Style::Pixel16 ? 15 : 63;
        double maxDistance = 0;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t pos = 4 * (y * w + x);
                tinted += pixels[pos] != pixels[pos + 1] || pixels[pos] != pixels[pos + 2];
                ++tested;
                const double step = std::round(pixels[pos] * steps / 255.);
                offPalette += pixels[pos] != int(std::lround(step * 255. / steps));
                const double distance = std::abs(step - (x + .5) * steps / w);
                maxDistance = std::max(maxDistance, distance);
            }
        expect(maxDistance <= .52, "Palette missed the nearest neutral ramp step");
    }
    std::cout << "Same-size target switches, " << tinted << " tinted, " << offPalette
              << " off-palette pixels of " << tested << '\n';
    expect(tinted == 0, "Neutral retro palette shifted color");
    expect(offPalette == 0, "Retro palette did not round each step to the nearest display code");
}
Scene panel() {
    Scene s;
    s.camera.position = {0, 0, -5};
    s.camera.fov = 44;
    s.environment.sunColor = {1, 1, 1};
    s.environment.intensity = 3.08f;
    s.environment.ambient = .14f;
    auto& card = s.entities.emplace_back();
    card.id = 10;
    card.shape = Shape::Plane;
    card.size = {8, 7, .1f};
    card.color = {.6651851f, .6651851f, .6651851f};
    card.roughness = .895f;
    card.metallic = 0;
    return s;
}
void receivers(Probe& probe) {
    constexpr int w = 192, h = 144;
    Scene s = panel();
    int tested = 0, changed = 0, worst = 0;
    for (auto style : {Style::Pixel16, Style::Pixel32, Style::Realistic, Style::Cinematic}) {
        s.style = style;
        for (Vec3 light : {Vec3{-.512f, .777f, -.963f}, Vec3{1, 0, -.28f}, Vec3{.41f, -1, -.28f}}) {
            s.environment.sun = light;
            s.environment.shadows = false;
            const auto reference = probe.draw(s, w, h);
            s.environment.shadows = true;
            const auto shaded = probe.draw(s, w, h);
            expect(probe.r.stats().shadowInstances == 1, "Receiver failed to cast into sun map");
            expect(probe.r.pick(s, .5f, .5f) == 10, "Missing panel");
            for (int y = 8; y < h - 8; ++y)
                for (int x = 8; x < w - 8; ++x) {
                    const int p = 4 * (y * w + x);
                    int delta = 0;
                    for (int c = 0; c < 3; ++c)
                        delta = std::max(delta, std::abs(int(reference[p + c]) - shaded[p + c]));
                    worst = std::max(worst, delta);
                    changed += delta != 0;
                    ++tested;
                }
        }
    }
    std::cout << "Unoccluded sun, " << changed << " changed pixels of " << tested
              << ", maximum RGB difference " << worst << '\n';
    expect(worst == 0, "Sun PCF introduced ripple on a planar receiver");
}
void nearbyBlocker(Probe& probe) {
    constexpr int w = 256, h = 160;
    Scene s = panel();
    s.camera.position.z = -4;
    s.camera.fov = 18;
    s.environment.sun = {-1, 0, -1};
    // The blocker's right edge projects at x = 128. Its 4 cm gap and
    // 45-degree sunlight project a shadow 4 cm (5.05 pixels) past that edge.
    auto& blocker = s.entities.emplace_back();
    blocker.id = 11;
    blocker.shape = Shape::Plane;
    blocker.size = {.75f, .72f, .01f};
    blocker.position = {-.375f, 0, -.04f};
    int smallest = 255;
    for (Style style : {Style::Pixel16, Style::Pixel32, Style::Realistic, Style::Cinematic}) {
        s.style = style;
        s.environment.shadows = false;
        auto lit = probe.draw(s, w, h);
        s.environment.shadows = true;
        auto dark = probe.draw(s, w, h);
        expect(probe.r.stats().shadowInstances == 2 && probe.r.pick(s, 124.5f / w, .5f) == 11 &&
                   probe.r.pick(s, 130.5f / w, .5f) == 10,
               "Wrong blocker or receiver at the test pixels");
        for (int y = h / 2 - 8; y < h / 2 + 8; ++y) {
            const int inside = 4 * (y * w + 130);
            const int outside = 4 * (y * w + 139);
            smallest = std::min(smallest, int(lit[inside]) - dark[inside]);
            expect(lit[outside] == dark[outside], "Shadow leaked beyond its projected footprint");
        }
    }
    std::cout << "Four-centimeter contact shadow, minimum red contrast " << smallest << '\n';
    expect(smallest > 20, "Receiver bias erased a nearby contact shadow");
}
void budget(Probe& probe) {
    // Nearest rounding alone gives 2915 x 2878, over the 96 MiB limit.
    Scene s;
    s.style = Style::Clean;
    s.renderScale = 2;
    probe.draw(s, 1469, 1450);
    auto stats = probe.r.stats();
    const auto pixels = uint64_t(stats.width) * stats.height;
    expect(pixels > 8'380'000 && pixels <= 8'388'608, "Rounded target budget misapplied");
    std::cout << "Budget-limited viewport " << stats.width << " x " << stats.height << '\n';
    auto cinematic = panel();
    cinematic.renderScale = 2;
    cinematic.style = Style::Cinematic;
    cinematic.environment.shadows = false;
    probe.draw(cinematic, 1469, 1450);
    stats = probe.r.stats();
    const auto litPixels = uint64_t(stats.width) * stats.height;
    expect(litPixels > 6'280'000 && litPixels <= 6'291'456, "Cinematic target budget misapplied");
    std::cout << "Budget-limited Cinematic viewport " << stats.width << " x " << stats.height << '\n';
    cinematic.environment.ambient = 0;
    probe.draw(cinematic, 1469, 1450);
    stats = probe.r.stats();
    expect(uint64_t(stats.width) * stats.height == pixels, "Unused indirect target was retained");
    s.dimension = Dimension::Flat;
    s.camera = defaultCamera(s.dimension);
    probe.draw(s, 1866, 1788);
    stats = probe.r.stats();
    const auto flatPixels = uint64_t(stats.width) * stats.height;
    expect(flatPixels > 12'570'000 && flatPixels <= 12'582'912, "Flat target budget misapplied");
    std::cout << "Budget-limited 2D viewport " << stats.width << " x " << stats.height << '\n';
}
} // namespace

int main(int argc, char** argv) {
    bool warp = false, large = false;
    for (int i = 1; i < argc; ++i) {
        warp |= std::string_view(argv[i]) == "--warp";
        large |= std::string_view(argv[i]) == "--budget";
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 2;
    int code = 0;
    try {
        Probe probe(warp);
        palettes(probe);
        receivers(probe);
        nearbyBlocker(probe);
        if (large)
            budget(probe);
        std::cout << checks << " shading checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << "After " << checks << " checks, " << error.what() << '\n';
        code = 1;
    }
    CoUninitialize();
    return code;
}
