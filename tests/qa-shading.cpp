#include "engine/files.hpp"
#include "engine/renderer.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string_view>

using namespace meridian;
namespace {
using Microsoft::WRL::ComPtr;
using Pixels = std::vector<uint8_t>;
int checks = 0;
void expect(bool ok, const char* label) {
    if (!ok)
        throw std::runtime_error(label);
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
        std::cout << "D3D11 shading on " << (software ? "WARP" : "hardware") << '\n';
    }
    Pixels draw(const Scene& s, int w, int h) {
        r.draw(s, w, h, false);
        if (!r.warning().empty())
            throw std::runtime_error(r.warning());
        return r.pixels();
    }
};
const char* name(Style style) {
    switch (style) {
    case Style::Pixel16:
        return "Pixel16";
    case Style::Pixel32:
        return "Pixel32";
    case Style::Realistic:
        return "Realistic";
    case Style::Cinematic:
        return "Cinematic";
    default:
        return "Clean";
    }
}

void neutral(Device& t) {
    // Probe both sides of every retro transfer boundary using a fixed viewport
    // throughout. A stale packed RGB surface changes the blue transitions.
    constexpr int w = 504, h = 120;
    Scene s;
    s.dimension = Dimension::Flat;
    s.camera = defaultCamera(s.dimension);
    s.camera.span = h;
    s.environment.shadows = false;
    int probes = 0, tinted = 0, wrongBin = 0, mismatches = 0;
    for (Style style : {Style::Clean, Style::Pixel16, Style::Clean, Style::Pixel32, Style::Pixel16}) {
        s.style = style;
        const int steps = style == Style::Pixel16 ? 15 : 63;
        s.entities.clear();
        for (int i = 0; i < 126; ++i) {
            auto& p = s.entities.emplace_back();
            p.id = i + 1;
            p.shape = Shape::Plane;
            p.position = {float(4 * i + 2 - w / 2), 0, 0};
            p.size = {4, 130, .01f};
            const float level = ((i / 2) % steps + .5f) / steps + (i % 2 ? .00125f : -.00125f);
            p.color = {level, level, level};
        }
        validate(s);
        const auto pixels = t.draw(s, w, h);
        const auto stats = t.r.stats();
        const bool retro = style <= Style::Pixel32;
        expect(stats.width == w && stats.height == h &&
                   stats.targetBytes == uint64_t(w) * h * (retro ? 16 : 12),
               "Same-sized style switch retained wrong target accounting");
        if (!retro)
            continue;
        for (int i = 0; i < 126; ++i) {
            const auto j = 4 * (w * (h / 2) + i * 4 + 2);
            const int bin = ((i / 2) % steps) + i % 2;
            const int code = int(std::lround(255. * bin / steps));
            const int r = pixels[j], g = pixels[j + 1], b = pixels[j + 2];
            tinted += r != g || r != b;
            wrongBin += std::lround(r * steps / 255.) != bin || std::lround(g * steps / 255.) != bin ||
                        std::lround(b * steps / 255.) != bin;
            if (r != code || g != code || b != code) {
                if (++mismatches <= 12)
                    std::cout << "  " << name(style) << " bar " << i << " at " << i * 4 + 2 << ',' << h / 2
                              << " gray " << s.entities[i].color.x << " bin " << bin << '/' << steps
                              << " expected " << code << " observed " << r << ' ' << g << ' ' << b << '\n';
            } else
                ++checks;
            ++probes;
        }
    }
    std::cout << "  " << probes << " probes at fixed size, " << tinted << " tinted, " << wrongBin
              << " wrong palette bin, " << mismatches << " code mismatches\n";
    expect(!mismatches, "Neutral sample differs from the expected display RGB code");
}

void sloped(Device& t) {
    // Rotate the camera, receiver, source and blocker by 23 degrees around Y.
    // Work in the receiver frame, in which the center of the blocker projects
    // along (-a*t,-b*t) for height t above the plane.
    const double angle = 23 * std::numbers::pi / 180;
    const auto transform = [&](double x, double y, double z) {
        return Vec3{float(x * std::cos(angle) + z * std::sin(angle)), float(y),
                    float(z * std::cos(angle) - x * std::sin(angle))};
    };
    constexpr int n = 257;
    Scene s;
    s.camera.position = transform(0, 0, -4);
    s.camera.target = {};
    s.camera.fov = float(360 * std::atan(.5) / std::numbers::pi);
    s.environment.ambient = .03f;
    s.environment.intensity = 2.5f;
    s.environment.shadows = true;
    Entity receiver;
    receiver.id = 1;
    receiver.shape = Shape::Plane;
    receiver.rotation.y = 23;
    receiver.color = {.75f, .75f, .75f};
    receiver.size = {8, 8, .01f};
    receiver.metallic = 0;
    receiver.roughness = 1;
    Entity box;
    box.id = 2;
    box.position = transform(0, 0, -.25);
    box.rotation.y = 23;
    box.size = {.45f, .45f, .5f};
    constexpr double slopes[][2] = {{1.45, .82}, {-.85, 1.37}, {-1.53, -.94}, {.74, -1.4}};
    int changes = 0, minimum = 255;
    for (auto style : {Style::Clean, Style::Realistic}) {
        s.style = style;
        for (auto [a, b] : slopes) {
            s.environment.sun = transform(a, b, -1);
            s.entities = {receiver};
            validate(s);
            const auto cast = t.draw(s, n, n);
            expect(t.r.stats().shadowInstances == 1, "Self-shadow test omitted receiver");
            s.entities[0].castShadow = false;
            const auto plain = t.draw(s, n, n);
            for (int y = 48; y <= 208; ++y)
                for (int x = 48; x <= 208; ++x) {
                    const int i = 4 * (y * n + x);
                    changes +=
                        cast[i] != plain[i] || cast[i + 1] != plain[i + 1] || cast[i + 2] != plain[i + 2];
                }
            s.entities = {receiver, box};
            const auto withBox = t.draw(s, n, n);
            auto difference = [&](double height) {
                const int x = 128 + int(std::lround(-a * height * n / 4));
                const int y = 128 + int(std::lround(b * height * n / 4));
                expect(t.r.pick(s, (x + .5f) / n, (y + .5f) / n) == 1, "Contact probe landed on blocker");
                const int i = 4 * (y * n + x) + 1;
                return int(plain[i]) - withBox[i];
            };
            // The silhouette reaches 0.2572 in either axis. The closest ray
            // samples visible floor within approximately three pixels of it.
            for (double height : {.22, .35, .5})
                minimum = std::min(minimum, difference(height));
            expect(std::abs(difference(.85)) <= 1, "Shadow extended past projected blocker");
        }
    }
    std::cout << "  Tilted receiver " << changes << " changed of " << 8 * 161 * 161
              << ", smallest contact drop " << minimum << '\n';
    expect(!changes, "Slope created self-shadow artifacts");
    expect(minimum >= 24, "Bias removed nearby caster shadows");
}

Scene studio() {
    const auto relative = fs::path("docs") / "checks" / "studio.meridian";
    for (const auto& dir : {fs::path(__FILE__).parent_path().parent_path(), fs::current_path(),
                            fs::current_path().parent_path()}) {
        if (fs::is_regular_file(dir / relative))
            return loadScene(utf8((dir / relative).wstring()));
    }
    throw std::runtime_error("Missing docs/checks/studio.meridian");
}
void calibration(Device& t) {
    auto s = studio();
    constexpr int w = 1280, h = 720;
    const auto index = [](int x, int y) { return 4 * (w * y + x); };
    int errors = 0;
    for (auto style : {Style::Pixel16, Style::Pixel32, Style::Realistic, Style::Cinematic}) {
        s.style = style;
        s.environment.shadows = false;
        const auto off = t.draw(s, w, h);
        s.environment.shadows = true;
        const auto on = t.draw(s, w, h);
        expect(t.r.pick(s, 472.5f / w, 202.5f / h) == 28, "Studio card ROI no longer targets ID 28");
        int unequal = 0, changed = 0;
        if (style <= Style::Pixel32) {
            const int step = style == Style::Pixel16 ? 4 : 2;
            for (const auto* pixels : {&off, &on})
                for (int y = 0; y < h; y += step)
                    for (int x = 0; x < w; x += step) {
                        const auto j = index(x, y);
                        const auto& p = *pixels;
                        unequal += p[j] != p[j + 1] || p[j] != p[j + 2];
                    }
        }
        for (int y = 112; y < 300; ++y)
            for (int x = 452; x < 492; ++x) {
                const auto j = index(x, y);
                changed += off[j] != on[j] || off[j + 1] != on[j + 1] || off[j + 2] != on[j + 2];
            }
        auto drop = [&](int x, int y) {
            const auto j = index(x, y) + 1;
            return int(off[j]) - on[j];
        };
        const int a = drop(337, 595), b = drop(565, 637), c = drop(1066, 490);
        std::cout << "  " << name(style) << " card mismatch " << changed;
        if (style <= Style::Pixel32)
            std::cout << ", unequal retro blocks " << unequal;
        std::cout << ", contact drops " << a << ' ' << b << ' ' << c << '\n';
        errors += changed || unequal || a < 24 || b < 24 || (style >= Style::Realistic && c < 24);
    }
    expect(!errors, "Studio neutral references, card acne or lost contacts");
}
} // namespace

int main(int argc, char** argv) {
    int failures = 0;
    try {
        Device t(argc > 1 && std::string_view(argv[1]) == "--warp");
        auto test = [&](const char* label, auto action) {
            const auto start = std::chrono::steady_clock::now();
            try {
                action(t);
                const double ms =
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                        .count();
                std::cout << "PASS " << label << " including readback " << ms << " ms\n";
            } catch (const std::exception& e) {
                ++failures;
                std::cout << "FAIL " << label << " | " << e.what() << '\n';
            }
        };
        test("Same-size retro boundaries", neutral);
        test("Tilted receiver and near contact", sloped);
        test("Studio calibration", calibration);
    } catch (const std::exception& e) {
        ++failures;
        std::cout << "FAIL Shading setup | " << e.what() << '\n';
    }
    std::cout << checks << " shading assertions passed, " << failures << " cases failed\n";
    return failures ? 1 : 0;
}
