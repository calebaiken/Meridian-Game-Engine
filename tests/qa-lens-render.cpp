#include "engine/d3d11/render_device.hpp"
#include "engine/shutter.hpp"
#ifdef __linux__
#include "linux-video.hpp"
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

using namespace meridian;
namespace {
using Image = std::vector<uint8_t>;
constexpr int w = 256, h = 128;
int checks = 0, draws = 0, failures = 0;

void check(bool ok, const char* why) {
    ++checks;
    if (!ok)
        throw std::runtime_error(why);
}
struct Device {
#ifdef __linux__
    d3d::RenderDevice gpu;
    Renderer& renderer;
    explicit Device(std::string_view option) : gpu(option == "--warp"), renderer(gpu.renderer) {
        check(option.empty() || gpu.software == (option == "--warp"),
              "Requested rendering backend unavailable");
        if (option == "--amd") {
            ComPtr<IDXGIDevice> dxgi;
            ComPtr<IDXGIAdapter> adapter;
            DXGI_ADAPTER_DESC desc{};
            check(SUCCEEDED(gpu.device.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)) &&
                      SUCCEEDED(adapter->GetDesc(&desc)) && desc.VendorId == 0x1002,
                  "Unexpected AMD adapter substitution");
        }
        std::cout << "Lens image QA on " << gpu.adapter << '\n';
    }
#else
    ComPtr<ID3D11Device> gpu;
    ComPtr<ID3D11DeviceContext> context;
    Renderer renderer;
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
        std::cout << "Lens image QA on " << (warp ? "WARP" : "hardware") << " vendor 0x" << std::hex
                  << desc.VendorId << " device 0x" << desc.DeviceId << std::dec << '\n';
        check(option != "--amd" || desc.VendorId == 0x1002, "Unexpected adapter substitution");
        renderer.init(gpu.Get(), context.Get());
    }
#endif

    Image read() {
        ++draws;
        if (!renderer.warning().empty())
            throw std::runtime_error(renderer.warning());
        auto pixels = renderer.pixels();
        check(renderer.view() && pixels.size() == w * h * 4, "Missing RGBA readback");
        return pixels;
    }
    Image instant(const Scene& s) {
        validate(s);
        renderer.draw(s, w, h, false);
        return read();
    }
    Image exposure(Scene& s, Exposure taps, uint32_t lens, uint32_t views) {
        validate(s);
        renderer.drawExposure(s, w, h, taps);
        auto pixels = read();
        const auto stats = renderer.stats();
        if (stats.lensSamples != lens || stats.exposureViews != views)
            std::cout << "  Expected peak pupil count " << lens << " and views " << views << ", got "
                      << stats.lensSamples << " and " << stats.exposureViews << '\n';
        check(stats.exposureSamples == uint32_t(taps.count) && stats.lensSamples == lens &&
                  stats.exposureViews == views,
              "Unexpected time, lens or total view count");
        check(stats.accumulationBytes == (views > 1 ? 16ull * w * h : 0ull),
              "Unexpected accumulation footprint");
        check(s.sampleTime == taps.times[taps.count - 1], "Incorrect final scratch time");
        if (views > 1)
            check(!renderer.pick(s, .5f, .5f), "A multi-view frame exposed a pick ID");
        return pixels;
    }
};

// Positions are specified on the sharp image, measured from the upper-left corner.
// A 90 degree vertical field of view gives a 64 pixel focal length at this height.
struct Card {
    int x, y;
    float depth;
};
constexpr int width = 12, height = 8;
constexpr std::array<Card, 4> chart{{{48, 44, .25f}, {128, 64, .5f}, {208, 76, 2.f}, {-9, 100, .25f}}};
constexpr float focal = h / 2.f;
Scene calibration() {
    Scene s;
    s.style = Style::Clean;
    s.duration = 1;
    s.camera.position = {};
    s.camera.target = {0, 0, 1};
    s.camera.fov = 90;
    s.camera.apertureMm = 250;
    s.camera.focusMeters = .5f;
    s.environment.background = {};
    s.environment.intensity = s.environment.ambient = 0;
    s.environment.shadows = false;
    Entity e;
    e.id = 1;
    e.shape = Shape::Plane;
    e.position.z = 8;
    e.size = {48, 24, .001f};
    e.color = {};
    e.castShadow = false;
    s.entities.push_back(e);
    e.color = {1, 1, 1};
    e.emission = 1;
    for (auto c : chart) {
        ++e.id;
        const float scale = c.depth / focal;
        e.position = {(c.x - w / 2) * scale, (h / 2 - c.y) * scale, c.depth};
        e.size = {width * scale, height * scale, .001f};
        s.entities.push_back(e);
    }
    return s;
}

int encode(double q) {
    return int(std::lround(255 * (q <= .0031308 ? 12.92 * q : 1.055 * std::pow(q, 1 / 2.4) - .055)));
}
double decode(int n) {
    const double q = n / 255.;
    return q <= .04045 ? q / 12.92 : std::pow((q + .055) / 1.055, 2.4);
}
// No lens helper or engine matrix in the reference. The signed optical radii
// are 64 * 0.125 * (1 / 0.5 - 1 / Z). The triangular pupil has radius 1/sqrt(2)
// and a golden fraction of a quarter turn as initial angle. At the second of
// two times it rotates by 60 degrees, giving the same set as a sign inversion.
constexpr std::array<double, 4> radius{-16, 0, 12, -16};
struct Point {
    double x, y;
};
constexpr Point triangle[] = {
    {.583604080281, .399257157080}, {-.637568880815, .305787380735}, {.053964800534, -.705044537815}};
bool covered(double x, double y, Point p) {
    for (size_t i = 0; i < chart.size(); ++i) {
        if (std::abs(x - chart[i].x - radius[i] * p.x) < width * .5 &&
            std::abs(y - chart[i].y + radius[i] * p.y) < height * .5)
            return true;
    }
    return false;
}
enum class Pattern { Sharp, Triangle, SharpThenTriangle };
void compare(const Image& image, Pattern pattern, bool blocker = false) {
    // Every projected edge stays at least 0.039 px from any pixel center.
    // Allow one sRGB code for conversion, never a silhouette mismatch.
    int worst = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const bool second = pattern == Pattern::SharpThenTriangle;
            double q = 0;
            if (pattern != Pattern::Triangle)
                q = covered(x + .5, y + .5, {}) * (second ? .5 : 1.);
            if (pattern != Pattern::Sharp) {
                for (auto p : triangle) {
                    if (second)
                        p = {-p.x, -p.y};
                    if (covered(x + .5, y + .5, p))
                        q += second ? 1. / 6 : 1. / 3;
                }
            }
            // A black card at focus occludes the same rectangle for every ray.
            if (blocker && std::abs(x + .5 - chart[2].x) < width * .5 &&
                std::abs(y + .5 - chart[2].y) < height * .5)
                q = 0;
            const int expected = encode(q);
            for (int c = 0; c < 4; ++c) {
                const int actual = image[4 * (y * w + x) + c];
                const int error = std::abs(actual - (c == 3 ? 255 : expected));
                if (error > 1 && error > worst)
                    std::cout << "  At " << x << ',' << y << " channel " << c << " expected "
                              << (c == 3 ? 255 : expected) << " got " << actual << '\n';
                worst = std::max(worst, error);
            }
        }
    std::cout << "  Pattern " << int(pattern) << " worst code error " << worst << '\n';
    check(worst <= 1, "Incorrect projected footprint or linear exposure weight");
}
void optics(Device& d) {
    Scene s = calibration();
    s.camera.apertureMm = 0;
    const auto sharp = d.instant(s);
    compare(sharp, Pattern::Sharp);
    check(d.renderer.stats().culled == 1, "The edge witness must be outside the sharp frustum");
    Exposure e;
    e.lensSamples = 3;
    s.camera.apertureMm = 250;
    const auto open = d.exposure(s, e, 3, 3);
    compare(open, Pattern::Triangle);
    check(open[4 * (105 * w + 2)] > 0, "No off-axis contribution at the left edge");
    auto closed = s.camera;
    closed.apertureMm = 0;
    s.keys = {{0, closed}, {.5f, s.camera, true}};
    e.count = 2;
    e.times[1] = .5;
    compare(d.exposure(s, e, 3, 4), Pattern::SharpThenTriangle);
    s.keys.clear();
    e.count = 1;
    check(d.exposure(s, e, 3, 3) == open, "A seek retained energy or the wrong pupil rotation");
    s.camera.apertureMm = 0;
    check(d.exposure(s, e, 1, 1) == sharp && d.renderer.pick(s, .5f, .5f) == 3,
          "Closing the iris failed to restore the sharp frame and ID");

    // Hide the complete far card from the central ray. Its displaced images
    // must emerge around the in-focus blocker, with no leak through the center.
    Entity blocker = s.entities[2];
    blocker.id = 6;
    blocker.position.x = (chart[2].x - w / 2) * blocker.position.z / focal;
    blocker.position.y = (h / 2 - chart[2].y) * blocker.position.z / focal;
    blocker.color = {};
    blocker.emission = 0;
    s.entities.push_back(blocker);
    compare(d.instant(s), Pattern::Sharp, true);
    check(d.renderer.pick(s, (chart[2].x + .5f) / w, (chart[2].y + .5f) / h) == blocker.id,
          "Missing sharp occluder");
    s.camera.apertureMm = 250;
    compare(d.exposure(s, e, 3, 3), Pattern::Triangle, true);
}

// Independent of the lens pattern. A uniformly sampled disk of radius R
// contributes variance R^2/4 along each axis. Each 12 by 8 rectangle already
// contributes (n^2-1)/12 from n consecutive pixel centers on its own.
void moments(Device& d) {
    Scene s = calibration();
    for (int count : {8, 17, 64}) {
        Exposure e;
        e.lensSamples = count;
        const auto image = d.exposure(s, e, count, count);
        for (int i : {0, 1, 2}) {
            const Card c = chart[i];
            double mass = 0, x = 0, y = 0, xx = 0, yy = 0;
            for (int j = -24; j < 24; ++j)
                for (int k = -24; k < 24; ++k) {
                    const double energy = decode(image[4 * ((c.y + j) * w + c.x + k)]);
                    const double u = k + .5, v = j + .5;
                    mass += energy;
                    x += u * energy;
                    y += v * energy;
                    xx += u * u * energy;
                    yy += v * v * energy;
                }
            check(std::abs(mass - width * height) <= .02 * width * height,
                  "Throughput changed with depth or pupil count");
            x /= mass;
            y /= mass;
            const auto spread = [&](double second, double mean, int extent) {
                return std::sqrt(std::max(0., second / mass - mean * mean - (extent * extent - 1) / 12.));
            };
            const double sx = spread(xx, x, width), sy = spread(yy, y, height),
                         expected = .5 * std::abs(radius[i]);
            std::cout << "  L=" << count << " Z=" << c.depth << " flux " << mass << " offset " << x << ','
                      << y << " sigma " << sx << ',' << sy << " predicted " << expected << '\n';
            // Pixel-center rounding can move each projected edge by 0.5 px.
            // Reserve another 0.15 for converting the sRGB readback to energy.
            check(std::max(std::abs(x), std::abs(y)) <= .65 &&
                      std::max(std::abs(sx - expected), std::abs(sy - expected)) <= .65,
                  "Image-space centroid or isotropic spread departed from the optical prediction");
        }
    }
}
void poles(Device& d) {
    // Looking along (0, sign, sign*z), world +Y up gives screen right sign*X
    // and screen up near -Z. Varying z by .001 crosses |forward.y| = .999
    // but changes the aim by only .057 degrees. Neither axis may flip.
    bool stable = true;
    for (float sign : {1.f, -1.f}) {
        Scene s;
        s.style = Style::Clean;
        s.environment.shadows = false;
        s.environment.background = {};
        s.environment.intensity = s.environment.ambient = 0;
        s.camera.position = {};
        s.camera.fov = 90;
        s.camera.focusMeters = 1;
        Entity marker;
        marker.id = 1;
        marker.size = {.08f, .08f, .08f};
        marker.emission = 1;
        marker.color = {1, 0, 0};
        marker.position = {.5f * sign, sign, .0445f * sign};
        s.entities.push_back(marker);
        marker.id = 2;
        marker.color = {0, 1, 0};
        marker.position = {0, sign, .0445f * sign - .25f};
        s.entities.push_back(marker);
        // At 64 px focal length the centers stay within 0.3 px of
        // (160,64) and (128,48). A reversed image hits the opposing probes.
        const auto inspect = [&](const Image& image, const char* stage) {
            const int right = image[4 * (64 * w + 160)], left = image[4 * (64 * w + 95)];
            const int top = image[4 * (48 * w + 128) + 1], bottom = image[4 * (79 * w + 128) + 1];
            std::cout << "  Pole " << sign << ' ' << stage << " red R/L " << right << '/' << left
                      << " green T/B " << top << '/' << bottom << '\n';
            stable &= right >= 250 && top >= 250 && left <= 8 && bottom <= 8;
        };
        s.camera.target = {0, sign, .045f * sign};
        inspect(d.instant(s), ".045");
        Camera first = s.camera;
        s.camera.target.z = .044f * sign;
        inspect(d.instant(s), ".044");
        first.apertureMm = s.camera.apertureMm = 100;
        s.keys = {{0, first}, {1, s.camera}};
        Exposure e;
        e.count = 2;
        e.times[1] = 1;
        e.lensSamples = 3;
        inspect(d.exposure(s, e, 3, 6), "combined");
    }
    check(stable, "A near-vertical Free camera reversed an axis or left a ghost across the shutter");
}
void shortOrbit(Device& d) {
    // A 0.5 mm orbit is valid. Its +X sightline passes through a marker one
    // meter away, even though the stored target is much closer than near Z.
    Scene s;
    s.style = Style::Clean;
    s.duration = 1;
    s.environment.shadows = false;
    s.environment.background = {};
    s.environment.intensity = s.environment.ambient = 0;
    s.camera.position = {-.0005f, 0, 0};
    s.camera.target = {};
    s.camera.fov = 60;
    s.camera.focusMeters = 1.0005f;
    Entity& box = s.entities.emplace_back();
    box.id = 71;
    box.position = {1, 0, 0};
    box.size = {.1f, .1f, .1f};
    box.color = {1, 1, 1};
    box.emission = 1;
    const Camera original = s.camera;
    const auto sharp = d.instant(s);
    constexpr int center = 4 * ((h / 2) * w + w / 2);
    check(sharp[center] >= 250 && d.renderer.pick(s, .5f, .5f) == 71, "Missing +X marker");
    s.keys = {{0, original}, {1, original}};
    Exposure e;
    e.times[0] = .5;
    e.lensSamples = 3;
    const auto held = d.exposure(s, e, 1, 1);
    const Vec3 heldEye = s.camera.position;
    s.camera = original;
    s.keys.back().camera.apertureMm = 100;
    const auto opening = d.exposure(s, e, 3, 3);
    std::cout << "  Short orbit center, held, opening " << int(sharp[center]) << ',' << int(held[center])
              << ',' << int(opening[center]) << " eye Z " << heldEye.z << ',' << s.camera.position.z << '\n';
    check(held == sharp && heldEye == original.position, "Identical keys changed the short orbit");
    check(opening[center] >= 250 && s.camera.position == original.position &&
              s.camera.target == original.target && s.camera.apertureMm == 50,
          "An aperture-only animation turned the camera away from +X");
}
void bypass(Device& d, Dimension dim, CameraView view) {
    Scene s;
    s.dimension = dim;
    s.style = Style::Clean;
    s.camera.position = {0, 0, -5};
    s.camera.view = view;
    s.environment.shadows = false;
    Entity& box = s.entities.emplace_back();
    box.id = 21;
    box.size = {2, 1, 1};
    const auto reference = d.instant(s);
    check(d.renderer.pick(s, .5f, .5f) == 21, "Bypass fixture has no center witness");
    s.camera.apertureMm = 250;
    s.camera.focusMeters = .05f;
    Exposure e;
    e.lensSamples = 64;
    check(d.exposure(s, e, 1, 1) == reference && d.renderer.pick(s, .5f, .5f) == 21,
          "Orthographic aperture changed the image or ID");
    e.count = 5;
    const auto active = d.exposure(s, e, 1, 5);
    s.camera.apertureMm = 0;
    check(d.exposure(s, e, 1, 5) == active, "Orthographic temporal result depends on the pupil");
}
void recovery(Device& d) {
    Scene s = calibration();
    Exposure e;
    e.lensSamples = 3;
    const auto valid = d.exposure(s, e, 3, 3);
    s.sampleTime = .375;
    for (int count : {1, 65, 64}) {
        Exposure bad;
        bad.lensSamples = count;
        if (count == 64)
            bad.count = 5;
        bool rejected = false;
        try {
            d.renderer.drawExposure(s, w, h, bad);
        } catch (const std::exception&) {
            rejected = true;
        }
        check(rejected, "Invalid pupil or total view count accepted");
        check(s.sampleTime == .375 && s.camera.apertureMm == 250 && d.renderer.pixels() == valid,
              "Preflight failure damaged scratch state or the last complete frame");
    }
    // This deliberately absent sprite is culled in the pinhole view.
    // Only the middle exposure time uses a displaced pupil.
    auto& edge = s.entities.back();
    edge.shape = Shape::Sprite;
    edge.path = "qa-lens-intentionally-absent/edge.png";
    s.camera.apertureMm = 0;
    compare(d.exposure(s, e, 1, 1), Pattern::Sharp);
    auto open = s.camera;
    open.apertureMm = 250;
    s.keys = {{0, s.camera}, {.5f, open, true}, {1, s.camera, true}};
    Exposure mixed = e;
    mixed.count = 3;
    mixed.times[1] = .5;
    mixed.times[2] = 1;
    validate(s);
    d.renderer.drawExposure(s, w, h, mixed);
    check(!d.renderer.warning().empty() && s.sampleTime == .5, "Missed first off-axis sprite failure");
    check(!d.renderer.view() && d.renderer.pixels().empty() && !d.renderer.pick(s, .5f, .5f) &&
              !d.renderer.stats().accumulationBytes,
          "A partial view, stale ID or accumulation survived a warning");
    edge.shape = Shape::Plane;
    edge.path.clear();
    s.keys.clear();
    s.camera = open;
    check(d.exposure(s, e, 3, 3) == valid, "An incomplete exposure contaminated recovery");
}

template <class Run> void group(Device& d, const char* name, Run run) {
    std::cout << name << '\n';
    try {
        d.renderer.clearAssets();
        run();
    } catch (const std::exception& error) {
        ++failures;
        std::cout << "  FAILED " << error.what() << '\n';
    }
}
} // namespace

int main(int argc, char** argv) {
    std::string_view option = argc > 1 ? argv[1] : "";
    if (option == "--software")
        option = "--warp";
    if (argc > 2 || (argc == 2 && option != "--amd" && option != "--hardware" && option != "--warp")) {
        std::cerr << "Usage: test-qa-lens-render [--amd|--hardware|--warp|--software]\n";
        return 2;
    }
    try {
#ifdef __linux__
        qa::VideoSession video(option == "--warp");
#endif
        Device d(option);
        group(d, "Signed defocus, focus, edge visibility and unequal view counts", [&] { optics(d); });
        group(d, "Flux and second moments", [&] { moments(d); });
        group(d, "Near-vertical Free camera on both poles", [&] { poles(d); });
        group(d, "Short horizontal orbit and aperture-only motion", [&] { shortOrbit(d); });
        group(d, "Flat", [&] { bypass(d, Dimension::Flat, CameraView::Free); });
        group(d, "Layered isometric", [&] { bypass(d, Dimension::Layered, CameraView::Isometric); });
        group(d, "Top down", [&] { bypass(d, Dimension::Space, CameraView::TopDown); });
        group(d, "Preflight and recovery", [&] { recovery(d); });
        std::cout << "Lens image QA ran " << checks << " checks over " << draws
                  << " readbacks. Failed groups " << failures << '\n';
        return failures ? 1 : 0;
    } catch (const std::exception& error) {
        std::cerr << "Lens image QA unavailable. " << error.what() << '\n';
        return 1;
    }
}
