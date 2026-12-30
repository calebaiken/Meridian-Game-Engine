#include "rig-fixtures.hpp"
#include "engine/renderer.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <numbers>
#include <string_view>

using namespace meridian;
using rigchecks::expect;
namespace {
using Microsoft::WRL::ComPtr;
using Linear = std::array<double, 3>;
constexpr double pi = std::numbers::pi;
int worst = 0, comparisons = 0;

struct Frame {
    int w, h;
    std::vector<uint8_t> pixels;
    int at(int x, int y, int k) const { return pixels.at((y * w + x) * 4 + k); }
};
struct Device {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    Renderer renderer;
    explicit Device(bool software) {
        auto create = [&](D3D_DRIVER_TYPE driver) {
            return D3D11CreateDevice(nullptr, driver, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                     device.ReleaseAndGetAddressOf(), nullptr, dc.ReleaseAndGetAddressOf());
        };
        software = software || FAILED(create(D3D_DRIVER_TYPE_HARDWARE));
        if (software && FAILED(create(D3D_DRIVER_TYPE_WARP)))
            throw std::runtime_error("D3D11 unavailable");
        renderer.init(device.Get(), dc.Get());
        std::cout << "D3D11 tiled lighting on " << (software ? "WARP" : "hardware") << '\n';
    }
    Frame draw(const Scene& s, int w, int h) {
        validate(s);
        renderer.draw(s, w, h, false);
        if (!renderer.warning().empty())
            throw std::runtime_error(renderer.warning());
        return {w, h, renderer.pixels()};
    }
};

Scene panel(Style style = Style::Realistic) {
    Scene s;
    s.style = style;
    s.camera.position = {0, 0, -4};
    s.camera.target = {};
    s.camera.fov = 90;
    s.environment.intensity = s.environment.ambient = 0;
    s.environment.shadows = false;
    Entity e;
    e.id = 1;
    e.shape = Shape::Plane;
    e.size = {24, 24, .01f};
    e.color = {1, 1, 1};
    e.roughness = e.metallic = 1;
    e.castShadow = false;
    s.entities.push_back(e);
    return s;
}
Entity lamp(uint32_t id, Vec3 p, Vec3 color, float power, float range, LightKind kind = LightKind::Point) {
    Entity e;
    e.id = id;
    e.position = p;
    e.light.kind = kind;
    e.light.color = color;
    e.light.intensity = power;
    e.light.range = range;
    e.light.shadows = true;
    e.light.hideMesh = true;
    return e;
}

double linear(double x) {
    return x <= .04045 ? x / 12.92 : std::pow((x + .055) / 1.055, 2.4);
}
int display(double x, Style style) {
    if (style == Style::Realistic)
        x = x * (2.51 * x + .03) / (x * (2.43 * x + .59) + .14);
    x = std::clamp(x, 0., 1.);
    return int(std::lround(255 * (x <= .0031308 ? 12.92 * x : 1.055 * std::pow(x, 1 / 2.4) - .055)));
}
// The receiver is a white metal at maximum roughness. At this limit D=1/pi,
// Schlick F=1 and Smith visibility is 1/[2(N.L + N.V)]. The view and light
// angles vary over the panel. The reference has no tile grid or face atlas.
Linear direct(const Entity& e, double x, double y, Style style) {
    const auto& l = e.light;
    if (!e.enabled || l.kind == LightKind::Off || l.intensity <= 0)
        return {};
    const double dx = x - e.position.x, dy = y - e.position.y, dz = -e.position.z;
    const double d2 = dx * dx + dy * dy + dz * dz;
    if (dz <= 0 || d2 >= double(l.range) * l.range)
        return {};
    const double d = std::sqrt(d2), nl = dz / d, nv = 4 / std::sqrt(16 + x * x + y * y);
    double value = style == Style::Clean ? .3 * nl : nl / (2 * pi * (nl + nv));
    value *=
        l.intensity * std::pow(1 - std::pow(d / l.range, 4), 2) / std::pow(std::max(d, double(l.radius)), 2);
    if (l.kind == LightKind::Spot) {
        const double yaw = e.rotation.y * pi / 180, pitch = e.rotation.x * pi / 180;
        const double angle =
            ((dx * std::sin(yaw) + dz * std::cos(yaw)) * std::cos(pitch) - dy * std::sin(pitch)) / d;
        const double a = std::cos(l.outer * pi / 180), b = std::cos(l.inner * pi / 180);
        const double u = std::clamp((angle - a) / (b - a), 0., 1.);
        value *= u * u * (3 - 2 * u);
    }
    return {value * linear(l.color.x), value * linear(l.color.y), value * linear(l.color.z)};
}
int compare(const Frame& frame, int x, int y, const Linear& expected, Style style) {
    int error = 0;
    for (int k = 0; k < 3; ++k) {
        const int code = display(expected[k], style), observed = frame.at(x, y, k);
        const int delta = std::abs(observed - code);
        ++comparisons;
        if (delta > 3 && delta > worst)
            std::cout << "  Pixel " << x << ' ' << y << " channel " << k << " expected " << code
                      << ", observed " << observed << '\n';
        error = std::max(error, delta);
        worst = std::max(worst, delta);
    }
    return error;
}
void field(const Scene& s, const Frame& frame) {
    // Camera at z=-4, vertical FOV 90 degrees, receiver at z=0.
    int peak = 0, seams = 0, edges = 0, bright = 0;
    for (int j = 0; j < frame.h; ++j)
        for (int i = 0; i < frame.w; ++i) {
            const double x = (2 * i + 1 - frame.w) * 4. / frame.h;
            const double y = (frame.h - 2 * j - 1) * 4. / frame.h;
            Linear sum{};
            for (const auto& e : s.entities) {
                const auto light = direct(e, x, y, s.style);
                for (int k = 0; k < 3; ++k)
                    sum[k] += light[k];
            }
            const int delta = compare(frame, i, j, sum, s.style);
            peak = std::max(peak, delta);
            if (*std::max_element(sum.begin(), sum.end()) > .01) {
                ++bright;
                seams += i % 16 == 0 || i % 16 == 15 || j % 16 == 0 || j % 16 == 15;
                edges += i >= (frame.w / 16) * 16 || j >= (frame.h / 16) * 16;
            }
        }
    std::cout << "  Field " << frame.w << 'x' << frame.h << " lit " << bright << ", seam " << seams
              << ", partial tile " << edges << ", maximum code error " << peak << '\n';
    expect(bright > 100 && seams > 40, "Insufficient illuminated seam coverage");
    if (frame.w == 259)
        expect(edges > 50, "Insufficient illuminated partial tiles");
    expect(peak <= 3, "Field differs from scalar light sum");
}
void coverage(Device& t) {
    constexpr int w = 259, h = 131, tiles = 17 * 9;
    auto s = panel();
    for (int i = 0; i < 128; ++i) {
        // Center one small emitter on each of the 16 x 8 tile junctions.
        const float x = (32 * (1 + i % 16) - w) * 4.f / h;
        const float y = (h - 32 * (1 + i / 16)) * 4.f / h;
        Vec3 rgb{.3f + (i % 5) * .16f, .03f + (i % 7) * .15f, 1 - (i % 4) * .2f};
        auto e = lamp(10 + i, {x, y, -.19f}, rgb, .16f, .39f);
        if (i % 3 == 0)
            e.light.radius = .245f;
        s.entities.push_back(e);
    }
    const auto disjoint = t.draw(s, w, h);
    auto stats = t.renderer.stats();
    expect(stats.localLights == 128 && !stats.culledLights && stats.lightGridBytes == 16 * tiles,
           "Partial tile count or active light count");
    expect(stats.lightTileReferences >= 128 && stats.lightTileReferences < 128 * tiles / 2,
           "Local footprints fell back to full-screen lighting");
    field(s, disjoint);
    // Cross the eye plane so each of the 128 bits must be live in every tile.
    for (size_t i = 1; i < s.entities.size(); ++i) {
        auto& e = s.entities[i];
        e.position = {0, 0, -2};
        e.light.range = 14;
        e.light.intensity = (i % 32 == 0 || i % 32 == 1) ? 2.f : .025f;
    }
    const auto overlap = t.draw(s, w, h);
    expect(t.renderer.stats().lightTileReferences == 128 * tiles, "Full four-word mask lost references");
    field(s, overlap);
    s.entities.resize(3);
    s.entities[1].position = {120, 0, 5};
    s.entities[2].enabled = false;
    const auto dark = t.draw(s, w, h);
    stats = t.renderer.stats();
    expect(!stats.localLights && stats.culledLights == 1 && !stats.lightGridBytes &&
               !stats.lightTileReferences,
           "Empty light grid retained stale counters");
    for (size_t i = 0; i < dark.pixels.size(); i += 4)
        if (dark.pixels[i] || dark.pixels[i + 1] || dark.pixels[i + 2])
            throw std::runtime_error("Previous tile mask leaked into dark frame");
}
void spot(Device& t) {
    auto s = panel(Style::Clean);
    auto e = lamp(4, {-1.25f, 1.15f, -1.8f}, {.75f, .4f, 1}, 8, 3.8f, LightKind::Spot);
    e.rotation = {18, 26, -37};
    e.light.inner = 9;
    e.light.outer = 24;
    s.entities.push_back(e);
    field(s, t.draw(s, 181, 125));
    s.entities.back().rotation = {-22, 38, 71};
    field(s, t.draw(s, 177, 127));
}

constexpr int side = 256, tileCount = (side / 16) * (side / 16);
Frame twoViews(Device& t, const Scene& s) {
    validate(s);
    t.renderer.drawStill(s, side, side, 2);
    if (!t.renderer.warning().empty())
        throw std::runtime_error(t.renderer.warning());
    const auto stats = t.renderer.stats();
    expect(stats.exposureSamples == 1 && stats.lensSamples == 2 && stats.exposureViews == 2,
           "Two pupil samples must share one time");
    return {side, side, t.renderer.pixels()};
}

void nearEyeLight(Device& t) {
    auto s = panel(Style::Clean);
    s.camera.position = {};
    s.camera.target = {0, 0, 129};
    s.camera.fov = 5;
    s.camera.focusMeters = 129;
    s.entities[0].position.z = 129;
    // The light's enclosing box starts at w=2^-13, just ahead of the
    // eye-plane fallback. At 5 degrees the unclipped corner projects to
    // over 3 billion pixels. Conversion to int must follow viewport clipping.
    s.entities.push_back(lamp(2, {0, 0, 128 + 0x1p-13f}, {1, 1, 1}, 1, 128));
    // Translate the light into the receiver's local frame. The Clean
    // diffuse term depends only on incidence and distance to the light.
    auto relative = s.entities.back();
    relative.position.z -= s.entities[0].position.z;
    const double step = 2 * 129 * std::tan(2.5 * pi / 180) / side;
    for (bool open : {false, true}) {
        s.camera.apertureMm = open ? 250.f : 0.f;
        const auto frame = open ? twoViews(t, s) : t.draw(s, side, side);
        const auto stats = t.renderer.stats();
        int peak = 0;
        // The receiver is on the focus plane, so both rays hit the
        // pinhole position. Probe every tile, including its outer edges.
        for (int j = 0; j < side; ++j)
            for (int i = 0; i < side; ++i) {
                if ((i % 16 != 0 && i % 16 != 15) || (j % 16 != 0 && j % 16 != 15))
                    continue;
                const double x = (i + .5 - side / 2) * step, y = (side / 2 - j - .5) * step;
                peak = std::max(peak, compare(frame, i, j, direct(relative, x, y, s.style), s.style));
            }
        std::cout << "  Near-eye light, views " << stats.exposureViews << ", tile references "
                  << stats.lightTileReferences << ", center red " << frame.at(128, 128, 0)
                  << ", maximum code error " << peak << '\n';
        expect(stats.localLights == 1 && !stats.culledLights && stats.lightTileReferences == tileCount &&
                   stats.lightGridBytes == 16 * tileCount,
               "Large projected light must cover all tiles");
        expect(peak <= 3 && frame.at(128, 128, 0) > 140, "Large projected light lost receiver energy");
    }
    s.entities.back().enabled = false;
    expect(twoViews(t, s).at(128, 128, 0) == 0, "Removing the near-eye light must darken the receiver");
}

void displacedLight(Device& t) {
    // One opposed pair at r=R/sqrt(2) with a golden fraction of a quarter
    // turn. Evaluate it independently of both sampleLens and the tile code.
    constexpr double phase = pi * (2 - std::numbers::phi) / 2;
    const double tx = .125 * std::cos(phase) / std::numbers::sqrt2;
    const double ty = .125 * std::sin(phase) / std::numbers::sqrt2;
    for (float sign : {-1.f, 1.f}) {
        auto s = panel(Style::Clean);
        s.camera.focusMeters = .1f;
        // Even the closest lateral corner |x|=5 lies beyond the central
        // frustum at the farthest depth 4.25. Mirroring the light swaps
        // which pupil sees it and catches a grid built for just one ray.
        s.entities.push_back(lamp(2, {sign * 5.5f, sign * 1.5f, -.25f}, {1, 1, 1}, .125f, .5f));
        const auto sharp = t.draw(s, side, side);
        const auto central = t.renderer.stats();
        expect(!central.localLights && central.culledLights == 1 && !central.lightTileReferences,
               "Off-axis control light is visible in the central frustum");
        s.camera.apertureMm = 250;
        const auto frame = twoViews(t, s);
        const auto stats = t.renderer.stats();
        const double factor = 4. / s.camera.focusMeters - 1;
        int peak = 0, lit = 0, seams = 0;
        for (int j = 0; j < side; ++j)
            for (int i = 0; i < side; ++i) {
                // Intersect each ray through the focus plane with Z=4.
                // Average light in linear space before encoding for display.
                const double x = (i + .5 - side / 2) / 32, y = (side / 2 - j - .5) / 32;
                const auto a = direct(s.entities.back(), x - tx * factor, y - ty * factor, s.style);
                const auto b = direct(s.entities.back(), x + tx * factor, y + ty * factor, s.style);
                Linear sum{};
                for (int k = 0; k < 3; ++k)
                    sum[k] = .5 * (a[k] + b[k]);
                peak = std::max(peak, compare(frame, i, j, sum, s.style));
                if (sum[0] > .01) {
                    ++lit;
                    seams += i % 16 == 0 || i % 16 == 15 || j % 16 == 0 || j % 16 == 15;
                }
            }
        const int probeX = sign < 0 ? 43 : side - 44, probeY = sign < 0 ? 113 : side - 114;
        const int signal = frame.at(probeX, probeY, 0);
        std::cout << "  Pupil-only light, X sign " << sign << ", lit " << lit << ", seam " << seams
                  << ", tile references " << stats.lightTileReferences << ", red " << signal
                  << ", maximum code error " << peak << '\n';
        // Four tiles contain bright pixels. The projected box occupies
        // at most 5 by 5 tiles with the grid's one-pixel guard.
        expect(stats.localLights == 1 && !stats.culledLights && stats.lightGridBytes == 16 * tileCount &&
                   stats.lightTileReferences >= 4 && stats.lightTileReferences <= 25,
               "The union of pupil views missed or overexpanded the off-axis light");
        expect(lit > 400 && seams > 80 && peak <= 3 && signal > 130,
               "Pupil-only light differs from the two-ray scalar field");
        s.entities.back().enabled = false;
        const auto dark = twoViews(t, s);
        expect(!t.renderer.stats().localLights && dark.at(probeX, probeY, 0) == 0 &&
                   sharp.pixels == dark.pixels,
               "Pinhole and disabled-light controls must both be dark");
    }
}

void budget(Device& t) {
    auto s = panel(Style::Clean);
    s.environment.shadows = true;
    Entity blocker;
    blocker.id = 2;
    blocker.position = {-.75f, 0, -1};
    blocker.size = {.42f, .42f, .18f};
    s.entities.push_back(blocker);
    // Six faces per point light leave four cells after the first two points.
    // The third point must stay lit without shadows. Four later spots still fit.
    const Vec3 p{-1.5f, 0, -2}, green{0, 1, 0}, red{1, 0, 0};
    const auto unshadowed = lamp(12, p, red, 8, 6);
    s.entities.push_back(unshadowed);
    for (int i = 0; i < 4; ++i) {
        auto e = lamp(20 + i, p, green, 8, 6, LightKind::Spot);
        e.light.inner = 41;
        e.light.outer = 51;
        s.entities.push_back(e);
    }
    const auto next = lamp(11, p, green, 8, 6);
    s.entities.push_back(next);
    s.entities.push_back(lamp(10, p, green, 8, 6));
    auto probe = [&](const Entity& expected) {
        const auto image = t.draw(s, 97, 97);
        const auto stats = t.renderer.stats();
        expect(stats.shadowFaces == 16 && stats.unshadowedByBudget == 1 && stats.shadowFaceDraws > 0,
               "Mixed atlas budget or partial point allocation");
        expect(stats.shadowAtlasBytes == 16 * 256 * 256 * 4, "Unexpected full Clean atlas size");
        expect(compare(image, 48, 48, direct(expected, 0, 0, s.style), s.style) <= 3,
               "Atlas overflow dimmed an unshadowed light or chose the wrong owner");
        return image;
    };
    const auto initial = probe(unshadowed);
    std::reverse(s.entities.begin() + 2, s.entities.end());
    const auto reordered = probe(unshadowed);
    for (int c = 0; c < 3; ++c)
        expect(initial.at(48, 48, c) == reordered.at(48, 48, c), "Atlas tie depends on submission order");
    auto& last = s.entities.back();
    last.id = 9;
    const auto priority = probe(next);
    last.position.z += .05f;
    const auto moved = probe(last);
    std::cout << "  Atlas center red and green by ID " << initial.at(48, 48, 0) << ' '
              << initial.at(48, 48, 1) << ", new ID " << priority.at(48, 48, 0) << ' '
              << priority.at(48, 48, 1) << ", farther " << moved.at(48, 48, 0) << ' ' << moved.at(48, 48, 1)
              << '\n';
}

struct Fixture {
    rigchecks::Temp files;
    const fs::path sky = files.folder / L"uniform.hdr";
    ~Fixture() {
        std::error_code ec;
        fs::remove(sky, ec);
    }
};
void animatedCaster(Device& t) {
    Fixture fixture;
    std::ofstream out(fixture.sky, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 1\n";
    const uint8_t rgb[] = {32, 65, 128, 127};
    out.write(reinterpret_cast<const char*>(rgb), sizeof(rgb));
    out.close();
    auto s = panel();
    s.camera.fov = 32;
    auto& env = s.environment;
    env.sky = utf8(fixture.sky.wstring());
    env.showSky = false;
    env.skyGain = .75f;
    env.ambient = .8f;
    env.shadows = true;
    s.entities.push_back(lamp(4, {-3, 0, -3}, {1, .7f, .4f}, 45, 8));
    rigchecks::Builder b;
    b.doc["materials"] = rigchecks::Json::array({{{"doubleSided", true}}});
    b.prim()["material"] = 0;
    b.track("Lift", 0, "translation", {0, 1}, {0, 0, 0, 0, 3, 0});
    Entity e;
    e.id = 9;
    e.shape = Shape::Model;
    e.path = fixture.files.write(b);
    e.position = {-1.375f, .125f, -1.5f};
    e.size = {.8f, .8f, .001f};
    e.animation = {0, 1, 0, false};
    s.entities.push_back(e);
    // The center light ray goes through (-1.5,0,-1.5), inside the triangle
    // and exactly on the +X / +Z point-light boundary. The camera's left edge
    // at that depth is x=-0.717. Even the rightmost vertex is outside.
    constexpr int side = 145, center = side / 2;
    auto check = [&](double time, bool blocked, bool first) {
        sampleTransforms(s, float(time));
        const auto image = t.draw(s, side, side);
        const auto stats = t.renderer.stats();
        expect(stats.visible == 1 && stats.culled == 1 && stats.localLights == 1,
               "Off-screen caster entered the camera pass");
        expect(stats.skyLoads == unsigned(first) && stats.skyBytes > 0, "Animated pose reloaded the HDR sky");
        expect(t.renderer.pick(s, .5f, .5f) == 1, "Hidden caster changed the receiver's ID");
        if (s.entities.back().castShadow) {
            expect(stats.shadowFaces == 6 && stats.shadowFaceDraws >= 2 && stats.animatedBytes > 0,
                   "Off-screen pose missing from point shadow faces");
            expect(stats.shadowAtlasBytes == 6 * 512 * 512 * 4, "Unexpected point-light atlas size");
        } else
            expect(!stats.shadowFaceDraws && !stats.shadowAtlasBytes, "Disabled caster retained the atlas");
        for (int offset : {-2, 0, 2}) {
            const double x = 8 * std::tan(16 * pi / 180) * offset / side;
            const auto light = direct(s.entities[1], x, 0, s.style);
            Linear sum{};
            // All three view angles remain in the clamped last DFG column.
            // Direct hemisphere quadrature for row 63 is recorded in qa-sky.md.
            for (int k = 0; k < 3; ++k)
                sum[k] = (rgb[k] + .5) / 512 * .75 * .8 * .3162482173 + (blocked ? 0 : light[k]);
            expect(compare(image, center + offset, center, sum, s.style) <= 3,
                   "Animated point shadow seam or indirect light energy");
        }
        return image.at(center, center, 0);
    };
    const int dark = check(0, true, true);
    const int lit = check(1, false, false);
    const int back = check(0, true, false);
    s.entities.back().castShadow = false;
    const int disabled = check(0, false, false);
    expect(dark == back && lit == disabled && lit - dark > 50,
           "Caster seek or shadow state left stale depth");
    std::cout << "  Hidden GLB shadow over HDR, red " << dark << ' ' << lit << ' ' << back << ' ' << disabled
              << '\n';
}
} // namespace

int main(int argc, char** argv) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 1;
    int failed = 0;
    try {
        Device t(argc > 1 && std::string_view(argv[1]) == "--warp");
        auto run = [&](const char* label, auto test) {
            try {
                test(t);
                std::cout << "PASS " << label << '\n';
            } catch (const std::exception& error) {
                ++failed;
                std::cout << "FAIL " << label << " | " << error.what() << '\n';
            }
        };
        run("Partial tiles and 128 overlapping lights", coverage);
        run("Rotated spot falloff", spot);
        run("Near-eye light volume with out-of-range projected corners", nearEyeLight);
        run("Off-axis lights visible only through one pupil", displacedLight);
        run("Atlas selection and priority", budget);
        run("Animated off-screen caster over HDR", animatedCaster);
    } catch (const std::exception& error) {
        ++failed;
        std::cout << "FAIL Light test setup | " << error.what() << '\n';
    }
    CoUninitialize();
    std::cout << "  " << comparisons << " channel comparisons, maximum code error " << worst << '\n';
    std::cout << rigchecks::checks << " tiled lighting assertions passed, " << failed << " cases failed\n";
    return failed ? 1 : 0;
}
