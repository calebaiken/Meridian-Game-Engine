// Independent image-space checks for Cinematic contact lighting. All controls
// change only the participating geometry or the indicated light contribution.
#include "engine/assets.hpp"
#include "engine/d3d11/render_device.hpp"
#include "engine/files.hpp"
#include "engine/shutter.hpp"
#ifdef _WIN32
#include <objbase.h>
#elif defined(__linux__)
#include "tests/linux-video.hpp"
#endif
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace meridian;
namespace {
constexpr int width = 256, height = 192, cx = width / 2, cy = height / 2;
constexpr double ppm = height / 4., edge = .6 * ppm;
constexpr float nativeScale = 2.f / 3;
constexpr Vec3 gray{.5f, .5f, .5f}, white{1, 1, 1};
int draws = 0;
void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

Scene stage() {
    Scene s;
    s.style = Style::Cinematic;
    s.renderScale = nativeScale;
    s.camera.view = CameraView::TopDown;
    s.camera.position = {0, 0, -12};
    s.camera.span = 4;
    s.environment.sun = {0, 1, 0};
    s.environment.sunColor = white;
    s.environment.shadows = false;
    s.environment.intensity = 0;
    s.environment.ambient = 1;
    s.environment.exposure = 1;
    s.environment.background = {.63f, .12f, .33f};
    Entity floor;
    floor.id = 1;
    floor.color = gray;
    floor.roughness = .8f;
    floor.metallic = 0;
    floor.position.y = -.05f;
    floor.size = {8, .1f, 8};
    floor.castShadow = false;
    auto step = floor;
    step.id = 2;
    step.position.y = .08f;
    step.size = {1.2f, .16f, 1.2f};
    s.entities = {floor, step};
    return s;
}

struct Frame {
    std::vector<uint8_t> rgba;
    int at(int x, int y, int k = 1) const { return rgba[4 * (y * width + x) + k]; }
};
void pick(Renderer& r, const Scene& s, int x, int y, uint32_t expected) {
    const auto id = r.pick(s, (x + .5f) / width, (y + .5f) / height);
    if (id != expected)
        std::cerr << "Pick " << x << ',' << y << " expected " << expected << " got " << id << '\n';
    check(id == expected, "Incorrect foreground or receiver ID");
}
Frame readFrame(Renderer& r, const Scene& s, uint32_t center, uint32_t outside, unsigned views = 1) {
    if (!r.warning().empty())
        throw std::runtime_error(r.warning());
    const auto stats = r.stats();
    check(!stats.shadowDraws && !stats.shadowFaces && stats.exposureViews == views,
          "Unexpected cast shadows or view count");
    check(s.environment.sky.empty() || stats.skyBytes, "Missing HDR environment");
    Frame f{r.pixels()};
    check(f.rgba.size() == width * height * 4, "Missing RGBA8 readback");
    for (size_t i = 3; i < f.rgba.size(); i += 4)
        check(f.rgba[i] == 255, "Nonopaque output");
    pick(r, s, cx, cy, center);
    pick(r, s, cx + 80, cy, outside);
    return f;
}
Frame draw(Renderer& r, const Scene& s, uint32_t center = 2, uint32_t outside = 1) {
    validate(s);
    ++draws;
    r.draw(s, width, height, false);
    return readFrame(r, s, center, outside);
}
struct Pair {
    Frame clear, blocked;
};
Pair capture(Renderer& r, Scene s, const char* name) {
    std::cout << name << " exposure " << s.environment.exposure << " scale " << s.renderScale << '\n';
    s.entities[1].enabled = false;
    auto clear = draw(r, s, 1);
    s.entities[1].enabled = true;
    auto blocked = draw(r, s);
    const auto st = r.stats();
    std::cout << "  internal " << st.width << 'x' << st.height << " target bytes " << st.targetBytes
              << " baseline RGB";
    for (int k = 0; k < 3; ++k)
        std::cout << ' ' << clear.at(cx + 32, cy, k);
    std::cout << '\n';
    return {std::move(clear), std::move(blocked)};
}

// Signed distance along the screen axes. Every sample is a pixel center.
enum Zone { All, Floor, Front, Near, Far };
bool inside(Zone zone, int x, int y) {
    const double u = std::abs(x + .5 - cx), v = std::abs(y + .5 - cy);
    const double d = std::max(u, v) - edge;
    if (zone == Floor)
        return d >= 2;
    if (zone == Front)
        return d <= -2;
    if (zone == All)
        return true;
    return std::min(u, v) < 16 && (zone == Near ? d >= 2 && d < 8 : d >= 23 && d < 31);
}
template <class Expected>
void errors(const char* name, const Frame& actual, Zone zone, Expected expected, int limit, int p95Limit,
            int single = -1) {
    std::array<int, 256> histogram{};
    int n = 0, worst = -1, wx = 0, wy = 0, wc = 0, reference = 0;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            if (!inside(zone, x, y))
                continue;
            for (int k = 0; k < 3; ++k) {
                if (single >= 0 && k != single)
                    continue;
                const int base = expected(x, y, k);
                const int e = std::abs(actual.at(x, y, k) - base);
                ++histogram.at(e);
                ++n;
                if (e > worst) {
                    worst = e;
                    wx = x;
                    wy = y;
                    wc = k;
                    reference = base;
                }
            }
        }
    check(n > 0, "Empty measurement region");
    auto percentile = [&](int p) {
        int count = (n * p + 99) / 100;
        for (int i = 0; i < 256; ++i)
            if ((count -= histogram[i]) <= 0)
                return i;
        return 256;
    };
    const int p95 = percentile(95);
    std::cout << "  " << name << " samples " << n << " median " << percentile(50) << " p95 " << p95 << " max "
              << worst << " at " << wx << ',' << wy << " channel " << wc << " baseline " << reference
              << " observed " << actual.at(wx, wy, wc) << '\n';
    check(worst <= limit && p95 <= p95Limit, name);
}
void match(const char* name, const Frame& a, const Frame& b, Zone zone, int limit = 1, int single = -1) {
    errors(name, b, zone, [&](int x, int y, int k) { return a.at(x, y, k); }, limit, limit, single);
}

// Compare the four flanks separately. A vertical riser under diffuse light
// occludes a decreasing fraction of the hemisphere as distance increases.
void contact(const Pair& f) {
    for (int side = 0; side < 4; ++side) {
        double nearDrop = 0, middleDrop = 0;
        int n = 0, m = 0;
        for (int along = -16; along < 16; ++along)
            for (int i = 0; i < 48; ++i) {
                const double d = i + .5 - edge;
                const int radial = side % 2 ? -i - 1 : i;
                const int x = cx + (side < 2 ? radial : along);
                const int y = cy + (side < 2 ? along : radial);
                const int drop = f.clear.at(x, y) - f.blocked.at(x, y);
                if (d >= 2 && d < 8) {
                    nearDrop += drop;
                    ++n;
                } else if (d >= 9 && d < 14) {
                    middleDrop += drop;
                    ++m;
                }
            }
        check(n == 192 && m == 160, "Step strip projection changed");
        nearDrop /= n;
        middleDrop /= m;
        std::cout << "  side " << side << " near drop " << nearDrop << " middle " << middleDrop << '\n';
        check(nearDrop >= 4 && nearDrop - middleDrop >= 2, "Ambient contact absent or too broad");
    }
    match("Far receiver", f.clear, f.blocked, Far);
}

// Invert the public sRGB and filmic output at unit exposure. Only nonsaturated
// samples are used. Lighting adds, and translucency interpolates, in radiance.
double radiance(int code) {
    check(code < 255, "Clipped radiance reference");
    const double u = code / 255.;
    const double y = u <= .04045 ? u / 12.92 : std::pow((u + .055) / 1.055, 2.4);
    const double a = 2.51 - 2.43 * y, b = .03 - .59 * y;
    return (std::sqrt(b * b + .56 * a * y) - b) / (2 * a);
}
int display(double x) {
    const double y = std::clamp(x * (2.51 * x + .03) / (x * (2.43 * x + .59) + .14), 0., 1.);
    return int(std::lround(255 * (y <= .0031308 ? 12.92 * y : 1.055 * std::pow(y, 1 / 2.4) - .055)));
}
void composition(const char* name, const Frame& actual, const Frame& a, const Frame& b, bool blend) {
    errors(
        name, actual, Near,
        [&](int x, int y, int k) {
            const double sum = radiance(a.at(x, y, k)) + radiance(b.at(x, y, k));
            return display(blend ? sum * .5 : sum);
        },
        blend ? 2 : 4, 2);
}

Pair ambient(Renderer& r) {
    auto s = stage();
    const auto f = capture(r, s, "Ambient only");
    contact(f);
    match("Static repeat", f.blocked, draw(r, s), All, 0);
    s.camera.position.z = -120;
    match("Fixed span dolly", f.blocked, draw(r, s), All, 2);
    s.camera.position.z = -12;
    s.renderScale = 1;
    contact(capture(r, s, "Ambient supersampled"));
    return f;
}
void lighting(Renderer& r, const Pair& ambientOnly) {
    auto s = stage();
    s.environment.ambient = 0;
    s.environment.intensity = 2;
    auto direct = [&](const char* name) {
        auto pair = capture(r, s, name);
        const int code = pair.clear.at(cx + 32, cy);
        check(code >= 70 && code <= 180, "Direct receiver underlit or clipped");
        match("Direct lighting", pair.clear, pair.blocked, Floor);
        return pair;
    };
    const auto sun = direct("Sun only");
    s.environment.ambient = 1;
    const auto lit = capture(r, s, "Ambient plus sun");
    composition("Open light sum", lit.clear, ambientOnly.clear, sun.clear, false);
    composition("Contact light sum", lit.blocked, ambientOnly.blocked, sun.blocked, false);
    s.environment.intensity = s.environment.ambient = 0;
    auto& lamp = s.entities.emplace_back();
    lamp.id = 3;
    lamp.position.y = 4;
    lamp.rotation.x = 90;
    lamp.light.color = white;
    lamp.light.shadows = false;
    lamp.light.intensity = 32;
    lamp.light.range = 12;
    lamp.light.kind = LightKind::Point;
    direct("Point only");
    lamp.light.kind = LightKind::Spot;
    direct("Spot only");

    s = stage();
    s.environment.ambient = 0;
    for (auto& e : s.entities) {
        e.color = white;
        e.emission = .375f;
    }
    const auto glow = capture(r, s, "Emission only");
    check(std::abs(glow.clear.at(cx, cy) - display(.375)) <= 2, "Invalid emission reference");
    match("Emission including silhouette", glow.clear, glow.blocked, All);
    // Keep both geometry and albedo fixed while separating emitted light
    // from reflected ambient. An ambient-zero bypass alone cannot pass this.
    for (auto& e : s.entities) {
        e.color = gray;
        e.emission = 1;
    }
    const auto emitted = capture(r, s, "Emitting gray");
    s.environment.ambient = 1;
    const auto combined = capture(r, s, "Ambient plus emission");
    composition("Open emission sum", combined.clear, ambientOnly.clear, emitted.clear, false);
    composition("Contact emission sum", combined.blocked, ambientOnly.blocked, emitted.blocked, false);
    s = stage();
    s.materials.emplace_back().id = 1;
    s.materials[0].unlit = true;
    s.entities[0].material = s.entities[1].material = 1;
    const auto paint = capture(r, s, "Unlit material");
    check(std::abs(paint.clear.at(cx, cy) - 128) <= 2, "Invalid unlit reference");
    match("Unlit including silhouette", paint.clear, paint.blocked, All);
    s.entities[1].material = 0;
    match("Unlit floor by lit step", paint.clear, draw(r, s), Floor);
}

Scene plate() {
    auto s = stage();
    auto& m = s.materials.emplace_back();
    m.id = 1;
    m.unlit = true;
    auto& card = s.entities[1];
    card.shape = Shape::Plane;
    card.position.y = .16f;
    card.rotation.x = 90;
    card.size = {1.2f, 1.2f, .01f};
    card.color = {.8f, .2f, .45f};
    card.material = m.id;
    return s;
}
void coverage(Renderer& r, const Pair& ambientOnly) {
    auto s = plate();
    const auto opaque = capture(r, s, "Opaque unlit blocker");
    contact(opaque); // An unlit surface still blocks indirect light on a lit receiver.
    auto& m = s.materials[0];
    m.alpha = Alpha::Mask;
    m.opacity = .75f;
    match("Passing mask", opaque.blocked, draw(r, s), All);
    m.opacity = .25f;
    match("Rejected mask", opaque.clear, draw(r, s, 1), All, 0);
    m.alpha = Alpha::Blend;
    m.opacity = 0;
    match("Zero opacity", opaque.clear, draw(r, s, 1), All, 0);
    m.opacity = .01f;
    match("Faint sheet has no halo", opaque.clear, draw(r, s), Floor);

    // A far foreground edge must change neither the exposed floor nor an
    // isolated sheet. The empty backdrop is a separate depth discontinuity.
    m.alpha = Alpha::Opaque;
    m.opacity = 1;
    s.entities[1].position.y = 1;
    const auto high = draw(r, s);
    match("Detached sheet", opaque.clear, high, Floor);
    s.entities[0].enabled = false;
    const auto isolated = draw(r, s, 2, 0);
    match("Foreground color", isolated, high, Front);
    check(std::abs(isolated.at(cx, cy, 0) - 204) <= 2 && std::abs(isolated.at(cx, cy) - 51) <= 2,
          "Missing colored foreground");
    s.entities[1].enabled = false;
    match("Empty backdrop", draw(r, s, 0, 0), isolated, Floor);

    // A foreground sheet spanning the viewport must leave the contact
    // visible in the half of the radiance contributed by the opaque scene.
    auto overlay = stage();
    auto film = s.entities[1];
    film.id = 3;
    film.enabled = true;
    film.size = {8, 8, .01f};
    film.color = {.35f, .4f, .45f};
    overlay.entities.push_back(film);
    overlay.materials.push_back(m);
    const auto foreground = draw(r, overlay, 3, 3);
    overlay.materials[0].alpha = Alpha::Blend;
    overlay.materials[0].opacity = .5f;
    const auto translucent = draw(r, overlay, 3, 3);
    composition("Half opacity over contact", translucent, ambientOnly.blocked, foreground, true);
}

// Create small synthetic texture and radiance fixtures in an exclusive directory.
struct Files {
    fs::path folder;
    Files() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int i = 0; i < 32; ++i) {
            folder = fs::temp_directory_path() / ("mq-contact-" + std::to_string((stamp + i) % 1000000));
            if (fs::create_directory(folder))
                return;
        }
        throw std::runtime_error("Temporary directory unavailable");
    }
    std::string path(const char* name) const { return utf8((folder / name).native()); }
    ~Files() {
        std::error_code ec;
        for (const auto* file : {"hole.png", "orm.png", "cyan.hdr"})
            fs::remove(folder / file, ec);
        fs::remove(folder, ec);
    }
};
void materials(Renderer& r, const Pair& ambientOnly) {
    Files files;
    auto cut = plate();
    // A 3 m frame with a 1.5 m square opening centered on the receiver.
    Image mask{64, 64, std::vector<uint8_t>(64 * 64 * 4, 255)};
    for (int y = 16; y < 48; ++y)
        for (int x = 16; x < 48; ++x)
            mask.rgba[4 * (y * 64 + x) + 3] = 0;
    cut.entities[1].size = {3, 3, .01f};
    cut.materials[0].alpha = Alpha::Mask;
    cut.materials[0].albedo = files.path("hole.png");
    savePNG(mask, cut.materials[0].albedo);
    const auto hole = draw(r, cut, 1);
    pick(r, cut, cx + 50, cy, 2);
    pick(r, cut, cx + 32, cy, 1);
    int drop = 0, centerError = 0;
    for (int y = cy - 16; y < cy + 16; ++y) {
        for (int x = cx + 28; x < cx + 34; ++x)
            drop += ambientOnly.clear.at(x, y) - hole.at(x, y);
        for (int x = cx - 8; x < cx + 8; ++x)
            centerError = std::max(centerError, std::abs(ambientOnly.clear.at(x, y) - hole.at(x, y)));
    }
    std::cout << "  Inside mask edge drop " << drop / 192. << " hole center error " << centerError << '\n';
    check(drop >= 4 * 192 && centerError <= 1, "Mask depth or contact leaked through the opening");

    auto s = stage();
    s.environment.intensity = 2;
    s.entities[0].material = 1;
    auto& m = s.materials.emplace_back();
    m.id = 1;
    m.orm = files.path("orm.png");
    savePNG({1, 1, {0, 255, 0, 255}}, m.orm);
    const auto shaded = capture(r, s, "Fully occluded material");
    check(shaded.clear.at(cx, cy) > 70, "ORM test lost the direct light");
    match("Zero material indirect light", shaded.clear, shaded.blocked, Floor);
    s.environment.ambient = 0;
    match("ORM leaves direct light", shaded.clear, draw(r, s), Floor);

    // Red-only direct lighting against a cyan RGBE sky. RGBE's nominal zero
    // red decodes to a half quantum, so allow one display code of residual.
    std::string hdr = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 4\n";
    for (int i = 0; i < 8; ++i)
        hdr.append("\x00\xc0\xc0\x80", 4);
    publish(files.folder / "cyan.hdr", hdr.data(), hdr.size());
    auto split = stage();
    split.environment.sky = files.path("cyan.hdr");
    split.environment.sunColor = {1, 0, 0};
    split.environment.intensity = 2;
    const auto mixed = capture(r, split, "Red sun and cyan sky");
    check(mixed.clear.at(cx, cy, 0) > 70 && mixed.clear.at(cx, cy) > 70, "Missing split-light source");
    match("Direct red channel", mixed.clear, mixed.blocked, Floor, 1, 0);
    contact(mixed);
}

// A single view needs picking as well as indirect light. A sampled view
// budgets one of those two surfaces, plus one shared FP32 accumulator.
constexpr uint64_t workingLimit = 96ull << 20;
uint64_t targets(RenderStats st, bool contactOn, unsigned times, unsigned pupils, bool bloom = false,
                 int w = width, int h = height) {
    const unsigned views = times * pupils;
    const auto accumulator = views > 1 ? 16ull * std::min(st.width, w) * std::min(st.height, h) : 0;
    const auto base = (contactOn && views == 1 ? 16ull : 12ull) * st.width * st.height;
    const auto output = 4ull * w * h;
    std::cout << "  " << w << 'x' << h << " internal " << st.width << 'x' << st.height << " contact "
              << contactOn << " times " << times << " pupils " << pupils << " target bytes " << st.targetBytes
              << " accumulator " << st.accumulationBytes << " bloom " << st.bloomBytes << '\n';
    check(st.width > 0 && st.height > 0 && st.exposureSamples == times && st.lensSamples == pupils &&
              st.exposureViews == views,
          "Wrong exposure dimensions or effective view counts");
    check((st.bloomBytes > 0) == bloom && (st.bloomPasses > 0) == bloom, "Stale or missing bloom targets");
    check(st.accumulationBytes == accumulator && base + accumulator <= workingLimit &&
              st.targetBytes == base + accumulator + output + st.bloomBytes,
          "Incorrect contact, ID or accumulated target accounting");
    return st.targetBytes - output - st.bloomBytes;
}

void targetTransitions(Renderer& r) {
    std::cout << "Same-size contact and preview transitions, exposure 1\n";
    auto s = stage();
    s.environment.intensity = 2;
    const auto reference = draw(r, s);
    auto sameSize = [&](bool enabled) {
        const auto st = r.stats();
        check(st.width == width && st.height == height, "Expected the same internal viewport");
        targets(st, enabled, 1, 1);
    };
    sameSize(true);
    auto preview = [&](Style saved, Style temporary, float scale) {
        auto p = s;
        p.style = saved;
        p.renderScale = scale;
        validate(p);
        ++draws;
        r.draw(p, width, height, false, 0, nullptr, nullptr, temporary);
        check(p.style == saved && p.renderScale == scale, "Preview modified the authored camera style");
        return readFrame(r, p, 2, 1);
    };
    const auto plain = preview(Style::Cinematic, Style::Realistic, 1);
    sameSize(false);
    check(plain.rgba != reference.rgba, "Contact remained enabled in a Realistic preview");
    match("Cinematic preview", reference, preview(Style::Realistic, Style::Cinematic, nativeScale), All, 0);
    sameSize(true);
    auto real = s;
    real.style = Style::Realistic;
    real.renderScale = 1;
    match("Return to saved Realistic", plain, draw(r, real), All, 0);
    sameSize(false);
    s.environment.ambient = 0;
    const auto sun = draw(r, s);
    sameSize(false);
    auto pair = [&]() {
        auto scratch = s;
        ++draws;
        r.drawExposure(scratch, width, height, {{.25, .75}, 2});
        auto f = readFrame(r, scratch, 0, 0, 2);
        targets(r.stats(), s.environment.ambient > 0, 2, 1);
        return f;
    };
    match("Two direct-only instants", sun, pair(), All, 1);
    s.environment.ambient = 1;
    match("Two mixed-light instants", reference, pair(), All, 1);
    match("Picking and color after exposure", reference, draw(r, s), All, 0);
    sameSize(true);

    // Sample count alone cannot decide if the output is pickable. A single
    // time with four pupils is sampled, while a top-down lens stays sharp.
    s.camera.apertureMm = 50;
    s.camera.focusMeters = 12;
    auto still = [&](unsigned pupils) {
        validate(s);
        ++draws;
        r.drawStill(s, width, height, 4);
        auto f = readFrame(r, s, pupils == 1 ? 2 : 0, pupils == 1 ? 1 : 0, pupils);
        targets(r.stats(), true, 1, pupils);
        return f;
    };
    match("Orthographic aperture bypass", reference, still(1), All, 0);
    s.camera.view = CameraView::Free;
    s.camera.fov = 18.924644f; // Vertical span 4 at 12 m.
    s.environment.sun = {0, 0, -1};
    s.entities[0].size = {8, 8, .1f};
    s.entities[0].position = {0, 0, .05f};
    s.entities[1].size = {1.2f, 1.2f, .16f};
    s.entities[1].position = {0, 0, -.08f};
    const auto sharp = draw(r, s);
    // Front displacement at the pupil rim is below 0.02 px. Compare the
    // stable floor away from silhouette coverage, including the contact.
    match("Single-time sampled lens", sharp, still(4), Floor, 2);
    match("Return from the sampled lens", sharp, draw(r, s), All, 0);
    sameSize(true);
}

void smallBudget(Renderer& r) {
    auto s = stage();
    auto measure = [&](int w, int h, unsigned times) {
        validate(s);
        ++draws;
        r.drawExposure(s, w, h, {{.25, .75}, int(times)});
        check(r.view() && r.warning().empty(), "Missing small budget frame");
        return targets(r.stats(), true, times, 1, false, w, h);
    };
    s.renderScale = .5f;
    measure(127, 83, 2);
    check(r.stats().width == 95 && r.stats().height == 62, "Odd undersampled target changed scale");
    s.renderScale = 1;
    for (unsigned count : {1u, 2u}) {
        // Exact 1:10 replica per axis. This extrapolates the measured logical
        // footprint only. Large allocations and forced rescaling are separate tests.
        const uint64_t work = measure(192, 108, count);
        check(r.stats().width == 288 && r.stats().height == 162, "Missing Cinematic supersampling");
        std::cout << "  Projected 1080p working bytes " << 100 * work << " limit " << workingLimit << '\n';
        check(100 * work <= workingLimit, "Cinematic targets no longer fit 1080p at nominal scale");
    }
}

void glassShutter(Renderer& r) {
    std::cout << "Moving 50% film over contact, exposure 1\n";
    auto s = stage();
    s.environment.intensity = 2;
    const auto underlying = draw(r, s);
    auto sheet = plate().entities[1];
    sheet.id = 3;
    sheet.size = {8, 8, .01f};
    sheet.position.y = .5f;
    sheet.color = {.92f, .92f, .92f};
    s.entities.push_back(sheet);
    auto& m = s.materials.emplace_back();
    m.id = 1;
    m.unlit = true;
    const auto opaque = draw(r, s, 3, 3);
    m.alpha = Alpha::Blend;
    m.opacity = .5f;
    auto& moving = s.entities.back();
    setTransformKey(moving, .25f);
    moving.position.x = 10;
    setTransformKey(moving, .75f);
    auto shutter = [&](int count) {
        auto scratch = s;
        validate(scratch);
        ++draws;
        r.drawExposure(scratch, width, height, {{.25, .75}, count});
        const unsigned id = count == 1 ? 3 : 0;
        auto f = readFrame(r, scratch, id, id, count);
        targets(r.stats(), true, count, 1, s.environment.bloom > 0);
        return f;
    };
    const auto first = shutter(1), average = shutter(2);
    composition("First shutter instant", first, underlying, opaque, true);
    // Half coverage at one of two equal instants leaves 3/4 of the opaque
    // direct + ambient radiance and 1/4 of the foreground radiance.
    errors(
        "Time and alpha composition", average, Near,
        [&](int x, int y, int k) {
            return display(.75 * radiance(underlying.at(x, y, k)) + .25 * radiance(opaque.at(x, y, k)));
        },
        3, 2);

    // Only the first sample clears the threshold. Extracting before the
    // average would add spurious bloom to the integrated image.
    s.environment.bloom = 3;
    s.environment.threshold = .6f;
    const auto bright = shutter(1);
    const auto singleBloom = r.stats();
    const int rise = bright.at(cx + 80, cy) - first.at(cx + 80, cy);
    std::cout << "  First tap bloom gain " << rise << " baseline " << first.at(cx + 80, cy) << '\n';
    check(rise >= 5, "Bright shutter instant failed to bloom");
    match("Bloom after integration", average, shutter(2), All, 1);
    check(r.stats().bloomPasses == singleBloom.bloomPasses && r.stats().bloomBytes == singleBloom.bloomBytes,
          "Exposure duplicated the bloom pyramid");
    s.environment.bloom = 0;
    match("Return after bloom", underlying, draw(r, s), All, 0);
    targets(r.stats(), true, 1, 1);
}
// On a single inclined plane the local horizon contains no occluder.
// Include the outermost rows and columns, where taps leave the viewport.
void frameEdges(Renderer& r) {
    Scene s = stage();
    s.entities.resize(1);
    auto& floor = s.entities.front();
    floor.size = {16, .1f, 16};
    for (auto tilt : {Vec3{43, 0, 0}, Vec3{-43, 0, 0}, Vec3{0, 0, 43}, Vec3{0, 0, -43}}) {
        floor.rotation = tilt;
        s.style = Style::Realistic;
        s.renderScale = 1;
        auto plain = draw(r, s, 1);
        s.style = Style::Cinematic;
        s.renderScale = nativeScale;
        auto shaded = draw(r, s, 1);
        for (int x : {0, width - 1})
            for (int y : {0, height - 1})
                pick(r, s, x, y, 1);
        match("Inclined plane at frame boundary", plain, shaded, All, 1);
    }
}
} // namespace

int main(int argc, char** argv) {
    if (argc > 2 ||
        (argc == 2 && std::string_view(argv[1]) != "--hardware" && std::string_view(argv[1]) != "--warp")) {
        std::cerr << "Usage: test-qa-contact [--hardware|--warp]\n";
        return 2;
    }
    const bool software = argc == 1 || std::string_view(argv[1]) == "--warp";
#ifdef _WIN32
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 2;
#endif
    int result = 0;
    try {
#ifdef __linux__
        qa::VideoSession video(software);
#endif
        d3d::RenderDevice device(software);
        check(device.software == software, "Requested rendering adapter unavailable");
        std::cout << "Cinematic contact on " << device.adapter << " software " << software << " output "
                  << width << 'x' << height << " orthographic span 4 m\n";
        auto& r = device.renderer;
        const auto base = ambient(r);
        lighting(r, base);
        coverage(r, base);
        materials(r, base);
        targetTransitions(r);
        smallBudget(r);
        glassShutter(r);
        frameEdges(r);
        std::cout << "Contact checks passed over " << draws << " draws\n";
    } catch (const std::exception& e) {
        std::cerr << "Contact failure at draw " << draws << " with exposure 1. " << e.what() << '\n';
        result = 1;
    }
#ifdef _WIN32
    CoUninitialize();
#endif
    return result;
}
