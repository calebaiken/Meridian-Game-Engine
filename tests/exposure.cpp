#include "engine/d3d11/render_device.hpp"
#include "engine/shutter.hpp"
#include "rig-fixtures.hpp"
#include <objbase.h>
#include <string_view>

using namespace meridian;
using namespace rigchecks;

namespace {
using Pixels = std::vector<uint8_t>;
constexpr int w = 192, h = 128;
constexpr Vec3 white{1, 1, 1};

struct Fixtures : Temp {
    fs::path sheet = folder / "exposure.png";
    ~Fixtures() {
        std::error_code ignored;
        fs::remove(sheet, ignored);
    }
};

Scene base(Dimension dim = Dimension::Flat, Style style = Style::Clean) {
    Scene s;
    s.dimension = dim;
    s.style = style;
    s.camera.position = {0, 0, -12};
    s.camera.span = 4;
    if (dim == Dimension::Space)
        s.camera.view = CameraView::TopDown;
    s.environment.shadows = false;
    s.environment.intensity = 0;
    s.environment.ambient = 1;
    return s;
}
Entity& box(Scene& s, Vec3 position, Vec3 size, Vec3 rgb = white) {
    auto& e = s.entities.emplace_back();
    e.id = uint32_t(s.entities.size());
    e.position = position;
    e.size = size;
    e.color = rgb;
    return e;
}
void moveX(Entity& e, float start, float end, float t0 = 0, float t1 = 1) {
    e.position.x = start;
    setTransformKey(e, t0);
    e.position.x = end;
    setTransformKey(e, t1);
}
Pixels instant(Renderer& r, Scene s, double t, int width = w, int height = h) {
    s.camera = sampleCamera(s, t);
    sampleTransforms(s, t);
    r.draw(s, width, height, false);
    if (!r.warning().empty())
        throw std::runtime_error(r.warning());
    return r.pixels();
}
void expose(Renderer& r, Scene& s, const Exposure& taps, int width = w, int height = h) {
    validate(s);
    r.drawExposure(s, width, height, taps);
    if (!r.warning().empty())
        throw std::runtime_error(r.warning());
    expect(r.view() && r.stats().exposureSamples == uint32_t(taps.count), "Missing exposure or sample count");
    expect(s.sampleTime == taps.times[taps.count - 1], "Scratch clock differs from last sample");
}
int code(const Pixels& rgba, int width, int x, int y, int channel = 0) {
    return rgba.at(4 * (y * width + x) + channel);
}
int display(double x, bool filmic = false) {
    if (filmic)
        x = x * (2.51 * x + .03) / (x * (2.43 * x + .59) + .14);
    x = std::clamp(x, 0., 1.);
    return int(std::lround(255 * (x < .0031308 ? 12.92 * x : 1.055 * std::pow(x, 1 / 2.4) - .055)));
}
double radiance(int value, bool filmic) {
    double x = value / 255.;
    double y = x < .04045 ? x / 12.92 : std::pow((x + .055) / 1.055, 2.4);
    if (!filmic)
        return y;
    const double a = 2.51 - 2.43 * y, b = .03 - .59 * y;
    return (std::sqrt(b * b + .56 * a * y) - b) / (2 * a);
}

void single(Renderer& r) {
    for (auto dim : {Dimension::Flat, Dimension::Layered, Dimension::Space})
        for (auto style : {Style::Pixel16, Style::Pixel32, Style::Clean, Style::Cartoon, Style::Realistic,
                           Style::Cinematic}) {
            auto s = base(dim, style);
            auto& e = box(s, {}, {1, 1, 1});
            moveX(e, -.5f, 1);
            for (int i = 0; i < 2; ++i) {
                s.camera.target.x = s.camera.position.x = e.keys[i].position.x;
                s.camera.span = float(5 - i);
                setKey(s, float(i), s.camera);
            }
            const auto reference = instant(r, s, .5);
            const auto before = r.stats();
            auto taps = ShutterPlan(s, 24, {32, 0}).at(.5);
            expect(taps.count == 1, "Closed shutter must sample the center exactly once");
            taps.times[1] = std::numeric_limits<double>::quiet_NaN(); // Unused tail.
            expose(r, s, taps);
            const auto after = r.stats();
            expect(r.pixels() == reference && r.pick(s, .5f, .5f) == e.id,
                   "Single sample changed color or ID");
            expect(s.camera.target.x == .25f && s.camera.span == 4.5f && e.position.x == .25f,
                   "Single sample must evaluate both camera and object tracks");
            expect(after.accumulationBytes == 0 && before.accumulationBytes == 0 &&
                       before.exposureSamples == 1 && after.targetBytes == before.targetBytes &&
                       after.width == before.width && after.height == before.height &&
                       after.instances == before.instances && after.draws == before.draws &&
                       after.triangles == before.triangles,
                   "Single sample changed target or draw counts");
        }
    std::cout << "Single tap matched ordinary output in 18 dimension and style combinations\n";
}

void pulse(Renderer& r, Fixtures& files) {
    auto s = base();
    auto& e = box(s, {}, {16, 16, .1f});
    e.shape = Shape::Sprite;
    e.path = utf8(files.sheet.wstring());
    savePNG({2, 1, {0, 0, 0, 255, 255, 255, 255, 255}}, e.path);
    e.spriteClip = 1;
    s.spriteClips.push_back({1, "Pulse", 2, 1, 24, {}});
    constexpr double boundary = 1. / 24;
    const auto half = ShutterPlan(s, 24, {2, 360}).at(boundary);
    expose(r, s, half, 9, 5);
    const int gray = code(r.pixels(), 9, 4, 2);
    expect(half.count == 2 && gray == 188, "Half-duty pulse should encode linear 0.5 as sRGB 188");
    int worst = 0;
    for (int n = 1; n <= 32; ++n) {
        Exposure taps;
        taps.count = n;
        for (int i = 0; i < n; ++i)
            taps.times[i] = (i & 1) ? 0 : boundary;
        expose(r, s, taps, 9, 5);
        const auto pixels = r.pixels();
        const int expected = display(double((n + 1) / 2) / n);
        expect(pixels.size() == 9 * 5 * 4, "Small exposure output size");
        for (size_t i = 0; i < pixels.size(); i += 4) {
            worst = std::max(worst, std::abs(int(pixels[i]) - expected));
            expect(pixels[i] == pixels[i + 1] && pixels[i] == pixels[i + 2] && pixels[i + 3] == 255,
                   "Neutral sheet gained color or lost opacity");
        }
        const auto stats = r.stats();
        expect(stats.accumulationBytes == (n == 1 ? 0 : 9 * 5 * 16) &&
                   stats.targetBytes == 9 * 5 * 12 + stats.accumulationBytes,
               "Accumulation bytes must not scale with sample count");
        expect(r.pick(s, .5f, .5f) == (n == 1 ? e.id : 0),
               "Multi-tap images cannot return a single object ID");
    }
    expect(worst <= 1, "Shutter energy drift over 1 to 32 samples");
    // Only one tap sees the emitting texel. Saturating individual samples
    // before summing would turn this into a nearly black pixel.
    e.emission = 63;
    s.environment.exposure = .25f;
    for (int n : {31, 32}) {
        Exposure taps{{boundary}, n};
        expose(r, s, taps, 9, 5);
        expect(std::abs(code(r.pixels(), 9, 4, 2) - display(16. / n)) <= 1,
               "HDR pulse clipped before averaging");
    }
    std::cout << "Two-cell shutter gray " << gray << ", peak code error across 32 sample counts " << worst
              << '\n';
}

void motion(Renderer& r, Fixtures& files) {
    auto s = base();
    box(s, {}, {24, 24, .1f}, {});
    auto& actor = box(s, {}, {.75f, .75f, .1f});
    moveX(actor, .5f, -.5f);
    for (int i = 0; i < 2; ++i) {
        s.camera.position.x = s.camera.target.x = float(i) - .5f;
        setKey(s, float(i), s.camera);
    }
    expose(r, s, {{0, 1}, 2});
    auto frame = r.pixels();
    expect(code(frame, w, 64, 64) == 188 && code(frame, w, 128, 64) == 188 && code(frame, w, 96, 64) == 0,
           "Camera and transform motion did not combine at each tap");
    actor.keys[1].cut = s.keys[1].cut = true;
    const ShutterPlan cut(s, 24, {4, 360});
    for (double t : {std::nextafter(1., 0.), 1.}) {
        expose(r, s, cut.at(t));
        const auto integrated = r.pixels();
        expect(integrated == instant(r, s, t), "Shutter exposed the opposite side of a cut");
    }
    s.keys.clear();
    s.camera = defaultCamera(Dimension::Flat);
    s.camera.span = 8;
    actor.keys.clear();
    actor.position = {};
    actor.shape = Shape::Model;
    actor.path = files.write(skin(false));
    actor.size = {2, 2, .001f};
    actor.animation = {0, 1, 0, false};
    auto probe = [](const auto& pixels) { return code(pixels, 256, 136, 108); };
    const int rest = probe(instant(r, s, 0, 256, 256));
    const int moved = probe(instant(r, s, 1, 256, 256));
    expose(r, s, {{1, 0}, 2}, 256, 256);
    const int half = probe(r.pixels());
    expect(rest == 0 && moved == 255 && half == 188, "Two-joint skin failed to advance inside a shutter");
    std::cout << "Skinned silhouette codes at rest, posed, averaged " << rest << ' ' << moved << ' ' << half
              << '\n';
}

void silhouettes(Renderer& r, Style style, bool unlit = true) {
    auto s = base(Dimension::Space, style);
    const bool filmic = style == Style::Cinematic;
    if (filmic)
        s.renderScale = 2.f / 3.f; // Exactly one internal pixel per output pixel.
    auto& mat = s.materials.emplace_back();
    mat.id = 7;
    mat.unlit = unlit;
    const Vec3 gray{.5f, .5f, .5f};
    box(s, {0, -.05f, 0}, {12, .1f, 12}, gray).material = 7;
    auto& step = box(s, {0, .08f, 0}, {1.2f, .16f, 1.2f}, gray);
    step.material = 7;
    moveX(step, -1, 1);
    if (filmic)
        for (auto& e : s.entities) {
            e.roughness = .8f;
            e.metallic = 0;
        }
    Pixels clear;
    if (filmic && unlit) {
        step.enabled = false;
        clear = instant(r, s, 0);
        step.enabled = true;
    }
    const auto a = instant(r, s, 0);
    if (filmic)
        expect(r.pick(s, 1.f / 3, .5f) == 2 && r.pick(s, 2.f / 3, .5f) == 1, "Missing left step");
    const auto b = instant(r, s, 1);
    if (filmic)
        expect(r.pick(s, 1.f / 3, .5f) == 1 && r.pick(s, 2.f / 3, .5f) == 2, "Missing right step");
    expose(r, s, {{0, 1}, 2});
    const auto integrated = r.pixels();
    expose(r, s, {{1, 0}, 2});
    expect(integrated == r.pixels(), "Stationary silhouette inherited from the final tap");
    if (filmic && unlit) {
        // The step is visible in the ID buffer. Equal unlit gray must hide
        // its entire silhouette in both sharp frames and in the exposure.
        int change = 0;
        for (size_t i = 0; i < clear.size(); ++i) {
            const int ref = clear[i];
            change = std::max(
                {change, std::abs(a.at(i) - ref), std::abs(b.at(i) - ref), std::abs(integrated.at(i) - ref)});
            if (i % 4 == 3 && (ref != 255 || a[i] != 255 || b[i] != 255 || integrated[i] != 255))
                throw std::runtime_error("Nonopaque moving step");
        }
        std::cout << "Unlit moving step maximum change " << change << '\n';
        expect(clear.size() == size_t(w) * h * 4 && std::abs(int(clear[0]) - 128) <= 2 && change <= 1,
               "Contact shading darkened the unlit moving step");
        return;
    }
    int measured = 0, peak = 0;
    for (size_t i = 0; i < a.size(); i += 4) {
        if (std::abs(int(a[i]) - b[i]) < 8)
            continue;
        ++measured;
        const double mean = (radiance(a[i], filmic) + radiance(b[i], filmic)) * .5;
        peak = std::max(peak, std::abs(int(integrated[i]) - display(mean, filmic)));
    }
    std::cout << (filmic ? "Contact" : "Cartoon") << " moving edge samples " << measured
              << ", peak linear-light prediction error " << peak << '\n';
    expect(measured >= 35 && peak <= 2, "Contours or contact shading did not follow the moving step");
}

void bloom(Renderer& r) {
    auto s = base(Dimension::Space);
    auto& env = s.environment;
    env.exposure = .25f;
    env.ambient = 0;
    env.bloom = 2;
    env.threshold = 1.125f;
    box(s, {0, -1, 0}, {16, .5f, 16}, {});
    auto& emitter = box(s, {}, {16, .5f, 16});
    emitter.emission = 2;
    moveX(emitter, 40, 0);
    expose(r, s, {{0, 1}, 2});
    const int below = code(r.pixels(), w, w / 2, h / 2);
    const auto d = r.stats();
    env.threshold = .5f;
    expose(r, s, {{1, 0}, 2});
    const int above = code(r.pixels(), w, w / 2, h / 2);
    expect(std::abs(below - display(.25)) <= 2 && std::abs(above - display(.5)) <= 2,
           "Bloom did not extract the time-averaged linear highlight");
    expect(d.visible == 2 && r.stats().visible == 1 && r.stats().culled == 1,
           "Stale final geometry counters");
    expect(d.bloomPasses > 0 && d.bloomBytes > 0 && d.bloomPasses == r.stats().bloomPasses &&
               d.targetBytes == 32 * w * h + d.bloomBytes,
           "Unexpected post-processing target bytes");
    std::cout << "Mean energy 1 at exposure 0.25, threshold 1.125 gave " << below << ", threshold 0.5 gave "
              << above << '\n';
}

void budget(Renderer& r) {
    auto s = base(Dimension::Space);
    const auto checkTargets = [&](int width, int height) {
        expose(r, s, {{0, 1}, 2}, width, height);
        const auto d = r.stats();
        const auto average = uint64_t(16) * std::min(d.width, width) * std::min(d.height, height);
        const auto internal = uint64_t(12) * d.width * d.height + average;
        expect(d.accumulationBytes == average && d.targetBytes == uint64_t(4) * width * height + internal,
               "Accumulator must use the smaller of source and destination sizes");
        expect(internal <= 96ull * 1024 * 1024, "Temporal color, depth and IDs exceeded the working limit");
        return d;
    };
    for (float scale : {.25f, 1.f, 2.f}) {
        s.renderScale = scale;
        checkTargets(129, 79);
        checkTargets(1, 1);
    }
    s.renderScale = 1.5f;
    auto full = checkTargets(1920, 1080);
    expect(full.width == 2880 && full.height == 1620, "1080p supersampling reduced despite available space");
    s.renderScale = 1;
    auto limited = checkTargets(2048, 1800);
    expect(limited.width < 2048 && limited.height < 1800 &&
               uint64_t(limited.width) * limited.height > 3500000,
           "Large exposure failed to fit the 96 MiB limit efficiently");
    std::cout << "1920x1080 internal " << full.width << 'x' << full.height << " accumulation bytes "
              << full.accumulationBytes << ", bounded 2048x1800 internal " << limited.width << 'x'
              << limited.height << '\n';
    s = base();
    box(s, {}, {1, 1, 1});
    expose(r, s, {{}, 32}, 97, 71);
    const auto last = r.pixels();
    const auto ordinary = instant(r, s, 0, 97, 71);
    expect(last == ordinary && !r.stats().accumulationBytes && r.stats().targetBytes == 97 * 71 * 12 &&
               r.stats().exposureSamples == 1 && r.pick(s, .5f, .5f) == 1,
           "Returning to ordinary draw retained shutter resources or disabled picking");
    expose(r, s, {{}, 2}, 97, 71);
    expect(r.pixels() == ordinary, "Resuming a shutter retained old energy");
    expose(r, s, {}, 97, 71);
    expect(r.pixels() == ordinary && !r.stats().accumulationBytes && r.pick(s, .5f, .5f) == 1,
           "Single tap did not restore ordinary rendering");
}

void recovery(Renderer& r, const Fixtures& files) {
    auto s = base();
    auto& e = box(s, {}, {1, 1, 1});
    moveX(e, 100, 0);
    e.position.x = -100;
    setTransformKey(e, 2);
    expose(r, s, {{1}, 1});
    const auto last = r.pixels();
    const auto unchanged = [&] {
        expect(s.sampleTime == 1 && e.position.x == 0 && r.pixels() == last && r.pick(s, .5f, .5f) == 1,
               "Invalid parameters mutated the scratch scene or the last completed frame");
    };
    for (int count : {-1, 0, 33}) {
        reject([&] { r.drawExposure(s, w, h, {{0}, count}); }, "Invalid shutter sample count accepted");
        unchanged();
    }
    for (double bad : {-1., std::nextafter(double(s.duration), 100.), std::numeric_limits<double>::infinity(),
                       std::numeric_limits<double>::quiet_NaN()}) {
        reject([&] { r.drawExposure(s, w, h, {{0, bad}, 2}); }, "Invalid late sample time accepted");
        unchanged();
    }
    reject([&] { r.drawExposure(s, 0, h, {{0, 1}, 2}); }, "Invalid viewport accepted");
    unchanged();

    // The missing sprite enters the frustum only for the middle tap.
    e.shape = Shape::Sprite;
    e.path = utf8((files.folder / "absent.png").wstring());
    validate(s);
    for (const Exposure taps : {Exposure{{0, 1, 2}, 3}, Exposure{{1}, 1}}) {
        r.drawExposure(s, w, h, taps);
        expect(!r.warning().empty() && s.sampleTime == 1, "First warning lost or subsequent taps sampled");
        expect(!r.view() && r.pixels().empty() && !r.pick(s, .5f, .5f) && !r.stats().accumulationBytes,
               "Unfinished exposure leaked a partial frame, object ID or accumulator");
    }
    e.shape = Shape::Box;
    e.path.clear();
    expose(r, s, {{1, 1}, 2});
    expect(r.pixels() == last, "A failed exposure contaminated retry");
}

// A calibration strip, read directly from the native pipeline.
void capture(Renderer& r, const std::string& output) {
    constexpr int width = 376, height = 240, gap = 6, total = 3 * width + 2 * gap;
    Image image{total, height, Pixels(4 * total * height, 255)};
    auto s = base(Dimension::Space, Style::Cinematic);
    s.camera = {{.5f, 4.5f, -10}, {0, .5f, 0}, 22, 5};
    auto& env = s.environment;
    env.shadows = true;
    env.sun = {-.55f, 1, -.4f};
    env.intensity = 4;
    env.ambient = .52f;
    env.background = {.095f, .09f, .134f};
    box(s, {0, -.22f, 0}, {6.1f, .22f, 3.8f}, {.23f, .21f, .3f});
    box(s, {0, -.06f, 0}, {6, .12f, 3.65f}, {.62f, .59f, .65f});
    box(s, {-2.35f, .62f, .72f}, {.65f, 1.24f, .65f}, {.14f, .6f, .62f});
    box(s, {2.35f, .48f, .72f}, {.76f, .96f, .76f}, {1, .68f, .28f}).shape = Shape::Cylinder;
    auto& sphere = box(s, {0, .68f, -.46f}, {1.36f, 1.36f, 1.36f}, {.92f, .32f, .42f});
    sphere.shape = Shape::Sphere;
    sphere.segments = 64;
    sphere.roughness = .24f;
    moveX(sphere, -2, 2, .45f, .55f);
    int offset = 0;
    for (int samples : {1, 8, 32}) {
        expose(r, s, ShutterPlan(s, 24, {samples, 360}).at(.5), width, height);
        expect(r.stats().visible == 5 && r.stats().shadowInstances == 5, "Missing shutter calibration shape");
        const auto frame = r.pixels();
        expect(frame.size() == 4 * width * height, "Incomplete shutter calibration readback");
        for (int y = 0; y < height; ++y)
            std::copy_n(frame.begin() + y * width * 4, width * 4,
                        image.rgba.begin() + (y * total + offset) * 4);
        offset += width + gap;
    }
    savePNG(image, output);
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    bool warp = true;
    std::string output;
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view arg = argv[i];
        if (arg == L"--hardware")
            warp = false;
        else if (arg == L"--warp")
            warp = true;
        else if (arg == L"--capture" && i + 1 < argc)
            output = utf8(argv[++i]);
        else
            return 2;
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 2;
    int status = 0;
    try {
        Fixtures files;
        d3d::RenderDevice gpu(warp);
        expect(warp == gpu.software, "Requested adapter unavailable");
        std::cout << "Temporal exposure on " << gpu.adapter << '\n';
        auto& r = gpu.renderer;
        single(r);
        pulse(r, files);
        motion(r, files);
        silhouettes(r, Style::Cinematic);
        silhouettes(r, Style::Cinematic, false);
        silhouettes(r, Style::Cartoon);
        bloom(r);
        budget(r);
        recovery(r, files);
        if (!output.empty())
            capture(r, output);
        std::cout << checks << " exposure checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << "After " << checks << " checks, " << e.what() << '\n';
        status = 1;
    }
    CoUninitialize();
    return status;
}
