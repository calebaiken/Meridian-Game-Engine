#include "crossfade-fixtures.hpp"
#include "engine/d3d11/render_device.hpp"
#include "engine/shutter.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#ifdef _WIN32
#include <objbase.h>
#elif defined(__linux__)
#include "linux-video.hpp"
#endif

using namespace meridian;
namespace {
using rigchecks::expect;
constexpr int width = 420, height = 150;
constexpr float scale = .4f;
constexpr uint64_t upload = 3 * 48; // One triangle, three packed vertices.

// Keep the same material for motion, tint-only and mixed transitions.
std::string fixture(rigchecks::Temp& files) {
    auto b = crossfade::triangle();
    const int time = b.floats({0, 1}, 1);
    b.doc["accessors"][time]["min"] = {0};
    b.doc["accessors"][time]["max"] = {1};
    for (int i = 0; i < 2; ++i) {
        b.doc["animations"].push_back({{"name", i ? "Green" : "Red"}});
        const rigchecks::Floats a =
            i ? rigchecks::Floats{0, 1, 0, 1, 0, 1, 0, 1} : rigchecks::Floats{1, 0, 0, 1, 1, 0, 0, 1};
        crossfade::tint(b, 2 + i, 0, time, a);
    }
    return files.write(std::move(b));
}

Scene setup(const std::string& path) {
    Scene s;
    s.dimension = Dimension::Space;
    s.style = Style::Clean;
    s.environment.background = {};
    s.environment.shadows = false;
    s.camera.position = {0, 0, -1};
    s.camera.fov = 53.130102f; // 150 px per metre at z=0
    s.camera.focusMeters = 1;
    for (int i = 0; i < 3; ++i) {
        auto& e = s.entities.emplace_back();
        e.id = unsigned(i + 1);
        e.position.x = (i - 1) * .8f;
        e.size = {scale, scale, .001f};
        e.shape = Shape::Model;
        e.color = {1, 1, 1};
        e.path = path;
        e.animation = {0, 0, 0, false, 1, 0, 1, 0};
    }
    return s;
}

using Pixels = std::vector<uint8_t>;
int srgb(double v) {
    return int(std::lround(255 * (v <= .0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - .055)));
}
// A row a quarter of the side below the centre spans the leftmost 45 pixels.
// Measure both silhouette and linear material factors independently of the CPU sampler.
void marker(const Pixels& pixels, int index, double translation, double r, double g, double b) {
    const int mid = width / 2 + (index - 1) * 120;
    const int y = height / 2 + 15;
    int first = width, last = 0;
    for (int x = mid - 60; x < mid + 60; ++x) {
        const auto i = 4 * (y * width + x);
        if (std::max({pixels[i], pixels[i + 1], pixels[i + 2]}) > 30) {
            first = std::min(first, x);
            last = std::max(last, x);
        }
    }
    const double left = mid + 60 * (translation - .5);
    rigchecks::close(first, left, "Projected left edge", 1.1);
    rigchecks::close(last + 1, left + 45, "Projected right edge", 1.1);
    const auto n = 4 * (y * width + first + 20);
    rigchecks::close(pixels.at(n), srgb(r), "Linear red", 2);
    rigchecks::close(pixels.at(n + 1), srgb(g), "Linear green", 2);
    rigchecks::close(pixels.at(n + 2), srgb(b), "Linear blue", 2);
    expect(pixels.at(n + 3) == 255, "Coverage at the probe");
}

Pixels draw(Renderer& renderer, Scene& scene, double t, unsigned phases, unsigned streams,
            unsigned visible = 3) {
    validate(scene);
    scene.sampleTime = t;
    renderer.draw(scene, width, height, false);
    if (!renderer.warning().empty())
        throw std::runtime_error(renderer.warning());
    auto s = renderer.stats();
    expect(s.visible == visible && s.culled == scene.entities.size() - visible && s.instances == visible,
           "Visibility");
    expect(s.posesEvaluated == phases, "Incorrect phase count");
    expect(s.animatedBytes == streams * upload, "Incorrect stream bytes");
    auto p = renderer.pixels();
    expect(p.size() == width * height * 4, "Readback size");
    return p;
}

void distinct(Renderer& renderer, Scene s) {
    renderer.clearAssets();
    // All instances share source ID and both local times. Only the middle
    // transition has a different weight. A cache keyed by clocks alone fails.
    auto& a = s.entities[1].animation;
    a.transitionDuration = 2;
    auto p = draw(renderer, s, .5, 2, 2);
    marker(p, 0, 0, .5, .25, .5);
    marker(p, 1, -.34375, .84375, .1640625, .15625);
    marker(p, 2, 0, .5, .25, .5);
    expect(draw(renderer, s, .5, 0, 0) == p, "Warm frame mismatch");
    a.transitionDuration = 1;
    a.nextOffset = 1;
    p = draw(renderer, s, .5, 1, 1);
    marker(p, 1, -.125, .5, .5, .5);
    a.nextClip = 2;
    a.nextOffset = 0;
    p = draw(renderer, s, .5, 1, 1);
    marker(p, 1, -.25, 1, .0625, 0);
    a.offset = 1;
    p = draw(renderer, s, .5, 1, 1);
    marker(p, 1, -.125, 1, .125, 0);
    // A→A with matching clocks is identical to an ordinary A request.
    for (auto& e : s.entities)
        e.animation = {0, 0, 1, false, 0, 0, 1, 1};
    s.entities[1].animation = {0, 0, 1, false};
    p = draw(renderer, s, .5, 1, 1);
    marker(p, 1, -.25, 1, .25, 0);
    expect(draw(renderer, s, .75, 0, 0) == p, "Identity overlap lost cache reuse");
}

void hidden(Renderer& renderer, Scene s) {
    renderer.clearAssets();
    auto& hidden = s.entities[0];
    hidden.position.x = -4;
    s.entities[1].animation = {0, 0, 0, false};
    s.entities[2].animation = {1, 0, 0, false};
    // The hidden first transition has completed. Its destination phase is
    // needed after a different phase overwrites scratch geometry.
    auto p = draw(renderer, s, 1, 2, 2, 2);
    marker(p, 1, -.5, 1, .125, 0);
    marker(p, 2, .5, 0, .375, 1);
    expect(draw(renderer, s, 2, 0, 0, 2) == p, "A clamped endpoint drifted");
    hidden.animation.nextOffset = 1;
    renderer.clearAssets();
    expect(draw(renderer, s, 1, 3, 2, 2) == p, "A hidden unused pose changed the visible frame");
    hidden.animation.nextClip = 42;
    renderer.clearAssets();
    s.sampleTime = 0;
    renderer.draw(s, width, height, false);
    expect(renderer.warning().find("Next animation clip missing") != std::string::npos,
           "A missing target escaped detection before the overlap");
}

void colors(Renderer& renderer, Scene s) {
    renderer.clearAssets();
    for (auto& e : s.entities)
        e.animation = {2, 0, 0, false, 3, 0, 1, 0};
    auto p = draw(renderer, s, .5, 1, 0);
    marker(p, 1, 0, .5, .5, 0);
    s.entities[0].position.x = -4;
    s.entities[0].animation.transitionDuration = 4;
    s.entities[1].animation.transitionDuration = 2;
    p = draw(renderer, s, .5, 2, 0, 2);
    marker(p, 1, 0, .84375, .15625, 0);
    marker(p, 2, 0, .5, .5, 0);
    auto& m = s.materials.emplace_back();
    m.id = 1;
    m.unlit = true;
    s.entities[1].material = m.id;
    renderer.clearAssets();
    p = draw(renderer, s, .5, 1, 0, 2);
    marker(p, 1, 0, 1, 1, 1);
    marker(p, 2, 0, .5, .5, 0);
    // A pure tint and a moving clip still need geometry during the blend.
    s.entities[2].animation.nextClip = 1;
    p = draw(renderer, s, .5, 1, 1, 2);
    marker(p, 2, .25, .5, .1875, .5);
    p = draw(renderer, s, 0, 1, 0, 2);
    marker(p, 2, 0, 1, 0, 0);
}

void exposure(Renderer& renderer, Scene s) {
    renderer.clearAssets();
    s.camera.apertureMm = 20;
    s.entities[0].position.x = -4;
    s.entities[1].animation.transitionDuration = 2;
    const auto plan = ShutterPlan(s, 1, {4, 90, 8}).at(.5);
    validate(s);
    renderer.drawExposure(s, width, height, plan);
    if (!renderer.warning().empty())
        throw std::runtime_error(renderer.warning());
    auto st = renderer.stats();
    expect(st.exposureSamples == 4 && st.lensSamples == 8 && st.exposureViews == 32, "Shutter or lens lost");
    expect(st.exposurePoses == 8 && st.exposureAnimatedBytes == 8 * upload,
           "Recomputed poses per lens, or reused a stale frozen weight");
    expect(st.posesEvaluated == 2 && st.animatedBytes == 2 * upload, "Unexpected last-instant work");
    auto p = renderer.pixels();
    // Frozen clocks still crossfade in scene time. Symmetry gives mean
    // weight 1/2 in the right marker. The common interior spans all views.
    const int index = 4 * ((height / 2 + 15) * width + width / 2 + 120 - 8);
    rigchecks::close(p.at(index), srgb(.5), "Exposure red", 2);
    rigchecks::close(p.at(index + 1), srgb(.25), "Exposure green", 2);
    rigchecks::close(p.at(index + 2), srgb(.5), "Exposure blue", 2);
    std::cout << "32 views, " << st.exposurePoses << " pose evaluations, " << st.exposureAnimatedBytes
              << " animated bytes\n";
}
} // namespace

int main(int argc, char** argv) {
    bool software = true;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--hardware")
            software = false;
        else if (arg != "--warp" && arg != "--software")
            return 2;
    }
#ifdef _WIN32
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 2;
#endif
    int status = 0;
    try {
        rigchecks::Temp files;
#ifdef __linux__
        qa::VideoSession video(software);
#endif
        d3d::RenderDevice gpu(software);
        expect(gpu.software == software, "Adapter unavailable");
        std::cout << "Crossfade render on " << gpu.adapter << '\n';
        const auto s = setup(fixture(files));
        distinct(gpu.renderer, s);
        hidden(gpu.renderer, s);
        colors(gpu.renderer, s);
        exposure(gpu.renderer, s);
        std::cout << rigchecks::checks << " transition render checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << "After " << rigchecks::checks << " transition checks, " << e.what() << '\n';
        status = 1;
    }
#ifdef _WIN32
    CoUninitialize();
#endif
    return status;
}
