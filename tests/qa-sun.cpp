// Uniform-disk shadow widths measured in linear visibility on a plane.
// All geometry is generated. The reference uses no engine projection or filter code.
#include "engine/assets.hpp"
#include "engine/d3d11/render_device.hpp"
#include "engine/files.hpp"
#ifdef _WIN32
#include <objbase.h>
#elif defined(__linux__)
#include "tests/linux-video.hpp"
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace meridian;
namespace {
constexpr int w = 576, h = 160, cx = w / 2, cy = h / 2, half = 32;
constexpr double ppm = 96, span = h / ppm, pi = std::numbers::pi;
constexpr float referenceHeight = .72f;
int draws = 0;
fs::path captures;
void check(bool ok, const char* text) {
    if (!ok)
        throw std::runtime_error(text);
}

// +X right and +Z up. A (4,3,0) sun puts the central shadow directly
// under the camera. World Z lies in both the floor and the disk plane.
Scene stage(Style style) {
    Scene s;
    s.style = style;
    s.renderScale = style == Style::Cinematic ? 2.f / 3 : 1.f;
    s.camera.view = CameraView::TopDown;
    s.camera.position = {0, 0, -10};
    s.camera.span = float(span);
    s.environment.sun = {4, 3, 0};
    s.environment.sunColor = {1, 1, 1};
    s.environment.shadows = true;
    s.environment.intensity = 3;
    s.environment.ambient = 0;
    Entity floor;
    floor.id = 1;
    floor.shape = Shape::Plane;
    floor.rotation.x = 90;
    floor.size = {9, 5, .01f};
    floor.color = {.68f, .68f, .68f};
    floor.emission = .04f;
    floor.metallic = 0;
    floor.roughness = 1;
    floor.castShadow = false;
    auto& m = s.materials.emplace_back();
    m.id = 1;
    m.unlit = true;
    Entity card = floor;
    card.id = 2;
    card.material = m.id;
    card.color = {.7f, .22f, .12f};
    card.emission = 0;
    card.castShadow = true;
    card.size = {.5f, float(2 * half / ppm), .01f};
    card.position = {referenceHeight * 4 / 3, referenceHeight, 0};
    s.entities = {floor, card};
    return s;
}
struct Frame {
    RenderStats stats;
    std::vector<uint8_t> pixels;
    int at(int x, int y, int k = 1) const { return pixels.at(4 * (y * w + x) + k); }
};
Frame draw(Renderer& r, const Scene& s, const std::string& name = {}) {
    ++draws;
    validate(s);
    r.draw(s, w, h, false);
    if (!r.warning().empty())
        throw std::runtime_error(r.warning());
    Frame f{r.stats(), r.pixels()};
    check(f.pixels.size() == w * h * 4, "Sun readback missing");
    for (size_t i = 3; i < f.pixels.size(); i += 4)
        check(f.pixels[i] == 255, "Unexpected output alpha");
    if (!captures.empty() && !name.empty())
        savePNG({w, h, f.pixels}, utf8((captures / (name + ".png")).native()));
    return f;
}
void pick(Renderer& r, const Scene& s, int x, int y, unsigned id) {
    check(r.pick(s, (x + .5f) / w, (y + .5f) / h) == id, "Wrong receiver or blocker ID");
}
void resources(const Frame& f, Style style) {
    const auto& st = f.stats;
    const int n = style == Style::Realistic ? 2048 : 3072;
    check(st.shadowDraws == 1 && st.shadowInstances == 1 && st.shadowSize == n,
          "Expected one directional caster in the original map");
    // At ambient zero, even Cinematic has no contact target. One RGBA8
    // output, three 4-byte internal surfaces, one 32-bit directional map.
    check(st.width == w && st.height == h && !st.shadowAtlasBytes && !st.accumulationBytes &&
              st.targetBytes == 16ull * w * h + 4ull * n * n,
          "Sun diameter changed the target allocation");
}

// Undo sRGB and the filmic curve at unit exposure. The floor has a small
// emission pedestal, so normalize using independently measured endpoints.
double linear(int code) {
    check(code < 255, "Clipped reference light");
    const double u = code / 255.;
    const double y = u <= .04045 ? u / 12.92 : std::pow((u + .055) / 1.055, 2.4);
    const double a = 2.51 - 2.43 * y, b = .03 - .59 * y;
    return (std::sqrt(b * b + .56 * a * y) - b) / (2 * a);
}
struct Endpoints {
    int dark, lit;
    double visibility(int code) const { return (linear(code) - linear(dark)) / (linear(lit) - linear(dark)); }
};
double disk(double x) {
    // Fraction of the area of a unit circle on the lit side of a knife edge.
    x = std::clamp(x, -1., 1.);
    return .5 + (std::asin(x) + x * std::sqrt(1 - x * x)) / pi;
}
double diskWidth(double radius) {
    double lo = 0, hi = 1;
    for (int i = 0; i < 40; ++i) {
        const double mid = .5 * (lo + hi);
        (disk(mid) < .9 ? lo : hi) = mid;
    }
    return (hi + lo) * radius; // Twice the positive 90% crossing.
}

struct Edge {
    double width, center;
};
Edge edge(const Frame& f, Endpoints level, int side, double radius) {
    // Sample 12 columns well inside both ends of the blocker. Signed
    // distance increases from shadow into light on both opposite edges.
    constexpr int reach = 16;
    std::array<double, 2 * reach> profile{};
    double loss = 0, reverse = 0;
    int outside = 0;
    for (int i = 0; i < 2 * reach; ++i) {
        const double d = i - reach + .5;
        const int y = int(cy + side * (half + d));
        for (int x = cx - 6; x < cx + 6; ++x) {
            const int code = f.at(x, y);
            profile[i] += level.visibility(code) / 12;
            if (std::abs(d) >= radius + 1.5)
                outside = std::max(outside, std::abs(code - (d > 0 ? level.lit : level.dark)));
        }
        const double reference = radius > 0 ? disk(d / radius) : double(d > 0);
        loss += std::abs(profile[i] - reference);
        if (i)
            reverse = std::max(reverse, profile[i - 1] - profile[i]);
    }
    auto crossing = [&](double p) {
        for (int i = 1; i < 2 * reach; ++i)
            if (profile[i - 1] < p && profile[i] >= p)
                return i - reach - .5 + (p - profile[i - 1]) / (profile[i] - profile[i - 1]);
        throw std::runtime_error("Missing linear visibility crossing");
    };
    const Edge e{crossing(.9) - crossing(.1), crossing(.5)};
    std::cout << "  side " << side << " width " << e.width << " center " << e.center << " integrated error "
              << loss << " reverse " << reverse << " outside " << outside << '\n';
    check(outside <= 2, "Shadow leaked outside the disk and PCF support");
    check(std::abs(e.center) <= .8, "Penumbra shifted away from the projected edge");
    check(reverse <= .08 && loss <= .65 + .15 * radius, "Shadow shape differs from a disk response");
    // A hard edge has at least a pixel footprint. For the disk allow
    // interpolation on the output grid and a finite-sample quantile error.
    if (radius < .1)
        check(e.width <= 1.9, "Hard PCF widened unexpectedly");
    else
        check(std::abs(e.width - diskWidth(radius)) <= .8 + .25 * radius,
              "Linear 10 to 90 percent width outside disk tolerance");
    return e;
}

double measure(const Frame& f, Endpoints level, const Scene& s) {
    resources(f, s.style);
    const double distance = s.entities[1].position.y * (5. / 3);
    const double physical = distance * std::tan(s.environment.sunDiameter * pi / 360) * ppm;
    // The orthographic sun covers 1.2 times the world-space view diagonal.
    const double texel = 1.2 * std::hypot(w, h) / f.stats.shadowSize;
    const double radius = std::min(physical, 24 * texel);
    std::cout << "Height " << s.entities[1].position.y << " diameter " << s.environment.sunDiameter
              << " physical radius " << physical << " capped " << radius << " disk width "
              << diskWidth(radius) << " target bytes " << f.stats.targetBytes << '\n';
    const auto a = edge(f, level, -1, radius), b = edge(f, level, 1, radius);
    check(std::abs(a.width - b.width) <= 1, "Opposite edges have unequal softness");
    return .5 * (a.width + b.width);
}

void pan(Renderer& r, Scene s, const Frame& before, const std::string& tag) {
    // Move camera and target without changing the lens. Compare the same
    // physical points after an exact integer shift in the output grid.
    constexpr int dx = 7, dz = -5;
    for (auto* p : {&s.camera.position, &s.camera.target}) {
        p->x += float(dx / ppm);
        p->z += float(dz / ppm);
    }
    const auto after = draw(r, s, tag + "-pan");
    resources(after, s.style);
    pick(r, s, cx - dx, cy + dz, 1);
    std::vector<int> error;
    double sum = 0;
    for (int x = cx - 6; x < cx + 6; ++x)
        for (int side : {-1, 1})
            for (int d = -10; d < 10; ++d) {
                const int y = int(cy + side * (half + d + .5));
                const int change = std::abs(before.at(x, y) - after.at(x - dx, y + dz));
                sum += change;
                error.push_back(change);
            }
    std::sort(error.begin(), error.end());
    const int p95 = error[(95 * error.size() + 99) / 100 - 1];
    std::cout << "Aligned pan " << error.size() << " samples, mean " << sum / error.size() << " p95 " << p95
              << " maximum " << error.back() << '\n';
    check(sum / error.size() <= .75 && p95 <= 2 && error.back() <= 8,
          "Sun edge changed under an integer camera pan");
}

void spread(Renderer& r, Style style, const std::string& tag) {
    auto s = stage(style);
    check(s.environment.sunDiameter == 0, "Sun softness must be opt-in");
    auto plain = s;
    plain.entities[1].castShadow = false;
    const auto open = draw(r, plain, tag + "-open");
    plain.environment.intensity = 0;
    const auto dark = draw(r, plain);
    const Endpoints level{dark.at(cx, cy), open.at(cx, cy)};
    std::cout << tag << " linear visibility endpoint codes " << level.dark << " to " << level.lit << '\n';
    check(level.lit - level.dark >= 90 && level.lit < 240, "Insufficient shadow contrast");
    const auto hard = draw(r, s, tag + "-hard");
    const auto hardWidth = measure(hard, level, s);
    const auto sample = [&](float gap, float diameter, const char* label) {
        s.entities[1].position = {gap * 4 / 3, gap, 0};
        s.environment.sunDiameter = diameter;
        const auto f = draw(r, s, tag + label);
        pick(r, s, cx, cy, 1);
        check(f.stats.assetBytes == hard.stats.assetBytes, "Sun softness allocated another asset");
        return f;
    };
    const auto tiny = sample(referenceHeight, .01f, "-tiny");
    check(std::abs(measure(tiny, level, s) - hardWidth) <= .25, "Sub-texel disk changed hard PCF");
    const auto close = sample(.27f, 5, "-near");
    const double closeWidth = measure(close, level, s);
    const auto halfAngle = sample(referenceHeight, 2.5f, "-half-angle");
    const double halfWidth = measure(halfAngle, level, s);
    const auto soft = sample(referenceHeight, 5, "-far");
    const double farWidth = measure(soft, level, s);
    check(closeWidth > hardWidth + .5 && farWidth > closeWidth + 2 && farWidth > halfWidth + 1.5,
          "Penumbra did not expand with separation and angular diameter");
    check(draw(r, s).pixels == soft.pixels, "Static soft shadow did not repeat");
    // Now the depth samples beside the real blocker contain the receiver
    // itself. Counting these as extra blockers would narrow the penumbra.
    auto self = s;
    self.entities[0].castShadow = true;
    const auto filled = draw(r, self);
    check(filled.stats.shadowInstances == 2, "Missing self-casting receiver");
    int difference = 0;
    for (int y = cy - 48; y < cy + 48; ++y)
        for (int x = cx - 6; x < cx + 6; ++x)
            difference = std::max(difference, std::abs(filled.at(x, y) - soft.at(x, y)));
    std::cout << "Self-casting receiver penumbra maximum change " << difference << '\n';
    check(difference <= 2, "The receiver contributed false blocker samples");
    pan(r, s, soft, tag);
    const auto limited = sample(1.7f, 5, "-limited");
    const double limitedWidth = measure(limited, level, s);
    const auto outside = sample(3.f, 5, "-offscreen");
    const double outsideWidth = measure(outside, level, s);
    check(outside.stats.visible == 1 && outside.stats.culled == 1 &&
              std::abs(limitedWidth - outsideWidth) <= .75,
          "Capped offscreen shadow changed with a further increase in gap");
    const auto reset = sample(referenceHeight, 0, "-reset");
    check(reset.pixels == hard.pixels, "Returning to zero diameter changed the hard shadow");
}

void slope(Renderer& r, Style style) {
    auto s = stage(style);
    s.entities[1].enabled = false;
    s.environment.sunDiameter = 5;
    auto& floor = s.entities[0];
    int worst = 0, count = 0;
    // Flat and tilted receivers, incidence ranging from normal to grazing.
    for (const Vec3 sun : {Vec3{0, 1, 0}, Vec3{3, 2, 1}, Vec3{-4, .85f, -.25f}}) {
        s.environment.sun = sun;
        floor.rotation.x = sun.x == 0 ? 90.f : 72.f;
        floor.castShadow = false;
        const auto bare = draw(r, s);
        check(bare.at(cx, cy) >= 60, "Acne control was not illuminated");
        floor.castShadow = true;
        const auto receiver = draw(r, s);
        resources(receiver, style);
        for (int y = cy - 48; y < cy + 48; ++y)
            for (int x = cx - 80; x < cx + 80; ++x) {
                ++count;
                for (int k = 0; k < 3; ++k)
                    worst = std::max(worst, std::abs(receiver.at(x, y, k) - bare.at(x, y, k)));
            }
    }
    std::cout << "Self-shadow control " << count << " pixels, maximum error " << worst << '\n';
    check(worst <= 1, "Slope correction left visible self-shadowing");

    // Raising bias until the ripple disappears must not erase contact.
    // The left edge of the plate is at x=.04 m, its shadow at -.02667 m.
    s = stage(style);
    s.environment.sunDiameter = 5;
    s.entities[0].castShadow = true;
    auto& plate = s.entities[1];
    plate.position = {.14f, .05f, 0};
    plate.size.x = .2f;
    plate.castShadow = false;
    const auto clear = draw(r, s);
    plate.castShadow = true;
    const auto contact = draw(r, s);
    pick(r, s, cx, cy, 1);
    int minimum = 255;
    for (int y = cy - 8; y < cy + 8; ++y)
        minimum = std::min(minimum, clear.at(cx, y) - contact.at(cx, y));
    std::cout << "Five-centimeter gap minimum contact contrast " << minimum << '\n';
    check(minimum >= 60, "Soft sun lost contact next to the blocker");
}

void alpha(Renderer& r) {
    auto s = stage(Style::Realistic);
    s.environment.sunDiameter = 5;
    s.entities[1].castShadow = false;
    const auto open = draw(r, s);
    s.entities[1].castShadow = true;
    const auto opaque = draw(r, s);
    check(open.at(cx, cy) - opaque.at(cx, cy) > 90, "Missing opaque reference");
    auto compare = [&](Alpha mode, float opacity, const Frame& reference, uint32_t id) {
        auto& m = s.materials[0];
        m.alpha = mode;
        m.opacity = opacity;
        const auto f = draw(r, s);
        pick(r, s, cx + int(referenceHeight * 4 / 3 * ppm), cy, id);
        // ID coverage of blended fragments is independent of the caster cutoff.
        for (int y = cy - 52; y < cy + 52; ++y)
            for (int x = cx - 6; x < cx + 6; ++x)
                check(std::abs(f.at(x, y) - reference.at(x, y)) <= 1,
                      "Opacity did not select the correct shadow silhouette");
    };
    compare(Alpha::Mask, .25f, open, 1);
    compare(Alpha::Mask, .75f, opaque, 2);
    compare(Alpha::Blend, 0, open, 1);
    compare(Alpha::Blend, .25f, open, 2);
    compare(Alpha::Blend, .5f, opaque, 2);
}

void controls(Renderer& r) {
    auto unchanged = [&](Scene s, bool map) {
        const auto hard = draw(r, s);
        s.environment.sunDiameter = 5;
        const auto soft = draw(r, s);
        check((hard.stats.shadowSize > 0) == map && hard.stats.shadowSize == soft.stats.shadowSize &&
                  hard.stats.targetBytes == soft.stats.targetBytes && hard.pixels == soft.pixels,
              "Inactive sun control altered shading or allocated targets");
    };
    for (auto style : {Style::Clean, Style::Cartoon, Style::Pixel16, Style::Pixel32})
        unchanged(stage(style), true);
    for (auto style : {Style::Realistic, Style::Cinematic}) {
        auto s = stage(style);
        s.environment.shadows = false;
        unchanged(s, false);
        s.environment.shadows = true;
        // Rotate the entire arrangement to XY for the flat and 2.5D cameras.
        s.environment.sun = {4, 0, -3};
        s.camera.view = CameraView::Free;
        s.camera.fov = float(360 / pi * std::atan(span / 20));
        for (auto& e : s.entities) {
            e.rotation = {};
            e.position.z = -e.position.y;
            e.position.y = 0;
        }
        s.dimension = Dimension::Flat;
        unchanged(s, false);
        s.dimension = Dimension::Layered;
        const auto hard = draw(r, s);
        s.environment.sunDiameter = 5;
        const auto soft = draw(r, s);
        resources(soft, style);
        pick(r, s, cx, cy, 1);
        // This perspective camera sees the same size floor at the origin.
        // The first fully shadowed row must brighten, its lit twin darken.
        check(soft.at(cx, cy + half - 2) > hard.at(cx, cy + half - 2) + 8 &&
                  soft.at(cx, cy + half + 1) < hard.at(cx, cy + half + 1) - 5,
              "Layered perspective did not soften both sides of the edge");
    }
    auto s = stage(Style::Realistic);
    for (float bad : {-.01f, std::nextafter(5.f, 6.f), std::numeric_limits<float>::infinity(),
                      std::numeric_limits<float>::quiet_NaN()}) {
        s.environment.sunDiameter = bad;
        try {
            validate(s);
        } catch (const std::runtime_error&) {
            continue;
        }
        throw std::runtime_error("Invalid sun diameter accepted");
    }
}
// Rotate the draw order within each group. Two identical zero-angle probes
// expose clock and scheduling noise without changing the scene or the device.
void measure(Renderer& r, const std::string& path) {
    Scene s = loadScene(path);
    check(s.environment.shadows && s.environment.intensity > 0 && s.dimension != Dimension::Flat,
          "Choose a lit 2.5D or 3D scene with sun shadows");
    constexpr std::array<float, 4> angle = {0, .53f, 0, 5};
    constexpr int groups = 48;
    constexpr int size = int(angle.size());
    constexpr int count = size * groups;
    static_assert(count <= profileCapacity);
    std::array<int, count> order{};
    for (int i = 0; i < count; ++i) {
        const int block = i / size;
        const int offset = block % 8 < 4 ? i % size : size - 1 - i % size;
        order[i] = (block + offset) % size;
    }
    for (auto style : {Style::Realistic, Style::Cinematic}) {
        s.style = style;
        auto draw = [&](int index) {
            s.environment.sunDiameter = angle[index];
            r.draw(s, 1280, 720, false);
            check(r.warning().empty(), "Timing scene has a warning");
        };
        for (int i = 0; i < 8; ++i)
            draw(order[i]);
        const auto reference = r.stats();
        check(reference.shadowDraws && reference.triangles, "Timing scene lacks sun casters or geometry");
        r.setProfiling(true, count);
        for (int index : order)
            draw(index);
        // Read back only once, after all timestamp intervals have closed.
        check(r.pixels().size() == 1280 * 720 * 4, "Missing timing frame");
        const auto rows = r.profile();
        check(rows.size() == count, "Incomplete timing history");
        std::cout << "Sequence " << (style == Style::Realistic ? "realistic" : "cinematic") << ' '
                  << reference.width << ' ' << reference.height << ' ' << reference.triangles << ' '
                  << reference.shadowDraws << ' ' << reference.targetBytes << '\n';
        for (int i = 0; i < count; ++i) {
            const auto& t = rows[i];
            check(t.gpu == GpuTiming::Ready && std::isfinite(t.gpuMs) && t.gpuMs > 0,
                  "GPU timings unavailable");
            check(t.stats.targetBytes == reference.targetBytes && t.stats.triangles == reference.triangles &&
                      t.stats.shadowDraws == reference.shadowDraws && t.stats.draws == reference.draws,
                  "Sun diameter changed the measured workload or surface storage");
            std::cout << "Sample " << i / size << ' ' << order[i] << ' ' << angle[order[i]] << ' ' << t.gpuMs
                      << ' ' << t.cpuMs << '\n';
        }
        r.setProfiling(false);
    }
}
} // namespace

int main(int argc, char** argv) {
    bool software = true, selected = false;
    std::string destination, timingScene;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (!selected && (arg == "--hardware" || arg == "--warp")) {
            software = arg == "--warp";
            selected = true;
        } else if (arg == "--capture" && destination.empty() && i + 1 < argc && argv[i + 1][0] &&
                   argv[i + 1][0] != '-') {
            destination = argv[++i];
        } else if (arg == "--measure" && timingScene.empty() && i + 1 < argc && argv[i + 1][0] &&
                   argv[i + 1][0] != '-') {
            timingScene = argv[++i];
        } else {
            std::cerr
                << "Usage: test-qa-sun [--hardware|--warp] [--capture NEW_DIRECTORY] [--measure SCENE]\n";
            return 2;
        }
    }
#ifdef _WIN32
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 2;
#endif
    int status = 0;
    try {
#ifdef __linux__
        qa::VideoSession video(software);
#endif
        d3d::RenderDevice device(software);
        check(device.software == software, "Requested rendering adapter unavailable");
        if (!destination.empty()) {
            captures = localFile(destination);
            check(fs::create_directory(captures), "Choose a new capture directory");
        }
        std::cout << "Sun QA on " << device.adapter << " software " << software << ", " << w << 'x' << h
                  << ", 96 pixels per meter, exposure 1\n";
        auto& r = device.renderer;
        for (auto style : {Style::Realistic, Style::Cinematic}) {
            spread(r, style, style == Style::Realistic ? "realistic" : "cinematic");
            slope(r, style);
        }
        alpha(r);
        controls(r);
        std::cout << "Sun QA passed over " << draws << " draws\n";
        if (!timingScene.empty())
            measure(r, timingScene);
    } catch (const std::exception& e) {
        std::cerr << "Sun QA at draw " << draws << " failed. " << e.what() << '\n';
        status = 1;
    }
#ifdef _WIN32
    CoUninitialize();
#endif
    return status;
}
