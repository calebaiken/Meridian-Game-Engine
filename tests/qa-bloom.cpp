#include "engine/renderer.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

using namespace meridian;
namespace {
using Microsoft::WRL::ComPtr;
using Pixels = std::vector<uint8_t>;
int checks = 0;
void expect(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
    ++checks;
}
struct Device {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    Renderer r;
    explicit Device(bool software) {
        auto init = [&](D3D_DRIVER_TYPE driver) {
            return D3D11CreateDevice(nullptr, driver, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                     device.ReleaseAndGetAddressOf(), nullptr, dc.ReleaseAndGetAddressOf());
        };
        software = software || FAILED(init(D3D_DRIVER_TYPE_HARDWARE));
        if (software && FAILED(init(D3D_DRIVER_TYPE_WARP)))
            throw std::runtime_error("D3D11 unavailable");
        r.init(device.Get(), dc.Get());
        std::cout << "D3D11 bloom on " << (software ? "WARP" : "hardware") << '\n';
    }
    Pixels draw(const Scene& s, int width, int height) {
        validate(s);
        r.draw(s, width, height, false);
        if (!r.warning().empty())
            throw std::runtime_error(r.warning());
        return r.pixels();
    }
};
Scene panel() {
    Scene s;
    s.camera.position = {0, 0, -4};
    s.camera.target = {};
    s.camera.fov = 90;
    s.style = Style::Realistic;
    s.environment.intensity = s.environment.ambient = 0;
    s.environment.shadows = false;
    Entity p;
    p.id = 1;
    p.shape = Shape::Plane;
    p.size = {256, 256, .01f};
    p.color = {1, 1, 1};
    p.emission = .125f;
    s.entities.push_back(p);
    return s;
}
double linear(double x) {
    return x <= .04045 ? x / 12.92 : std::pow((x + .055) / 1.055, 2.4);
}
int display(double x, Style style) {
    if (style >= Style::Realistic)
        x = x * (2.51 * x + .03) / (x * (2.43 * x + .59) + .14);
    x = std::clamp(x, 0., 1.);
    return int(std::lround(255 * (x <= .0031308 ? 12.92 * x : 1.055 * std::pow(x, 1 / 2.4) - .055)));
}
bool inactive(const RenderStats& stats) {
    return stats.bloomBytes == 0 && stats.bloomPasses == 0;
}
void bypass(Device& t) {
    auto s = panel();
    s.environment.threshold = 0;
    s.environment.exposure = .25f;
    const auto base = t.draw(s, 71, 53);
    expect(s.environment.bloom == 0 && inactive(t.r.stats()), "Bloom must be opt-in");
    s.environment.bloom = 3;
    expect(t.draw(s, 71, 53) != base && !inactive(t.r.stats()), "Bloom did not activate");
    for (auto dim : {Dimension::Flat, Dimension::Layered, Dimension::Space})
        for (auto style : {Style::Pixel16, Style::Pixel32, Style::Clean, Style::Cartoon, Style::Realistic,
                           Style::Cinematic}) {
            if (dim != Dimension::Flat && style > Style::Pixel32)
                continue;
            s.style = style;
            s.dimension = dim;
            s.environment.bloom = 3;
            const auto enabled = t.draw(s, 71, 53);
            expect(inactive(t.r.stats()), "Bypass allocated bloom targets or submitted passes");
            s.environment.bloom = 0;
            expect(t.draw(s, 71, 53) == enabled, "Bypass changed rendered pixels");
        }
}
void allocations(Device& t) {
    auto s = panel();
    s.style = Style::Clean;
    s.environment.threshold = 0;
    constexpr int sizes[][2] = {{259, 131}, {1, 1},   {1, 33}, {2, 1},   {3, 5},
                                {5, 3},     {31, 17}, {65, 3}, {127, 79}};
    for (auto [width, height] : sizes) {
        const auto baseline = t.draw(s, width, height);
        const auto off = t.r.stats();
        expect(inactive(off), "Disabling retained pyramid");
        s.environment.bloom = .5f;
        const auto pixels = t.draw(s, width, height);
        const auto stats = t.r.stats();
        int w = width, h = height;
        uint64_t bytes = 0;
        unsigned levels = 0;
        for (int scale = 2; scale <= 64; scale *= 2) {
            w = (width + scale - 1) / scale;
            h = (height + scale - 1) / scale;
            bytes += uint64_t(w) * h * 4;
            ++levels;
            if (w == 1 && h == 1)
                break;
        }
        expect(stats.bloomBytes == bytes && stats.targetBytes == off.targetBytes + bytes,
               "Pyramid payload or viewport accounting");
        expect(stats.bloomPasses == 2 * levels - 1, "Pyramid depth or pass count");
        const int code = display(.125 * 1.5, s.style);
        for (size_t i = 0; i < pixels.size(); ++i)
            if (i % 4 != 3 && std::abs(int(pixels[i]) - code) > 2)
                throw std::runtime_error("Nonuniform gain at a pyramid edge");
        if (width == 259 || (width == 1 && height == 1))
            std::cout << "  " << width << 'x' << height << " bloom " << stats.bloomBytes << " bytes in "
                      << stats.bloomPasses << " passes\n";
        s.environment.bloom = 0;
        expect(t.draw(s, width, height) == baseline && inactive(t.r.stats()),
               "Disabled bloom left stale color");
    }
}
void exposure(Device& t) {
    auto s = panel();
    auto& p = s.entities[0];
    auto& e = s.environment;
    // Use red, green and blue peaks. A luminance gate or independent
    // component thresholds will change the dimmer channels.
    int peak = 0;
    for (auto style : {Style::Realistic, Style::Cinematic, Style::Clean, Style::Cartoon}) {
        s.style = style;
        s.dimension = style == Style::Cinematic ? Dimension::Layered : Dimension::Space;
        for (Vec3 color : {Vec3{1, .5f, .25f}, Vec3{.25f, 1, .5f}, Vec3{.5f, .25f, 1}}) {
            p.color = color;
            e.threshold = 1;
            e.exposure = 4;
            for (float strength : {.5f, 1.f}) {
                p.emission = strength;
                e.bloom = 0;
                const auto base = t.draw(s, 97, 81);
                e.bloom = 2;
                expect(t.draw(s, 97, 81) == base, "High exposure triggered below-threshold bloom");
            }
            p.emission = 2;
            e.exposure = .125f;
            e.bloom = 1.5f;
            const auto boosted = t.draw(s, 97, 81);
            // The peak is two in scene units. Unit-DC bloom adds 1.5
            // before exposure, even though the exposed peak is only .25.
            for (int k = 0; k < 3; ++k) {
                const int expected = display(3.5 * linear(color[k]) * .125, style);
                const int value = boosted[4 * (97 * 40 + 48) + k];
                peak = std::max(peak, std::abs(value - expected));
                if (std::abs(value - expected) > 3)
                    std::cout << "  Style " << int(style) << " channel " << k << " expected " << expected
                              << ", got " << value << '\n';
                expect(std::abs(value - expected) <= 3, "Bloom energy, hue, exposure or composite order");
            }
        }
    }
    std::cout << "  Maximum uniform color error " << peak << '\n';
}

// A vertical stripe covering whole pixels is constant in Y. For power-of-two
// widths every reduction is an exact pair average. Expansion into either
// child gives a 3/8, 4/8, 1/8 tent, reversed for the right child.
using Row = std::vector<double>;
double at(const Row& row, int x) {
    return row[std::clamp(x, 0, int(row.size()) - 1)];
}
double packed(double x, int bound) {
    if (x == 0 || !bound)
        return x;
    // Enclose adjacent R11 code values without requiring a particular
    // hardware rounding mode at each intermediate storage step.
    const double step = std::ldexp(1., std::max(-14, std::ilogb(x)) - 6);
    return step * (bound > 0 ? std::ceil(x / step) : std::floor(x / step));
}
Row stripeProfile(int left, int bound) {
    std::array<Row, 7> level;
    level[0].resize(64);
    for (int x = left; x < left + 8; ++x)
        level[0][x] = .5;
    for (int m = 1; m <= 6; ++m) {
        const auto& src = level[m - 1];
        for (size_t i = 0; i < src.size(); i += 2)
            level[m].push_back(packed((src[i] + src[i + 1]) / 2, bound));
    }
    for (int m = 5; m >= 1; --m) {
        const auto& src = level[m + 1];
        auto& dest = level[m];
        for (int i = 0; i < int(dest.size()); ++i) {
            const int k = i / 2, d = i % 2 ? 1 : -1;
            const double value = (3 * at(src, k + d) + 4 * src[k] + at(src, k - d)) / 8;
            dest[i] = packed(.68 * value + .32 * dest[i], bound);
        }
    }
    Row result;
    for (int x = 0; x < 64; ++x) {
        const int k = x / 2, d = x % 2 ? 1 : -1;
        result.push_back((3 * level[1][k] + at(level[1], k + d)) / 4);
    }
    return result;
}
void stripe(Device& t) {
    auto s = panel();
    auto& back = s.entities.front();
    back.position.z = 1;
    back.color = {};
    back.emission = 0;
    auto band = back;
    band.id = 2;
    band.size = {1, 12, .01f};
    band.color = {1, 0, 0};
    band.emission = 1;
    s.entities.push_back(band);
    s.environment.threshold = .5f;
    s.environment.bloom = 1.5f;
    int peak = 0;
    Pixels initial;
    for (int left : {24, 0, 56, 24}) {
        s.entities[1].position = {(left + 4 - 32) / 8.f, 0, 0};
        const auto pixels = t.draw(s, 64, 64);
        const auto lo = stripeProfile(left, -1), hi = stripeProfile(left, 1), ref = stripeProfile(left, 0);
        for (int i = 0; i < 64; ++i) {
            const bool source = left <= i && i < left + 8;
            auto code = [&](double glow) { return display((source ? 1 : 0) + 1.5 * glow, s.style); };
            for (int row = 0; row < 64; ++row) {
                size_t j = 4 * (row * 64 + i);
                const int actual = pixels[j];
                peak = std::max(peak, std::abs(actual - code(ref[i])));
                if (actual < code(lo[i]) - 1 || actual > code(hi[i]) + 1 || pixels[j + 1] || pixels[j + 2]) {
                    std::cout << "  Stripe " << left << " pixel " << i << ' ' << row << " got " << actual
                              << " expected " << code(lo[i]) << " to " << code(hi[i]) << '\n';
                    throw std::runtime_error("Bloom spatial response outside packed reference");
                }
            }
        }
        if (initial.empty()) {
            initial = pixels;
            std::cout << "  Red profile";
            for (int x = 0; x < 64; ++x)
                std::cout << ' ' << int(pixels[4 * (32 * 64 + x)]);
            std::cout << '\n';
        } else if (left == 24)
            expect(pixels == initial, "Moving stripe left temporal residue");
        expect(t.r.pick(s, (left + 4.5f) / 64, .5f) == 2 &&
                   t.r.pick(s, (left ? left - .5f : 8.5f) / 64, .5f) == 1,
               "Bloom changed object coverage");
    }
    std::cout << "  16384 spatial probes, peak difference from unquantized profile " << peak << '\n';
}
} // namespace

int main(int argc, char** argv) {
    int failed = 0;
    try {
        Device t(argc > 1 && std::string_view(argv[1]) == "--warp");
        auto run = [&](const char* name, auto test) {
            try {
                test(t);
                std::cout << "PASS " << name << '\n';
            } catch (const std::exception& error) {
                ++failed;
                std::cout << "FAIL " << name << " | " << error.what() << '\n';
            }
        };
        run("Opt-in and inactive styles", bypass);
        run("Odd dimensions, DC gain and release", allocations);
        run("Peak extraction before exposure", exposure);
        run("Moving stripe and screen boundaries", stripe);
    } catch (const std::exception& error) {
        ++failed;
        std::cout << "FAIL Bloom test setup | " << error.what() << '\n';
    }
    std::cout << checks << " bloom assertions passed, " << failed << " cases failed\n";
    return failed ? 1 : 0;
}
