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
// Non-square output, coplanar triangle. The focal length in pixels is
// 150, so the raster spans exactly 60 pixels on each leg of the triangle.
constexpr int width = 277, height = 150;
constexpr auto bytes = uint64_t(width) * height * 16;
constexpr auto stream = 3 * 48;
using Pixels = std::vector<uint8_t>;
Scene setup(const std::string& path) {
    Scene s;
    s.style = Style::Clean;
    s.camera.position = {0, 0, -1};
    s.camera.fov = 53.130102f;
    s.camera.focusMeters = 1;
    s.environment.shadows = false;
    s.environment.background = {};
    auto& e = s.entities.emplace_back();
    e.id = 1;
    e.name = "Tap marker";
    e.shape = Shape::Model;
    e.size = {.4f, .4f, .001f};
    e.path = path;
    e.color = {1, 1, 1};
    e.animation = {0, 0, 0, false, 1, .5f, 0, 0};
    validate(s);
    return s;
}
Pixels read(Renderer& r) {
    if (!r.warning().empty())
        throw std::runtime_error(r.warning());
    auto p = r.pixels();
    expect(p.size() == width * height * 4, "Readback size");
    return p;
}
void checkCounts(const RenderStats& s, unsigned total, unsigned sharp, unsigned lens, unsigned spatial) {
    expect(s.exposureViews == total, "Coverage pass count");
    expect(s.exposureSamples == sharp && s.lensSamples == lens && s.spatialSamples == spatial,
           "Temporal, lens or spatial count");
    expect(s.accumulationBytes == (total > 1 ? bytes : 0),
           "Accumulation space must be independent of tap count");
}

void focused(Renderer& r, Scene s) {
    r.clearAssets();
    s.sampleTime = .25;
    r.drawStill(s, width, height);
    const auto legacy = read(r);
    checkCounts(r.stats(), 1, 1, 1, 1);
    expect(r.pick(s, .39f, .6f) == 1, "Single-view selection");
    r.drawStill(s, width, height, 8, 1);
    expect(read(r) == legacy, "Explicit centered tap differs from default");
    for (const int taps : {4, 8, 16}) {
        s.camera.apertureMm = 0;
        r.clearAssets();
        r.drawStill(s, width, height, 8, taps);
        auto sharp = read(r);
        auto a = r.stats();
        checkCounts(a, taps, 1, 1, taps);
        expect(a.exposurePoses == 1 && a.exposureAnimatedBytes == stream, "Redundant pose per subpixel");
        expect(sharp != legacy && r.pick(s, .39f, .6f) == 0, "Unresolved coverage or stale ID target");
        // The geometry lies on the focus plane. It must move only with
        // spatial offsets. Multiplying both shifts by w-focus loses AA.
        s.camera.apertureMm = 32;
        r.drawStill(s, width, height, 8, taps);
        auto pupil = read(r);
        auto b = r.stats();
        checkCounts(b, taps * 8, 1, 8, taps);
        expect(!b.exposurePoses && !b.exposureAnimatedBytes, "Static phase was sampled again");
        expect(a.targetBytes == b.targetBytes && a.triangles == b.triangles,
               "Lens changes topology or targets");
        int maxError = 0;
        for (size_t i = 0; i < sharp.size(); ++i)
            maxError = std::max(maxError, std::abs(int(sharp[i]) - pupil[i]));
        rigchecks::close(maxError, 0, "Focus plane shift", 1);
        r.drawStill(s, width, height, 8, taps);
        expect(read(r) == pupil, "Static lens plus coverage frame must repeat");
        std::cout << taps << " taps x 8 lens samples, focus error " << maxError << ", targets "
                  << a.targetBytes << '\n';
    }
}

void shutter(Renderer& r, Scene s) {
    r.clearAssets();
    Camera lens = s.camera;
    lens.apertureMm = 20;
    s.keys = {{0, s.camera, false}, {.5f, lens, true}};
    validate(s);
    Exposure e;
    e.count = 2;
    e.times[0] = .25;
    e.times[1] = .75;
    e.lensSamples = 8;
    e.spatialSamples = 4;
    // This direct exposure deliberately crosses a camera and action cut.
    // The usual shutter planner clips to one shot before reaching this path.
    r.drawExposure(s, width, height, e);
    const auto p = read(r);
    checkCounts(r.stats(), 36, 2, 8, 4);
    expect(r.stats().exposurePoses == 2 && r.stats().exposureAnimatedBytes == 2 * stream,
           "Pose work scaled with spatial or pupil samples");
    expect(s.sampleTime == .75 && s.camera.apertureMm == 20, "Last time sample lost");
    const auto code = [&](int dx, int channel) {
        return p.at(4 * ((height / 2 + 15) * width + width / 2 + dx) + channel);
    };
    // First time contributes one saturated red sample, second time eight
    // saturated blue samples. Each contributes half of the linear result.
    rigchecks::close(code(-45, 0), 188, "Pinhole time weight", 2);
    rigchecks::close(code(15, 2), 188, "Open pupil time weight", 2);
    expect(code(-45, 2) < 8 && code(15, 0) < 8, "Transition phase crossed the frame");
    const auto stable = r.stats();
    for (int count : {0, 2, 3, 6, 17, 2147483647}) {
        e.spatialSamples = count;
        bool rejected = false;
        try {
            r.drawExposure(s, width, height, e);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        expect(rejected && read(r) == p && r.stats().exposureViews == stable.exposureViews,
               "Invalid tap count damaged previous frame");
    }
    e.spatialSamples = 16;
    e.lensSamples = 16;
    bool rejected = false;
    try {
        r.drawExposure(s, width, height, e);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    expect(rejected && read(r) == p && s.sampleTime == .75 && s.camera.apertureMm == 20,
           "272-pass exposure was not atomic");
    e.count = 1;
    e.times[0] = .75;
    r.drawExposure(s, width, height, e);
    checkCounts(r.stats(), 256, 1, 16, 16);
    expect(read(r) != p, "Valid frame after rejection failed");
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
        std::cout << "Spatial render on " << gpu.adapter << '\n';
        const auto s = setup(files.write(crossfade::triangle()));
        focused(gpu.renderer, s);
        shutter(gpu.renderer, s);
        std::cout << rigchecks::checks << " spatial render checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << "After " << rigchecks::checks << " spatial checks, " << e.what() << '\n';
        status = 1;
    }
#ifdef _WIN32
    CoUninitialize();
#endif
    return status;
}
