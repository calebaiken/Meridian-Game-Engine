#include "engine/renderer.hpp"
#include "engine/shutter.hpp"
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>

using namespace meridian;
namespace {
using Microsoft::WRL::ComPtr;

constexpr int w = 192, h = 128;
int checks = 0, failed = 0, draws = 0;
void check(bool ok, const char* why) {
    ++checks;
    if (!ok)
        throw std::runtime_error(why);
}
template <class F> void group(const char* name, F test) {
    std::cout << name << '\n';
    try {
        test();
    } catch (const std::exception& e) {
        std::cout << "  FAILED " << e.what() << '\n';
        ++failed;
    }
}
struct Frame {
    int width, height;
    std::vector<uint8_t> data;
    int at(int x, int y, int k = 0) const { return data.at(4 * (y * width + x) + k); }
};
struct Device {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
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
        auto create = [&](D3D_DRIVER_TYPE driver) {
            return D3D11CreateDevice(chosen.Get(), driver, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                     device.ReleaseAndGetAddressOf(), nullptr, dc.ReleaseAndGetAddressOf());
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
        if (FAILED(device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&desc)))
            throw std::runtime_error("Unable to identify D3D11 adapter");
        std::cout << "Shutter QA on " << (warp ? "WARP" : "hardware") << " vendor 0x" << std::hex
                  << desc.VendorId << " device 0x" << desc.DeviceId << std::dec << '\n';
        if (option == "--amd" && desc.VendorId != 0x1002)
            throw std::runtime_error("Unexpected AMD device substitution");
        renderer.init(device.Get(), dc.Get());
    }
    Frame expose(Scene& s, const Exposure& e, int width = w, int height = h) {
        validate(s);
        renderer.drawExposure(s, width, height, e);
        ++draws;
        if (!renderer.warning().empty())
            throw std::runtime_error(renderer.warning());
        const auto stats = renderer.stats();
        const auto bytes =
            e.count == 1 ? 0ull : 16ull * std::min(width, stats.width) * std::min(height, stats.height);
        check(stats.exposureSamples == uint32_t(e.count) && stats.accumulationBytes == bytes,
              "Unexpected sample count or accumulation footprint");
        // Every fixture has depth. A single Cinematic view keeps both the
        // indirect light buffer and IDs. Sampled views reuse the ID budget.
        const bool contactAndId = s.style == Style::Cinematic && s.environment.ambient > 0 && e.count == 1;
        const int perPixel = s.style <= Style::Pixel32 || contactAndId ? 16 : 12;
        const auto internal = uint64_t(stats.width) * stats.height * perPixel;
        check(internal + bytes <= 96ull * 1024 * 1024 &&
                  stats.targetBytes == internal + bytes + uint64_t(width) * height * 4 + stats.bloomBytes,
              "Unexpected renderer target accounting");
        if (e.count > 1)
            check(!renderer.pick(s, .5f, .5f), "Multi-sample image retained a pick ID");
        auto output = renderer.pixels();
        check(output.size() == size_t(width) * height * 4, "Unexpected readback size");
        return {width, height, std::move(output)};
    }
};

int code(double x, Style style = Style::Clean) {
    if (style == Style::Realistic || style == Style::Cinematic)
        x = x * (2.51 * x + .03) / (x * (2.43 * x + .59) + .14);
    x = std::clamp(x, 0., 1.);
    double v = x <= .0031308 ? 12.92 * x : 1.055 * std::pow(x, 1. / 2.4) - .055;
    if (style <= Style::Pixel32) {
        const int steps = style == Style::Pixel16 ? 15 : 63;
        v = std::round(v * steps) / steps;
    }
    return int(std::lround(255 * v));
}
double toLinear(double q) {
    return q <= .04045 ? q / 12.92 : std::pow((q + .055) / 1.055, 2.4);
}
double decode(int n) {
    return toLinear(n / 255.);
}
Scene base(Style style = Style::Clean) {
    Scene s;
    s.style = style;
    s.duration = 1;
    s.camera.view = CameraView::TopDown;
    s.camera.position = {0, 0, -6};
    s.camera.target = {};
    s.camera.span = 8;
    s.environment.shadows = false;
    s.environment.intensity = s.environment.ambient = 0;
    s.environment.background = {};
    Entity plane;
    plane.id = 8;
    plane.shape = Shape::Plane;
    plane.rotation = {90, 0, 0};
    plane.size = {24, 24, .01f};
    plane.color = {};
    plane.castShadow = false;
    s.entities.push_back(plane);
    plane.id = 9;
    plane.color = {1, 1, 1};
    plane.position.y = 1;
    plane.emission = 1;
    s.entities.push_back(plane);
    return s;
}
void key(Entity& e, float seconds, float x, bool cut = false) {
    e.keys.push_back({seconds, {x, e.position.y, e.position.z}, e.rotation, e.size, cut});
}
Scene movingBar() {
    auto s = base();
    auto& e = s.entities[1];
    e.size = {.5f, 2, .01f};
    key(e, .375f, -6);
    key(e, .625f, 6);
    return s;
}
void windows() {
    auto s = base();
    auto alt = s.camera;
    alt.view = CameraView::Isometric;
    s.keys = {{0, s.camera}, {.25f, alt}, {.5f, alt, true}};
    key(s.entities[0], 0, 0);
    key(s.entities[0], .625f, 1, true);
    key(s.entities[1], 0, 0);
    key(s.entities[1], .5625f, 2, true);
    s.entities[1].enabled = false;
    validate(s);
    const ShutterPlan plan(s, 2, {4, 360});
    auto interval = [&](double t, double a, double b) {
        const auto exposure = plan.at(t);
        check(exposure.count == 4, "Unexpected sample count at a cut");
        for (int i = 0; i < 4; ++i) {
            const double ref = ((7 - 2 * i) * a + (2 * i + 1) * b) / 8.;
            const auto q = exposure.times[i];
            check(q >= a && q < b && std::abs(q - ref) < 1e-15, "Incorrect clipped shutter midpoint");
        }
    };
    interval(0, 0, .25);
    interval(std::nextafter(.25, 0.), 0, .25);
    interval(.25, .25, .5);
    interval(std::nextafter(.5, 0.), .25, .5);
    interval(.5, .5, .625); // The disabled cut at .5625 must have no effect.
    interval(.625, .625, .875);
    interval(1, .75, 1);
    for (auto q : {Shutter{1, 360}, Shutter{32, 0}}) {
        const auto t = std::nextafter(.5, 0.);
        const auto e = ShutterPlan(s, 24, q).at(t);
        check(e.count == 1 && e.times[0] == t, "Instant exposure moved the nominal time");
    }
}

// A centered 180 degree shutter at 24 fps. With u = .5 + 4t, the projected
// center 192 * (3u^2 - 2u^3) is monotone over the open shutter.
constexpr double half = 1. / 96;
double center(double t) {
    return 96 + 96 * (12 * t - 256 * t * t * t);
}
double crossing(double p) {
    double lo = -half, hi = half;
    for (int i = 0; i < 60; ++i) {
        const double mid = (lo + hi) * .5;
        if (center(mid) < p)
            lo = mid;
        else
            hi = mid;
    }
    return (lo + hi) * .5;
}
void convergence(Device& d) {
    auto s = movingBar();
    double first = 0, previous = 1;
    for (int n : {1, 4, 8, 16, 32}) {
        const auto taps = ShutterPlan(s, 24, {n, 180}).at(.5);
        check(taps.count == n, "Wrong sample count");
        auto image = d.expose(s, taps);
        double error = 0, energy = 0, quad = 0, raster = 0;
        int changed = 0, peak = 0;
        for (int x = 0; x < w; ++x) {
            const double p = x + .5;
            const double truth = (crossing(p + 4) - crossing(p - 4)) / (2 * half);
            int hits = 0, ideal = 0;
            for (int i = 0; i < n; ++i) {
                const double t = (2 * i + 1 - n) * half / n;
                const double pos = center(t);
                // D3D11 snaps edges to 1/256 px. The left edge owns its samples.
                const double snapped = std::round(pos * 256) / 256;
                ideal += p >= pos - 4 && p < pos + 4;
                hits += p >= snapped - 4 && p < snapped + 4;
            }
            const double coverage = double(hits) / n;
            const int target = code(coverage);
            changed += ideal != hits;
            for (int y = h / 2 - 4; y < h / 2 + 4; ++y)
                for (int k = 0; k < 3; ++k)
                    peak = std::max(peak, std::abs(image.at(x, y, k) - target));
            const double measured = decode(image.at(x, h / 2));
            energy += measured;
            error += std::abs(measured - truth) / 32;
            quad += std::abs(double(ideal) / n - truth) / 32;
            raster += std::abs(coverage - truth) / 32;
        }
        std::cout << "  N " << n << " quadrature " << quad << " raster " << raster << " readback " << error
                  << " edge changes " << changed << " peak code error " << peak << " area " << energy << '\n';
        check(changed == (n == 8 ? 4 : 0), "Unexpected edge ties in calibration geometry");
        check(peak <= 2, "Decoded silhouette differs from snapped midpoint coverage");
        check(std::abs(energy - 8) < .10, "The bar gained or lost light");
        check(error < previous, "Temporal integration did not converge");
        if (n == 1)
            first = error;
        if (n == 32)
            check(error < .015 && first > 20 * error, "Insufficient improvement over one sample");
        previous = error;
    }
}

// A plate covers the entire field for exactly one of the four exposure times.
Scene pulse(Style style, float light, int slot = 0) {
    auto s = base(style);
    auto& e = s.entities[1];
    e.emission = light;
    for (int i = 0; i < 4; ++i)
        key(e, (2 * i + 1) / 8.f, i == slot ? 0.f : 32.f);
    return s;
}
Frame four(Device& d, Scene& s) {
    return d.expose(s, ShutterPlan(s, 1, {4, 360}).at(.5));
}
void uniform(const Frame& image, std::array<int, 3> rgb, int bound = 2) {
    int peak = 0;
    for (size_t i = 0; i < image.data.size(); i += 4) {
        for (int k = 0; k < 3; ++k)
            peak = std::max(peak, std::abs(image.data[i + k] - rgb[k]));
        if (image.data[i + 3] != 255)
            throw std::runtime_error("Nonopaque frame alpha");
    }
    std::cout << "  Target " << rgb[0] << ' ' << rgb[1] << ' ' << rgb[2] << " observed " << image.at(0, 0, 0)
              << ' ' << image.at(0, 0, 1) << ' ' << image.at(0, 0, 2) << " worst " << peak << '\n';
    check(peak <= bound, "Full-frame exposure has incorrect levels");
}
void gray(const Frame& image, int value, int bound = 2) {
    uniform(image, {value, value, value}, bound);
}

void compositing(Device& d) {
    auto s = pulse(Style::Clean, 1);
    SurfaceMaterial coating;
    coating.id = 3;
    coating.alpha = Alpha::Blend;
    coating.opacity = .5f;
    s.materials.push_back(coating);
    s.entities[0].color = {0, 1, 0};
    s.entities[0].emission = 1;
    s.entities[1].color = {1, 0, 0};
    s.entities[1].material = 3;
    // Red at 50% opacity for one quarter of the time over continuous green.
    uniform(four(d, s), {code(.125), code(.875), 0});
    for (const auto style : {Style::Realistic, Style::Cinematic}) {
        auto early = pulse(style, 8, 0), late = pulse(style, 8, 3);
        const auto onset = four(d, early), end = four(d, late);
        gray(onset, code(2, style));
        check(onset.data == end.data, "HDR dose depends on whether the pulse occurred first or last");
    }
}
void bloom(Device& d) {
    // A constant field has unit DC gain through every filtering pass. At
    // quarter duty, pulse 1 stays below threshold and pulse 4 contributes 0.5.
    for (float peak : {1.f, 4.f}) {
        auto s = pulse(Style::Clean, peak);
        s.environment.exposure = .25f;
        s.environment.bloom = 1;
        s.environment.threshold = .5f;
        const auto image = four(d, s);
        gray(image, code(peak == 1 ? .0625 : .375));
        check(d.renderer.stats().bloomPasses == 11 && d.renderer.stats().bloomBytes > 0,
              "Expected a single six-level bloom pass chain");
    }
}
void palette(Device& d) {
    // Binary fractions that select different palette bins if each individual
    // tap is quantized, decoded to linear, and then averaged.
    for (auto style : {Style::Pixel16, Style::Pixel32}) {
        const float peak = style == Style::Pixel16 ? 83.f / 128 : 109.f / 128;
        auto s = pulse(style, peak);
        s.environment.bloom = 3;
        s.environment.threshold = 0;
        gray(four(d, s), code(peak * .25, style), 0);
        check(!d.renderer.stats().bloomBytes && !d.renderer.stats().bloomPasses,
              "Retro bloom was not bypassed");
    }
}
void continuity(Device& d) {
    auto s = movingBar();
    const auto expected = d.expose(s, ShutterPlan(s, 24, {16, 180}).at(.5));
    auto pan = movingBar();
    pan.entities[1].keys.clear();
    auto left = pan.camera, right = pan.camera;
    left.position.x = left.target.x = 6;
    right.position.x = right.target.x = -6;
    pan.keys = {{.375f, left}, {.625f, right}};
    auto seen = d.expose(pan, ShutterPlan(pan, 24, {16, 180}).at(.5));
    check(seen.data == expected.data, "Equivalent camera and object translations disagree");
    // A cut through the nominal sample must not wash either shot into the other.
    auto cut = base();
    key(cut.entities[1], 0, 0);
    key(cut.entities[1], .5f, 32, true);
    const ShutterPlan shots(cut, 2, {8, 360});
    gray(d.expose(cut, shots.at(std::nextafter(.5, 0.))), 255);
    gray(d.expose(cut, shots.at(.5)), 0);
}

void ink(Device& d) {
    auto s = movingBar();
    s.style = Style::Cartoon;
    const auto f = d.expose(s, ShutterPlan(s, 24, {4, 180}).at(.5));
    constexpr double inkColor[]{.086, .055, .115};
    int peak = 0;
    for (int x = 0; x < w; ++x)
        for (int k = 0; k < 3; ++k) {
            double energy = 0;
            // Four integer coverage intervals [L, L+8). Both the black
            // backing and the white plate own a one-pixel border at each edge.
            for (int left : {83, 89, 95, 101}) {
                const int i = x - left;
                if (i == -1 || i == 0 || i == 7 || i == 8)
                    energy += toLinear(inkColor[k]);
                else if (i > 0 && i < 7)
                    energy += 1;
            }
            peak = std::max(peak, std::abs(f.at(x, h / 2, k) - code(energy / 4)));
        }
    std::cout << "  Moving ink peak code error " << peak << '\n';
    check(peak <= 2, "Cartoon borders did not follow the four silhouettes");
}
double inverseFilmic(int n) {
    const double y = decode(n), a = 2.51 - 2.43 * y, b = .03 - .59 * y;
    return (std::sqrt(b * b + .56 * a * y) - b) / (2 * a);
}
void contact(Device& d, bool emitting) {
    auto s = base(Style::Cinematic);
    // Equal radiance and matching normals on both sheets. Only ambient
    // lighting should reveal the depth step in the color buffer.
    s.environment.ambient = emitting ? 0.f : 1.f;
    for (auto& sheet : s.entities) {
        sheet.color = emitting ? Vec3{1, 1, 1} : Vec3{.5f, .5f, .5f};
        sheet.emission = emitting ? .375f : 0.f;
        sheet.roughness = .8f;
        sheet.metallic = 0;
    }
    auto& plate = s.entities[1];
    plate.size = {2, 2, .01f};
    plate.position.y = .18f;
    key(plate, .25f, 0);
    key(plate, .75f, 32);
    const auto plan = ShutterPlan(s, 1, {1, 0});
    const auto on = d.expose(s, plan.at(.25));
    check(d.renderer.pick(s, .5f, .5f) == 9, "Missing center plate at the first instant");
    const auto off = d.expose(s, plan.at(.75));
    check(d.renderer.pick(s, .5f, .5f) == 8, "Center plate remained at the second instant");
    auto times = ShutterPlan(s, 1, {2, 360}).at(.5);
    check(times.count == 2 && times.times[0] == .25 && times.times[1] == .75, "Mismatched plate instants");
    const auto pair = d.expose(s, times);
    std::swap(times.times[0], times.times[1]);
    check(d.expose(s, times).data == pair.data, "Plate exposure depends on the final depth buffer");
    if (emitting) {
        const int expected = code(.375, s.style);
        gray(on, expected, 1);
        gray(off, expected, 1);
        gray(pair, expected, 1);
    }
    int contrast = 0, peak = 0, change = 0;
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            // The plate spans [80,112) x [48,80). Count only exposed floor
            // beyond its filter footprint, never differences on the plate.
            if (i < 79 || i >= 113 || j < 47 || j >= 81)
                contrast += off.at(i, j, 1) - on.at(i, j, 1) >= 8;
            for (int k = 0; k < 3; ++k) {
                const int a = on.at(i, j, k), b = off.at(i, j, k);
                const int expected = code((inverseFilmic(a) + inverseFilmic(b)) * .5, s.style);
                peak = std::max(peak, std::abs(expected - pair.at(i, j, k)));
                change = std::max({change, std::abs(a - b), std::abs(pair.at(i, j, k) - b)});
            }
            if (on.at(i, j, 3) != 255 || off.at(i, j, 3) != 255 || pair.at(i, j, 3) != 255)
                throw std::runtime_error("Nonopaque contact exposure");
        }
    std::cout << "  Floor pixels with eight-code contrast " << contrast << " peak error " << peak
              << " maximum RGB change " << change << '\n';
    check(peak <= 2, "Contact shading applied after accumulation");
    if (emitting)
        check(change <= 1, "Contact shading changed equal emission");
    else
        check(contrast >= 10, "Missing ambient contact shading on the receiver");
}
void resets(Device& d) {
    for (auto style :
         {Style::Pixel16, Style::Pixel32, Style::Clean, Style::Cartoon, Style::Realistic, Style::Cinematic}) {
        auto s = movingBar();
        s.style = style;
        if (style == Style::Clean)
            s.renderScale = .75f;
        // The authored center matches the cubic midpoint, independently of the sampler.
        d.renderer.draw(s, w, h, false);
        const auto sharp = d.renderer.pixels();
        d.expose(s, ShutterPlan(s, 24, {4, 180}).at(.5));
        for (auto q : {Shutter{32, 0}, Shutter{1, 180}}) {
            auto image = d.expose(s, ShutterPlan(s, 24, q).at(.5));
            check(image.data == sharp && d.renderer.pick(s, .5f, .5f) == 9,
                  "Instant sample differs from legacy draw or lost the foreground ID");
        }
    }
}
void invalidLastSample(Device& d) {
    auto s = movingBar();
    const auto good = ShutterPlan(s, 24, {4, 180}).at(.5);
    auto before = d.expose(s, good);
    const auto pose = s.entities[1].position;
    const double time = s.sampleTime;
    for (double bad : {-1., std::nextafter(1., 2.), std::numeric_limits<double>::quiet_NaN(),
                       std::numeric_limits<double>::infinity()}) {
        auto wrong = good;
        wrong.times[3] = bad;
        bool rejected = false;
        try {
            d.renderer.drawExposure(s, w, h, wrong);
        } catch (const std::exception&) {
            rejected = true;
        }
        check(rejected && s.sampleTime == time && s.entities[1].position == pose &&
                  d.renderer.pixels() == before.data,
              "Invalid final time partially executed its shutter");
    }
    check(d.expose(s, good).data == before.data, "A rejected shutter contaminated subsequent draws");
}
} // namespace

int main(int argc, char** argv) {
    const std::string_view option = argc > 1 ? argv[1] : "";
    if (argc > 2 || (argc == 2 && option != "--amd" && option != "--hardware" && option != "--warp")) {
        std::cerr << "Usage: test-qa-exposure [--amd|--hardware|--warp]\n";
        return 2;
    }
    try {
        Device d(option);
        group("Shot boundaries", windows);
        group("Cubic silhouette convergence", [&] { convergence(d); });
        group("Alpha and HDR integration", [&] { compositing(d); });
        group("Bloom after exposure integration", [&] { bloom(d); });
        group("Post-integration palette", [&] { palette(d); });
        group("Camera motion and object cut", [&] { continuity(d); });
        group("Moving cartoon borders", [&] { ink(d); });
        group("Emission-only plate motion", [&] { contact(d, true); });
        group("Instant ambient contact shading", [&] { contact(d, false); });
        group("Legacy path restoration", [&] { resets(d); });
        group("Invalid final time", [&] { invalidLastSample(d); });
        std::cout << "Shutter QA ran " << checks << " checks in " << draws
                  << " valid exposures. Failed groups " << failed << '\n';
        return failed ? 1 : 0;
    } catch (const std::exception& e) {
        std::cerr << "Shutter QA unavailable. " << e.what() << '\n';
        return 1;
    }
}
