#include "engine/d3d11/render_device.hpp"
#include "engine/shutter.hpp"
#include "rig-fixtures.hpp"
#ifdef _WIN32
#include <objbase.h>
#elif defined(__linux__)
#include "linux-video.hpp"
#endif
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

using namespace meridian;
namespace {
using rigchecks::expect;
using Clock = std::chrono::steady_clock;
using Milliseconds = std::chrono::duration<double, std::milli>;
constexpr int width = 64, height = 40;
static_assert(profileCapacity == 240);
static_assert(noexcept(std::declval<const Renderer&>().profiling()));
static_assert(std::is_same_v<decltype(std::declval<Renderer&>().profile()), std::span<const FrameTiming>>);

// Same mesh, one batch. The last box in the larger scene is beyond the right edge.
Scene boxes(bool many) {
    Scene s;
    s.style = Style::Clean;
    s.camera.position = {0, 0, -4};
    s.camera.target = {};
    s.camera.fov = 90;
    s.environment.background = {};
    s.environment.ambient = s.environment.intensity = 0;
    s.environment.shadows = false;
    for (float x : {0.f, -1.5f, 1.5f, 100.f}) {
        Entity e;
        e.id = uint32_t(s.entities.size()) + 1;
        e.position.x = x;
        e.color = {1, 1, 1};
        e.emission = 1;
        s.entities.push_back(e);
        if (!many)
            break;
    }
    validate(s);
    return s;
}

void draw(Renderer& r, const Scene& s) {
    r.draw(s, width, height, false);
    if (!r.warning().empty())
        throw std::runtime_error(r.warning());
    expect(r.view() != nullptr, "Successful draw lost its output");
}

void workload(const RenderStats& s, bool many) {
    const unsigned count = many ? 3 : 1;
    expect(s.width == width && s.height == height && s.targetBytes > 0, "Wrong viewport snapshot");
    expect(s.visible == count && s.culled == unsigned(many) && s.instances == count && s.draws == 1 &&
               s.triangles == 12 * count && s.uploadBytes == 96 * count,
           "Incorrect culling, batching, geometry or instance upload");
    expect(!s.shadowDraws && !s.shadowInstances && !s.posesEvaluated && !s.animatedBytes &&
               s.exposureSamples == 1 && s.lensSamples == 1 && s.exposureViews == 1 && !s.accumulationBytes,
           "Unrelated work in a simple frame");
}

// Never interpret a timestamp for a missing sample. Which states occur depends on
// the adapter, query budget and queue depth, even across two runs on one machine.
struct GpuCounts {
    int ready = 0, pending = 0, busy = 0, disjoint = 0, unavailable = 0;
    void observe(const FrameTiming& t) {
        expect(std::isfinite(t.cpuMs) && std::isfinite(t.prepareMs) && t.prepareMs >= 0 &&
                   t.prepareMs <= t.cpuMs,
               "CPU timing is invalid or preparation exceeds the entire draw");
        // A busy draw has no query. All submitted intervals retire in FIFO order.
        expect(!pending || t.gpu == GpuTiming::Pending || t.gpu == GpuTiming::Busy,
               "A later timestamp retired ahead of an earlier pending interval");
        switch (t.gpu) {
        case GpuTiming::Ready:
            expect(std::isfinite(t.gpuMs) && t.gpuMs >= 0, "Invalid ready GPU duration");
            ++ready;
            break;
        case GpuTiming::Pending:
            ++pending;
            break;
        case GpuTiming::Busy:
            ++busy;
            break;
        case GpuTiming::Disjoint:
            ++disjoint;
            break;
        case GpuTiming::Unavailable:
            ++unavailable;
            break;
        default:
            throw std::runtime_error("Unknown GPU timing state");
        }
    }
    void report(const char* label) const {
        std::cout << label << " GPU ready=" << ready << " pending=" << pending << " busy=" << busy
                  << " disjoint=" << disjoint << " unavailable=" << unavailable << '\n';
    }
};

auto counters(const RenderStats& s) {
    return std::tie(s.width, s.height, s.visible, s.culled, s.draws, s.instances, s.triangles, s.uploadBytes,
                    s.assetLoads, s.assetBytes, s.targetBytes, s.rigBytes, s.posesEvaluated, s.animatedBytes,
                    s.poseScratchBytes, s.exposureSamples, s.lensSamples, s.exposureViews);
}

void preserved(const FrameTiming& before, const FrameTiming& after) {
    expect(before.serial == after.serial && before.cpuMs == after.cpuMs &&
               before.prepareMs == after.prepareMs && counters(before.stats) == counters(after.stats),
           "A later operation rewrote a completed frame");
    if (before.gpu == GpuTiming::Pending)
        expect(after.gpu != GpuTiming::Busy, "An accepted query became a dropped sample");
    else
        expect(before.gpu == after.gpu && (before.gpu != GpuTiming::Ready || before.gpuMs == after.gpuMs),
               "A final GPU result changed or moved to a different frame");
}

// Copy before any subsequent renderer mutation, including another poll.
FrameTiming recorded(Renderer& r, size_t size, size_t serial = 0) {
    if (!serial)
        serial = size;
    auto rows = r.profile();
    expect(r.profiling() && rows.size() == size && serial <= size && rows[serial - 1].serial == serial,
           "Unexpected history length or serial");
    GpuCounts{}.observe(rows[serial - 1]);
    return rows[serial - 1];
}

void begin(Renderer& r) {
    r.setProfiling(false);
    expect(!r.profiling() && r.profile().empty(), "Disabling did not drop history");
    r.setProfiling(true);
    expect(r.profiling() && r.profile().empty(), "A new session inherited old frames");
}

void lifecycle(Renderer& r, const Scene& one, const Scene& many) {
    expect(!r.profiling() && r.profile().empty(), "Profiling must start disabled");
    draw(r, one);
    workload(r.stats(), false);
    const auto pixels = r.pixels();
    const int center = 4 * (height / 2 * width + width / 2);
    expect(pixels.size() == width * height * 4 && pixels[center] > 200 && pixels.front() < 20 &&
               r.pick(one, .5f, .5f) == 1 && r.profile().empty(),
           "Missing calibration box, pick ID or disabled history isolation");
    begin(r);
    draw(r, one);
    const auto first = recorded(r, 1); // Visible before readback, even with pending GPU work.
    workload(first.stats, false);
    expect(counters(first.stats) == counters(r.stats()), "History omitted current renderer counters");
    r.setProfiling(true);
    expect(r.pixels() == pixels && r.pick(one, .5f, .5f) == 1, "Profiling changed pixels or picking");
    preserved(first, recorded(r, 1));

    r.drawStill(many, width, height);
    workload(r.stats(), true);
    preserved(first, recorded(r, 1));
    auto scratch = many;
    r.drawExposure(scratch, width, height, Exposure{});
    workload(r.stats(), true);
    preserved(first, recorded(r, 1));
    scratch.camera.apertureMm = 80;
    r.drawStill(scratch, width, height, 2);
    expect(r.stats().exposureViews == 2, "Lens still was not exercised");
    preserved(first, recorded(r, 1));
    Exposure exposure;
    exposure.count = exposure.lensSamples = 2;
    exposure.times[1] = .25;
    r.drawExposure(scratch, width, height, exposure);
    expect(r.stats().exposureViews == 4 && scratch.sampleTime == .25, "Missing shutter and aperture work");
    preserved(first, recorded(r, 1));

    rigchecks::reject([&] { r.draw(one, 0, height, false); }, "Accepted zero-width viewport");
    preserved(first, recorded(r, 1));
    auto invalid = one;
    invalid.entities.front().taper.scale = 2; // Throws in packet preparation, after viewport validation.
    rigchecks::reject([&] { r.draw(invalid, width, height, false); }, "Accepted invalid geometry");
    preserved(first, recorded(r, 1));
    draw(r, many);
    workload(recorded(r, 2).stats, true);
    preserved(first, recorded(r, 2, 1));
    r.setProfiling(false);
    r.setProfiling(false);
    draw(r, one);
    expect(!r.profiling() && r.profile().empty() && r.pixels() == pixels,
           "Disabling during queued work leaked frames or changed the next image");
}

void poseMemory(Renderer& r, const Scene& one) {
    rigchecks::Temp files;
    auto scene = one;
    auto& e = scene.entities.front();
    e.shape = Shape::Model;
    e.path = files.write(rigchecks::skin(false));
    e.animation.clip = 0;
    scene.sampleTime = .25;
    validate(scene);
    // Measure the same skinned triangle with the public CPU sampler. Capacities
    // can differ across standard libraries, so avoid hard-coding the footprint.
    const auto model = loadModel(e.path);
    PoseWorkspace workspace;
    Pose pose;
    expect(samplePose(model, e.animation, scene.sampleTime, pose, workspace) && workspace.bytes() > 0,
           "Skinned calibration did not allocate a workspace");
    r.clearAssets();
    begin(r);
    draw(r, scene);
    const auto posed = recorded(r, 1);
    const auto& s = posed.stats;
    expect(s.assetLoads == 1 && s.posesEvaluated == 1 && s.animatedBytes == 3 * 48 &&
               s.rigBytes == rigBytes(model) && s.rigBytes > 0 && s.poseScratchBytes == workspace.bytes() &&
               counters(s) == counters(r.stats()),
           "Pose work or retained scratch bytes were misreported");
    draw(r, scene);
    const auto cached = recorded(r, 2);
    expect(!cached.stats.posesEvaluated && !cached.stats.animatedBytes &&
               cached.stats.poseScratchBytes == s.poseScratchBytes,
           "Cached pose changed the measured work or lost retained capacity");
    r.clearAssets();
    preserved(cached, recorded(r, 2));
    expect(counters(r.stats()) == counters(cached.stats), "Cache clearing modified the last draw's stats");
    draw(r, one);
    const auto clean = recorded(r, 3);
    expect(!clean.stats.poseScratchBytes && !clean.stats.rigBytes && clean.stats.assetLoads == 1,
           "Asset clearing retained the rig or pose workspace");
    preserved(posed, recorded(r, 3, 1));
    std::cout << "Skinned triangle scratch bytes " << s.poseScratchBytes << " -> "
              << clean.stats.poseScratchBytes << '\n';
}

// Check allocation support without issuing timestamps. The renderer may fall
// back to a smaller pool on limited devices. Release this probe before testing.
int queryCapacity(ID3D11Device* device) {
    std::vector<ComPtr<ID3D11Query>> probes;
    probes.reserve(3 * profileCapacity);
    for (int i = 0; i < profileCapacity; ++i) {
        for (auto kind : {D3D11_QUERY_TIMESTAMP_DISJOINT, D3D11_QUERY_TIMESTAMP, D3D11_QUERY_TIMESTAMP}) {
            const D3D11_QUERY_DESC desc{kind, 0};
            if (FAILED(device->CreateQuery(&desc, probes.emplace_back().GetAddressOf())))
                return i;
        }
    }
    return profileCapacity;
}

void queues(d3d::RenderDevice& gpu, const Scene& one, const Scene& many) {
    auto& r = gpu.renderer;
    r.setProfiling(false);
    for (int bad : {-1, 0, profileCapacity + 1}) {
        bool rejected = false;
        try {
            r.setProfiling(true, bad);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        expect(rejected && !r.profiling() && r.profile().empty(), "Invalid query depth started a session");
    }
    const int supported = queryCapacity(gpu.device.Get());
    std::cout << "Independent query allocation probe: " << supported << " intervals\n";
    for (int depth : {1, profileCapacity}) {
        r.setProfiling(true, depth);
        expect(r.profiling() && r.profile().empty(), "Unexpected rows at queue creation");
        draw(r, one);
        const auto first = recorded(r, 1);
        expect(first.gpu != GpuTiming::Busy, "Fresh session started with a full queue");
        // Neither a repeat nor a different reservation may resize an active session.
        r.setProfiling(true, depth);
        r.setProfiling(true, depth == 1 ? profileCapacity : 1);
        preserved(first, recorded(r, 1));
        const int count = depth == 1 ? 32 : profileCapacity;
        for (int i = 1; i < count; ++i)
            draw(r, (i % 2) ? many : one);
        const auto rows = r.profile();
        expect(rows.size() == size_t(count), "Session restart or dropped CPU rows during burst");
        const std::vector<FrameTiming> submitted(rows.begin(), rows.end());
        preserved(first, submitted.front());
        GpuCounts before, after;
        for (size_t i = 0; i < submitted.size(); ++i) {
            const auto& t = submitted[i];
            expect(t.serial == i + 1, "GPU pressure broke submission order");
            workload(t.stats, i % 2 != 0);
            before.observe(t);
            if (i < size_t(std::min(depth, supported)))
                expect(t.gpu != GpuTiming::Busy, "Dropped a sample within the reserved queue depth");
        }
        std::cout << "Queue depth " << depth << ", " << count << " draws\n";
        before.report("Submitted");
        expect(before.pending <= depth, "More outstanding queries than reserved slots");
        expect(r.pixels().size() == width * height * 4, "Queue test lost the rendered frame");
        const auto drained = r.profile();
        expect(drained.size() == submitted.size(), "Readback changed the number of timed draws");
        for (size_t i = 0; i < drained.size(); ++i) {
            preserved(submitted[i], drained[i]);
            after.observe(drained[i]);
        }
        after.report("After readback");
        expect(after.pending <= before.pending && after.busy == before.busy,
               "Readback requeued a terminal sample");
        r.setProfiling(false);
        expect(r.profile().empty(), "Queue teardown retained previous samples");
    }
}

void rollover(Renderer& r, const Scene& one, const Scene& many) {
    begin(r);
    constexpr size_t total = profileCapacity + 31;
    const auto crowded = [](size_t serial) { return serial % 7 < 3; };
    std::vector<double> elapsed;
    elapsed.reserve(total);
    std::vector<FrameTiming> before;
    for (size_t serial = 1; serial <= total; ++serial) {
        const auto start = Clock::now();
        draw(r, crowded(serial) ? many : one);
        elapsed.push_back(Milliseconds(Clock::now() - start).count());
        if (serial != profileCapacity - 1 && serial != profileCapacity && serial != profileCapacity + 1 &&
            serial != total)
            continue;
        const auto rows = r.profile();
        const auto count = std::min(serial, size_t(profileCapacity));
        expect(rows.size() == count, "History capacity or wrap boundary is wrong");
        for (size_t i = 0; i < count; ++i) {
            const auto expected = serial - count + i + 1;
            expect(rows[i].serial == expected, "Noncontiguous or unordered rolling history");
            workload(rows[i].stats, crowded(expected));
            if (!before.empty() && expected >= before.front().serial && expected <= before.back().serial)
                preserved(before[expected - before.front().serial], rows[i]);
        }
        before.assign(rows.begin(), rows.end());
    }
    GpuCounts submitted, polled;
    for (const auto& t : before)
        submitted.observe(t);
    submitted.report("Submitted");
    expect(submitted.pending <= 16, "Default profiling exceeded its 16-query reservation");
    // One readback, as in CLI profiling. Never wait in a loop for optional timestamps.
    expect(r.pixels().size() == width * height * 4, "Failed to read back the final frame");
    const auto rows = r.profile();
    expect(rows.size() == before.size(), "Readback mutated the rolling history");
    double cpu = 0, prepare = 0, wall = 0;
    bool comparable = false;
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& t = rows[i];
        preserved(before[i], t);
        polled.observe(t);
        cpu += t.cpuMs;
        prepare += t.prepareMs;
        wall += elapsed[t.serial - 1];
        // At least one draw should agree in order of magnitude. This catches
        // seconds reported as milliseconds while allowing arbitrary scheduler stalls.
        comparable |= t.cpuMs > 0 && 10 * t.cpuMs >= elapsed[t.serial - 1];
    }
    polled.report("After readback");
    std::cout << rows.size() << " retained draws, CPU " << cpu << " ms, prepare " << prepare
              << " ms, outer clock " << wall << " ms\n";
    expect(comparable && prepare > 0 && cpu <= wall + .01, "Missing or implausible CPU timing units");
    begin(r);
    draw(r, one);
    workload(recorded(r, 1).stats, false);
    r.setProfiling(false);
    expect(!r.profiling() && r.profile().empty(), "Final session retained old queries or rows");
}
} // namespace

int main(int argc, char** argv) {
    const std::string_view option = argc == 2 ? argv[1] : "";
    if (argc > 2 || (argc == 2 && option != "--warp" && option != "--hardware")) {
        std::cerr << "Usage: test-qa-profiler [--warp|--hardware]\n";
        return 2;
    }
    const bool software = option != "--hardware";
#ifdef _WIN32
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 2;
#endif
    int status = 0;
    try {
#ifdef __linux__
        qa::VideoSession video(software);
#endif
        d3d::RenderDevice gpu(software);
        expect(gpu.software == software && !gpu.adapter.empty(), "Requested renderer unavailable");
        std::cout << "Frame timing QA on " << gpu.adapter << '\n';
        const auto one = boxes(false), many = boxes(true);
        lifecycle(gpu.renderer, one, many);
        poseMemory(gpu.renderer, one);
        queues(gpu, one, many);
        rollover(gpu.renderer, one, many);
        std::cout << rigchecks::checks << " profiler checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << "After " << rigchecks::checks << " profiler checks, " << e.what() << '\n';
        status = 1;
    }
#ifdef _WIN32
    CoUninitialize();
#endif
    return status;
}
