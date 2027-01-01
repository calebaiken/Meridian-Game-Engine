// Optional, single-threaded comparison. Compile this same source against each
// engine revision. No renderer, Runtime, scene I/O or benchmark framework.
#include "engine/physics.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <new>
#include <stdexcept>

namespace {
struct Requests {
    std::size_t calls = 0, bytes = 0, largest = 0;
};
thread_local Requests requests;
} // namespace

// Count ordinary C++ allocation requests. Bytes are cumulative requested
// payloads, not allocator metadata, peak resident memory or process size.
void* operator new(std::size_t bytes) {
    if (auto* p = std::malloc(bytes ? bytes : 1)) {
        ++requests.calls;
        requests.bytes += bytes;
        requests.largest = std::max(requests.largest, bytes);
        return p;
    }
    throw std::bad_alloc();
}
void* operator new[](std::size_t bytes) {
    return ::operator new(bytes);
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete[](void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}

namespace {
using namespace meridian;
Entity& append(Scene& s, Body kind, float x, float y, bool rigid = false) {
    auto& e = s.entities.emplace_back();
    e.id = uint32_t(s.entities.size());
    e.body = kind;
    e.rotateBody = rigid;
    e.position = {x, y, 0};
    e.restitution = 0;
    return e;
}

Scene visuals(bool moving) {
    Scene s;
    s.entities.reserve(32768);
    for (int i = 0; i < 32768; ++i)
        append(s, moving && i % 4096 == 0 ? Body::Dynamic : Body::None, float(i), 0);
    s.physics.gravity = {};
    return s;
}
Scene tiles(bool rigid, bool moving) {
    Scene s;
    for (int i = 0; i < 4096; ++i) {
        append(s, Body::Static, 2.f * i, -.5f, rigid);
        if (moving && i % 128 == 0)
            append(s, Body::Dynamic, 2.f * i, .5f, rigid);
    }
    return s;
}
Scene stacks(bool rigid, bool fast) {
    Scene s;
    s.physics.damping = 0;
    for (int i = 0; i < 8; ++i) {
        append(s, Body::Static, 3.f * i, -.5f, rigid);
        for (int j = 0; j < 8; ++j)
            append(s, Body::Dynamic, 3.f * i, .5f + j, rigid);
    }
    // This distant moving body requests 16 increments without touching a stack.
    if (fast)
        append(s, Body::Kinematic, 30, 30).velocity.y = 837;
    return s;
}

// A quick cross-run check on stored poses and ordered contact values.
// Separate mechanics tests compare individual values and transient histories.
uint64_t signature(const Scene& scene, const Physics& solver) {
    uint64_t result = 0;
    const auto add = [&](uint32_t word) { result = (result ^ word) * 1099511628211ull; };
    const auto scalar = [&](float value) { add(std::bit_cast<uint32_t>(value)); };
    const auto vector = [&](Vec3 v) {
        scalar(v.x);
        scalar(v.y);
        scalar(v.z);
    };
    for (const auto& e : scene.entities) {
        add(e.id);
        vector(e.position);
        vector(e.rotation);
        vector(e.velocity);
        vector(e.angularVelocity);
    }
    for (const auto& c : solver.contacts) {
        add(c.a);
        add(c.b);
        vector(c.normal);
        scalar(c.depth);
        vector(c.point);
        add(c.pointCount);
        scalar(c.normalImpulse);
        add(c.sensor);
    }
    return result;
}

void run(const char* name, Scene s, std::size_t contacts, uint32_t steps = 1) {
    using Clock = std::chrono::steady_clock;
    Physics p;
    std::array<double, 512> elapsed{};
    requests = {};
    p.step(s);
    const auto first = requests;
    for (int i = 1; i < 64; ++i)
        p.step(s);
    requests = {};
    for (auto& us : elapsed) {
        const auto begin = Clock::now();
        p.step(s);
        us = std::chrono::duration<double, std::micro>(Clock::now() - begin).count();
        if (p.contacts.size() != contacts || p.stats.substeps != steps || p.stats.substepLimit)
            throw std::runtime_error(name);
    }
    const auto warm = requests;
    std::sort(elapsed.begin(), elapsed.end());
    std::cout << name << ',' << first.calls << ',' << first.bytes << ',' << first.largest << ',' << warm.calls
              << ',' << warm.bytes << ',' << (elapsed[255] + elapsed[256]) / 2 << ',' << elapsed[486] << ','
              << signature(s, p) << '\n';
}
} // namespace

int main() {
    try {
        std::cout << std::fixed << std::setprecision(3)
                  << "workload,first_calls,first_bytes,first_largest,warm_calls,warm_bytes,median_us,p95_us,"
                     "signature\n";
        run("visual_only", visuals(false), 0);
        run("visual_eight_bodies", visuals(true), 0);
        run("static_tiles", tiles(false, false), 0);
        run("static_oriented", tiles(true, false), 0);
        run("mixed_tiles", tiles(false, true), 32);
        run("mixed_oriented", tiles(true, true), 32);
        run("locked_stack", stacks(false, false), 64);
        run("locked_stack_16", stacks(false, true), 64, 16);
        run("rigid_stack", stacks(true, false), 64);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Unexpected physics workload outcome in " << e.what() << '\n';
        return 1;
    }
}
