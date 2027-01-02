// Image-space references for a world-space rounded cuboid. No production
// geometry, projection, ray or bevel helpers are used by the predictions.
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
#include <chrono>
#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace meridian;
namespace {
constexpr int w = 320, h = 192, cx = w / 2, cy = h / 2;
constexpr double ppm = 64, pi = std::numbers::pi;
int draws = 0;
fs::path captures;
void check(bool ok, const char* msg) {
    if (!ok)
        throw std::runtime_error(msg);
}
Scene stage(Dimension dim = Dimension::Space) {
    Scene s;
    s.dimension = dim;
    s.style = Style::Clean;
    s.camera.position = {0, 0, -10};
    s.camera.view = dim == Dimension::Space ? CameraView::TopDown : CameraView::Free;
    s.camera.span = 3;
    s.camera.fov = float(360 / pi * std::atan(.15));
    s.environment.background = {};
    s.environment.intensity = 0;
    s.environment.ambient = 1;
    s.environment.shadows = false;
    auto& e = s.entities.emplace_back();
    e.id = 41;
    e.size = dim == Dimension::Space ? Vec3{3, 1.2f, 1.5f} : Vec3{3, 1.5f, 1.2f};
    e.color = {.2f, .8f, .7f};
    e.metallic = 0;
    e.roughness = .65f;
    return s;
}
struct Frame {
    RenderStats stats;
    std::vector<uint8_t> pixels;
    int at(int x, int y, int k = 1) const { return pixels.at(4 * (y * w + x) + k); }
};
Frame draw(Renderer& r, const Scene& s, const char* name = nullptr, const Exposure* exposure = nullptr) {
    validate(s);
    ++draws;
    if (exposure) {
        auto scratch = s;
        r.drawExposure(scratch, w, h, *exposure);
    } else
        r.draw(s, w, h, false);
    if (!r.warning().empty())
        throw std::runtime_error(r.warning());
    Frame f{r.stats(), r.pixels()};
    check(f.pixels.size() == w * h * 4, "Missing RGBA readback");
    for (size_t i = 3; i < f.pixels.size(); i += 4)
        check(f.pixels[i] == 255, "Nonopaque output");
    if (name && !captures.empty())
        savePNG({w, h, f.pixels}, utf8((captures / (std::string(name) + ".png")).native()));
    return f;
}
void pick(Renderer& r, const Scene& s, int x, int y, unsigned id) {
    const auto actual = r.pick(s, (x + .5f) / w, (y + .5f) / h);
    if (actual != id)
        std::cerr << "Pick " << x << ',' << y << " expected " << id << " observed " << actual << '\n';
    check(actual == id, "Wrong selection across a rounded edge");
}
double rect(double x, double y, double hx, double hy, double radius) {
    const double dx = std::abs(x) - hx + radius, dy = std::abs(y) - hy + radius;
    return std::hypot(std::max(dx, 0.), std::max(dy, 0.)) + std::min(std::max(dx, dy), 0.) - radius;
}
// Front perspective ray at a given point of the z=0 plane. Its squared
// distance to the inner cuboid is convex. The closest point lies at z<=0.
double perspective(double x, double y, Vec3 size, double radius) {
    auto sq = [](double t) { return t > 0 ? t * t : 0.; };
    auto distance = [&](double z) {
        return sq(std::abs(x) * (1 + z / 10) - size.x * .5 + radius) +
               sq(std::abs(y) * (1 + z / 10) - size.y * .5 + radius) + sq(-z - size.z * .5 + radius);
    };
    double lo = -size.z * .5, hi = 0;
    for (int i = 0; i < 26; ++i) {
        const double a = (2 * lo + hi) / 3, b = (lo + 2 * hi) / 3;
        if (distance(a) < distance(b))
            hi = b;
        else
            lo = a;
    }
    return std::sqrt(distance((lo + hi) * .5)) - radius;
}
int silhouette(Renderer& r, const Scene& s, const Frame& f) {
    const auto& e = s.entities.front();
    const bool top = s.dimension == Dimension::Space, ray = s.dimension == Dimension::Layered;
    const double a = e.size.x * .5, b = (top ? e.size.z : e.size.y) * .5;
    const double radius = std::min(double(e.bevel.radius), .49 * std::min({e.size.x, e.size.y, e.size.z}));
    const double angle = (top ? -e.rotation.y : e.rotation.z) * pi / 180, cs = std::cos(angle),
                 sn = std::sin(angle);
    // Each quarter has 2n chords. Sagitta bounds the inward error on
    // straight profiles. Allow an extra diagonal on spherical triangles
    // and undo the local taper before scoring a contracted edge.
    const double sag = ppm * radius * (1 - std::cos(pi / (8 * e.bevel.segments)));
    const double tolerance = .25 + (ray ? 3 : 1) * sag / e.taper.scale;
    int area = 0, wx = 0, wy = 0;
    double worst = 0, witness = 0;
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            const double u = (i + .5 - cx) / ppm, v = (cy - j - .5) / ppm;
            const double x = u * cs + v * sn;
            const double scale = 1 - (1 - e.taper.scale) * std::clamp(.5 + x / (2 * a), 0., 1.);
            const double y = (v * cs - u * sn) / scale;
            const double d = ppm * (ray ? perspective(x, y, e.size, radius) : rect(x, y, a, b, radius));
            const int code = f.at(i, j);
            const bool lit = code > 100;
            check(std::abs(code - (lit ? 204 : 0)) <= 2, "Unexpected silhouette color or coverage");
            if (lit)
                ++area;
            if (lit != (d <= 0))
                worst = std::max(worst, std::abs(d));
            const double margin = std::min(d, -ppm * rect(x, y, a, b, 0));
            if (margin > witness) {
                witness = margin;
                wx = i;
                wy = j;
            }
        }
    std::cout << "  radius " << radius << " segments " << e.bevel.segments << " area " << area
              << " worst boundary error " << worst << " px, allowance " << tolerance << '\n';
    check(area > 1000 && worst <= tolerance, "Rounded outline differs from analytic projection");
    pick(r, s, cx, cy, e.id);
    if (radius > .14) {
        check(witness > 1, "No corner cut witness");
        pick(r, s, wx, wy, 0);
    }
    return area;
}
void outlines(Renderer& r) {
    auto s = stage();
    auto& e = s.entities[0];
    check(e.bevel.radius == 0 && e.bevel.segments == 3, "Unexpected default bevel");
    const auto legacy = draw(r, s, "sharp");
    check(legacy.stats.triangles == 12 && silhouette(r, s, legacy) == 192 * 96, "Changed legacy box");
    e.bevel.radius = .5f;
    e.bevel.segments = 1;
    const auto low = draw(r, s, "coarse");
    const int coarse = silhouette(r, s, low);
    e.bevel.segments = 8;
    const auto high = draw(r, s, "fine");
    const int fine = silhouette(r, s, high);
    // A coarse corner is an inscribed octagon versus 64 sides at n=8.
    check(fine - coarse > 180 && high.stats.triangles > low.stats.triangles,
          "Segment setting lost its silhouette");
    e.rotation.y = 17;
    e.taper = {BoxFace::PositiveX, .36f};
    silhouette(r, s, draw(r, s, "rotated-taper"));
    e.rotation = {};
    e.taper = {};
    e.size = {3, .9f, .9f};
    e.bevel.radius = 49000;
    const auto barrel = draw(r, s, "barrel");
    silhouette(r, s, barrel);
    e.bevel.radius = .49f * e.size.y;
    check(draw(r, s).pixels == barrel.pixels, "Overlarge radius did not clamp to the shortest axis");
    e.taper = {BoxFace::PositiveX, .28f};
    e.bevel.radius = 49000;
    silhouette(r, s, draw(r, s, "tapered-barrel"));
    e.bevel.radius = 0;
    const auto straight = draw(r, s);
    check(straight.stats.triangles == 12, "Zero radius did not restore the original taper");
    silhouette(r, s, straight);
    s = stage();
    s.entities[0].bevel.segments = 8;
    check(draw(r, s).pixels == legacy.pixels, "Zero radius retained bevel geometry");
    for (auto dim : {Dimension::Flat, Dimension::Layered}) {
        s = stage(dim);
        s.entities[0].bevel.radius = .5f;
        s.entities[0].bevel.segments = 8;
        silhouette(r, s, draw(r, s, dim == Dimension::Flat ? "flat" : "layered"));
    }
}

int display(double linear) {
    const double x = std::clamp(linear, 0., 1.);
    return int(std::lround(255 * (x <= .0031308 ? 12.92 * x : 1.055 * std::pow(x, 1 / 2.4) - .055)));
}
void instances(Renderer& r) {
    auto s = stage();
    const auto prototype = s.entities[0];
    s.entities.assign(3, prototype);
    for (int i = 0; i < 3; ++i) {
        auto& e = s.entities[i];
        e.id += i;
        e.position.x = (i - 1) * 1.5f;
        e.size = {1.25f, .45f + .35f * i, .9f};
        e.bevel.radius = i == 0 ? .10f : i == 1 ? .32f : 49000.f;
        e.bevel.segments = 6;
    }
    s.entities[2].taper = {BoxFace::NegativeZ, 1};
    r.clearAssets();
    auto batch = [&](unsigned loads, unsigned groups) {
        const auto st = draw(r, s).stats;
        check(st.assetLoads == loads && st.draws == groups && st.instances == 3,
              "Incorrect bevel sharing or batch count");
        for (int i = 0; i < 3; ++i)
            pick(r, s, cx + 96 * (i - 1), cy, 41 + i);
        return st;
    };
    const auto first = batch(1, 1);
    for (int i = 0; i < 3; ++i)
        pick(r, s, cx + 96 * (i - 1) + 35, cy - 26, i == 0 ? 41 : 0);
    s.entities[0].bevel.radius = .42f;
    s.entities[0].size.y = 1;
    check(batch(0, 1).assetBytes == first.assetBytes, "Radius or size edit allocated another mesh");
    pick(r, s, cx - 96 + 35, cy - 26, 0);
    s.entities[1].bevel.segments = 8;
    batch(1, 2);
    s.entities[2].taper = {BoxFace::PositiveX, .35f};
    batch(1, 3);
    s.entities[2].taper = {};
    s.entities[1].bevel.segments = 6;
    batch(0, 1);
    for (auto& e : s.entities) {
        e.bevel.radius = 0;
        e.bevel.segments = int(e.id - 40);
    }
    check(batch(1, 1).triangles == 36, "Zero-radius instances did not share the legacy mesh");
}

void animation(Renderer& r) {
    auto s = stage();
    auto& e = s.entities[0];
    e.bevel.radius = .54f;
    e.bevel.segments = 8;
    // Only the view-axis size changes. Its effect on the image comes
    // entirely from clamping the fixed radius to the posed size.
    e.size.y = .35f;
    setTransformKey(e, 0);
    e.size.y = 1.4f;
    setTransformKey(e, 1);
    r.clearAssets();
    Frame first, last;
    for (double t : {0., .5, 1.}) {
        const Exposure instant{{t}, 1};
        const auto f = draw(r, s, nullptr, &instant);
        auto oracle = s;
        oracle.entities[0].size.y = float(.35 + 1.05 * t); // Smoothstep equals t at these three times.
        silhouette(r, oracle, f);
        check(f.stats.assetLoads == (t == 0 ? 1u : 0u), "Changing the pose reloaded the bevel");
        if (t == 0)
            first = f;
        if (t == 1)
            last = f;
    }
    const Exposure pair{{0, 1}, 2};
    const auto average = draw(r, s, "posed-average", &pair);
    check(!average.stats.assetLoads && average.stats.exposureViews == 2,
          "Lost cached mesh during integration");
    pick(r, s, cx, cy, 0);
    const int half = display(.5 * std::pow((.8 + .055) / 1.055, 2.4));
    int count = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if ((first.at(x, y) > 100) != (last.at(x, y) > 100)) {
                check(std::abs(average.at(x, y) - half) <= 2, "Bevel did not follow each exposure instant");
                ++count;
            }
    std::cout << "  Posed coverage changed on " << count << " pixels\n";
    check(count > 500, "Pose-dependent radius did not change enough pixels");
}

void shadows(Renderer& r) {
    auto s = stage();
    s.style = Style::Realistic;
    s.environment.ambient = .05f;
    s.environment.intensity = 3;
    s.environment.sun = {1, 1, 0};
    s.environment.sunColor = {1, 1, 1};
    auto caster = s.entities[0];
    caster.id = 42;
    caster.position = {1.35f, 2.6f, 0};
    caster.size = {1.12f, .8f, 1.8f};
    caster.bevel.segments = 8;
    auto& floor = s.entities[0];
    floor.castShadow = false;
    floor.size = {9, .1f, 6};
    floor.position.y = -.05f;
    floor.color = {.65f, .65f, .65f};
    const auto open = draw(r, s);
    s.entities.push_back(caster);
    s.environment.shadows = true;
    for (int mode : {0, 1, 2}) {
        auto& e = s.entities[1];
        e.bevel.radius = mode ? .33f : 0.f;
        if (mode == 2)
            e.taper = {BoxFace::PositiveZ, .45f};
        const auto f = draw(r, s, mode == 0 ? "shadow-sharp" : mode == 1 ? "shadow-round" : "shadow-taper");
        check(f.stats.shadowInstances == 1 && f.stats.shadowDraws == 1, "Expected one shadow caster");
        // Projection onto the plane normal to (1,1,0) sends the inner
        // cuboid to a rectangle and its rounding sphere to a disk.
        const double rad = e.bevel.radius, root = std::sqrt(2.);
        const double ax = (.56 + .4 - 2 * rad) / root, az = .9 - rad;
        int dark = 0, recovered = 0;
        for (int j = cy - 75; j < cy + 75; ++j)
            for (int i = 5; i < cx - 4; ++i) {
                const double z = (cy - j - .5) / ppm, x = (i + .5 - cx) / ppm + 1.25;
                const double scale = 1 - (1 - e.taper.scale) * std::clamp(.5 + z / 1.8, 0., 1.);
                const double u = x / (root * scale);
                const double d = ppm * rect(u, z, ax + rad, az + rad, rad);
                const int drop = open.at(i, j) - f.at(i, j);
                if (d < -2 / scale) {
                    check(drop >= 65, "Missing projected shadow interior");
                    ++dark;
                } else if (d > 2 / scale) {
                    check(std::abs(drop) <= 3, "Caster extended beyond its rounded shadow");
                    if (std::abs(x) < .92 && std::abs(z) < .86)
                        ++recovered;
                }
            }
        std::cout << "  Shadow " << mode << " interior " << dark << " recovered " << recovered << '\n';
        check(dark > 4000 && (!mode || recovered > 400), "Shadow probes did not cover the removed corners");
        pick(r, s, cx - 80, cy, 41);
        pick(r, s, cx + 86, cy, 42);
    }
}

struct Maps {
    fs::path dir;
    Maps() {
        const auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int i = 0; i < 32; ++i) {
            dir = fs::temp_directory_path() / ("mq-bevel-" + std::to_string((seed + i) % 1000000));
            if (fs::create_directory(dir))
                return;
        }
        throw std::runtime_error("Cannot create calibration directory");
    }
    std::string path(const char* file) const { return utf8((dir / file).native()); }
    ~Maps() {
        std::error_code ec;
        for (const auto* name : {"normal.png", "uv.png"})
            fs::remove(dir / name, ec);
        fs::remove(dir, ec);
    }
};
void lighting(Renderer& r) {
    Maps maps;
    auto s = stage();
    s.environment.ambient = 0;
    s.environment.intensity = 3;
    s.environment.sunColor = {1, 1, 1};
    s.environment.sun = {0, 1, 0};
    auto& e = s.entities[0];
    e.bevel.radius = .5f;
    e.bevel.segments = 8;
    e.color = {1, 1, 1};
    const auto overhead = draw(r, s, "overhead");
    s.environment.sun = {1, 0, 0};
    const auto rim = draw(r, s, "side");
    auto& m = s.materials.emplace_back();
    m.id = e.material = 1;
    m.normal = maps.path("normal.png");
    savePNG({1, 1, {255, 128, 128, 255}}, m.normal);
    const auto mapped = draw(r, s, "tangent");
    int worst = 0, tangent = 0;
    // The visible quarter circle starts 64 px right of center and has
    // radius 32. Lambert shading against +X and +Y independently measures
    // both normal components, including across the 45 degree chart join.
    for (int i = 3; i < 30; ++i) {
        const double nx = (i + .5) / 32, ny = std::sqrt(1 - nx * nx);
        const int x = cx + 64 + i;
        const int up = display(.9 * ny), right = display(.9 * nx);
        worst = std::max({worst, std::abs(overhead.at(x, cy) - up), std::abs(rim.at(x, cy) - right),
                          rim.at(cx - 65 - i, cy)});
        // On the +Y chart a +U normal map points along (ny,-nx,0).
        if (nx < .65)
            tangent = std::max(tangent, std::abs(mapped.at(x, cy) - up));
    }
    std::cout << "  Shoulder code error " << worst << " tangent " << tangent << '\n';
    check(worst <= 4 && tangent <= 4, "Wrong world-space normal or normal-map basis on rounded edge");

    m.normal.clear();
    m.albedo = maps.path("uv.png");
    m.unlit = true;
    Image img{64, 64, {}};
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            img.rgba.insert(img.rgba.end(), {uint8_t(x < 32 ? 40 : 220), uint8_t(y < 16 ? 220 : 40),
                                             uint8_t(y >= 48 ? 220 : 40), 255});
        }
    savePNG(img, m.albedo);
    e.size = {3, 1.25f, 1.8f};
    e.bevel.radius = .2f;
    e.taper = {BoxFace::PositiveX, .35f};
    const auto uv = draw(r, s, "uv");
    for (int side : {-1, 1})
        for (int band : {-1, 0, 1}) {
            // Target U=.25/.75, V=.14/.50/.86. Both triangulations of the
            // central trapezoid interpolate within the same color bands.
            const double contraction = 1 - .65 * (.5 + .25 * side);
            const int x = cx + 48 * side, y = int(cy - band * .36 * 1.8 * ppm * contraction);
            pick(r, s, x, y, e.id);
            const int expected[] = {side < 0 ? 40 : 220, band > 0 ? 220 : 40, band < 0 ? 220 : 40};
            for (int k = 0; k < 3; ++k)
                check(std::abs(uv.at(x, y, k) - expected[k]) <= 3, "Material chart moved under taper");
        }
}

void inspect(Renderer& r) {
    auto s = stage();
    s.camera.view = CameraView::Isometric;
    s.camera.span = 3.8f;
    s.style = Style::Realistic;
    s.environment.ambient = .55f;
    s.environment.intensity = 3;
    s.environment.background = {.12f, .13f, .16f};
    auto& e = s.entities[0];
    e.color = {.92f, .54f, .22f};
    e.metallic = .45f;
    e.roughness = .31f;
    e.size = {2.4f, 1.15f, 1.5f};
    const auto hard = draw(r, s, "material-sharp");
    e.bevel.radius = .22f;
    e.bevel.segments = 6;
    const auto curved = draw(r, s, "material-beveled");
    int changed = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            changed += std::abs(hard.at(x, y) - curved.at(x, y)) > 12;
    check(changed > 400, "Isometric material did not respond to beveling");
    pick(r, s, cx, cy, e.id);
}
} // namespace

int main(int argc, char** argv) {
    bool software = true, selected = false;
    std::string destination;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (!selected && (arg == "--hardware" || arg == "--warp")) {
            selected = true;
            software = arg == "--warp";
        } else if (arg == "--capture" && destination.empty() && i + 1 < argc && argv[i + 1][0] &&
                   argv[i + 1][0] != '-') {
            destination = argv[++i];
        } else {
            std::cerr << "Usage: test-qa-bevel [--hardware|--warp] [--capture NEW_DIRECTORY]\n";
            return 2;
        }
    }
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
        check(device.software == software, "Requested adapter unavailable");
        if (!destination.empty()) {
            captures = localFile(destination);
            check(fs::create_directory(captures), "Choose a new capture directory");
        }
        std::cout << "Box bevel QA on " << device.adapter << ", software " << software << ", " << w << 'x'
                  << h << '\n';
        auto& r = device.renderer;
        outlines(r);
        instances(r);
        animation(r);
        lighting(r);
        shadows(r);
        inspect(r);
        std::cout << "Bevel image checks passed over " << draws << " draws\n";
    } catch (const std::exception& e) {
        std::cerr << "Bevel failure at draw " << draws << ". " << e.what() << '\n';
        result = 1;
    }
#ifdef _WIN32
    CoUninitialize();
#endif
    return result;
}
