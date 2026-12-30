#include "engine/responses.hpp"
#include "engine/runtime.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {
using namespace meridian;
using enum ResponseKind;
constexpr uint32_t highId = 0x7fffffffu;
int checks = 0;
void check(bool pass, const char* message) {
    ++checks;
    if (!pass)
        throw std::runtime_error(message);
}
void reject(auto&& call, const char* message) {
    try {
        call();
    } catch (const std::runtime_error&) {
        ++checks;
        return;
    }
    throw std::runtime_error(message);
}

Scene fixture() {
    Scene s;
    s.physics.gravity = {};
    s.physics.damping = 0;
    s.physics.hz = 16;
    s.actions = {{highId, "Axis", {}}, {7, "Other", {}}};
    auto& e = s.entities.emplace_back();
    e.id = 1;
    e.body = Body::Dynamic;
    e.responses = {
        {highId, Accelerate, {16, 0, 0}}, {highId, OnPress, {0, 2, 0}}, {highId, OnRelease, {0, 0, -3}}};
    return s;
}

void edgeTiming() {
    auto s = fixture();
    Runtime r;
    const auto& e = s.entities.front();
    r.input.set("Axis", true);
    check(!r.advance(s, 1. / 64) && e.velocity == Vec3{}, "partial tick consumed an edge");
    r.input.set("Axis", false);
    check(r.advance(s, 3. / 64) == 1 && e.velocity == Vec3{0, 2, -3}, "quick tap lost an edge");
    check(e.position == Vec3{0, .125f, -.1875f}, "response applied after motion");
    r.input.set("Axis", true);
    r.input.set("Axis", true);
    check(r.advance(s, 3. / 16) == 3 && e.velocity == Vec3{3, 4, -3}, "press repeated in catch-up");
    r.input.releaseAll();
    r.step(s);
    r.step(s);
    check(e.velocity == Vec3{3, 4, -6}, "release repeated or missed");
    r.input.set("Axis", true);
    r.input.set("Axis", false);
    r.input.set("Axis", true);
    r.step(s);
    check(e.velocity == Vec3{4, 6, -9}, "multiple transitions did not coalesce");
    r.reset();
    r.step(s);
    check(e.velocity == Vec3{4, 6, -9}, "reset generated a release");
}

void callbackEdits() {
    auto s = fixture();
    s.physics.hz = 8;
    Runtime r;
    r.input.set("Current", true);
    r.beforeStep = [&](Scene& scene, const Tick& tick) {
        if (tick.index)
            return;
        auto replacement = fixture();
        replacement.actions = {{17, "Current", {}}};
        replacement.entities[0].responses = {{17, Accelerate, {16, 0, 0}}, {17, OnRelease, {-1, 0, 0}}};
        replacement.physics.gravity.x = 8;
        scene = std::move(replacement);
        r.input.set("Current", false); // Queued for the next snapshot.
    };
    r.step(s);
    const auto& e = s.entities.front();
    check(e.velocity.x == 3 && e.position.x == .375f, "stale graph, input or tick duration");
    r.step(s);
    check(e.velocity.x == 2.5f && e.position.x == .53125f, "queued release or rate change missed");
}

void integration() {
    for (int hz : {8, 16, 64, 256}) {
        auto s = fixture();
        s.physics.hz = hz;
        auto& e = s.entities.front();
        e.size = {32, 32, 32}; // One collision increment per tick.
        e.locked = true;
        Runtime r;
        r.input.set("Axis", true);
        for (int i = 0; i < 4; ++i)
            r.advance(s, .25);
        // Semi-implicit Euler under constant acceleration, v(k) = a k / hz.
        check(e.velocity == Vec3{16, 2, 0} && e.position == Vec3{8 + 8.f / float(hz), 2, 0},
              "acceleration or press scaled incorrectly with the tick rate");
    }

    auto s = fixture();
    auto& f = s.fields.emplace_back();
    f.id = 1;
    f.kind = FieldKind::Vortex;
    f.strength = 0;
    f.response = 16;
    Runtime r;
    r.input.set("Axis", true);
    r.step(s);
    // At the field center a zero-speed drive relaxes velocity toward rest.
    const auto v = s.entities[0].velocity;
    check(std::abs(v.x - std::exp(-1.)) < 1e-6 && std::abs(v.y - 2 * std::exp(-1.)) < 1e-6,
          "field did not observe the current tick's action response");
}

void eligibility() {
    ActionInput input;
    input.set("Axis", true);
    for (auto dimension : {Dimension::Flat, Dimension::Layered, Dimension::Space}) {
        auto s = fixture();
        s.dimension = dimension;
        auto& e = s.entities.front();
        e.mass = 13;
        e.rotation.z = 90;
        e.rotateBody = true;
        e.angularVelocity = {0, 0, 30};
        e.responses = {{highId, Accelerate, {16, 8, -24}}, {highId, OnPress, {3, -1, 4}}};
        for (auto body : {Body::None, Body::Static, Body::Kinematic, Body::Dynamic})
            for (unsigned flags = 0; flags < 8; ++flags) {
                e.enabled = (flags & 1) != 0;
                e.locked = (flags & 2) != 0;
                e.sensor = (flags & 4) != 0;
                e.body = body;
                e.velocity = {0, -0.f, 7};
                const bool active = e.enabled && body == Body::Dynamic;
                applyResponses(s, {0, .125, 0, input});
                check(e.velocity.x == (active ? 5 : 0) && std::signbit(e.velocity.y) &&
                          e.velocity.z == (active && dimension == Dimension::Space ? 8 : 7),
                      "wrong dimensions, body, mass, sensor, lock or signed zero");
                check(e.position == Vec3{} && e.angularVelocity == Vec3{0, 0, 30},
                      "response changed pose or angular velocity");
            }
    }
}

void accumulation() {
    auto s = fixture();
    s.actions.push_back({29, "Fine", {}});
    auto& e = s.entities[0];
    e.responses = {{highId, OnPress, {10000, 10000, -10000}},
                   {29, OnPress, {.0001f, -10000, 10000}},
                   {7, OnPress, {-10000, 10000, -10000}}};
    ActionInput input;
    for (const auto& a : s.actions)
        input.set(a.name, true);
    for (int pass = 0; pass < 2; ++pass) {
        e.velocity = {0, 995000, -995000};
        applyResponses(s, {0, .125, 0, input});
        check(e.velocity == Vec3{.0001f, 1e6f, -1e6f}, "rounded or clamped before summation");
        std::reverse(e.responses.begin(), e.responses.end());
        std::reverse(s.actions.begin(), s.actions.end());
    }
    e.responses = {{highId, OnPress, {1, 0, 0}}, {7, OnPress, {-1, 0, 0}}};
    e.velocity = {1000100, -1000100, -0.f};
    applyResponses(s, {0, .125, 0, input});
    check(e.velocity.x == 1000100 && e.velocity.y == -1000100 && std::signbit(e.velocity.z),
          "no-op clamped an unrelated simulated velocity");
}

void validation() {
    ActionInput input;
    input.set("Axis", true);
    const Tick tick{0, .125, 0, input};
    auto malformed = [&](auto edit) {
        auto s = fixture();
        s.dimension = Dimension::Layered;
        auto& last = s.entities.emplace_back();
        last.id = 2;
        last.enabled = false;
        last.body = Body::Static;
        last.responses = {{7, OnPress, {10000, -10000, 0}}};
        edit(last.responses);
        reject([&] { validateResponses(s); }, "invalid dormant response accepted");
        reject([&] { applyResponses(s, tick); }, "bad batch reached simulation");
        check(s.entities.front().velocity == Vec3{}, "partially applied malformed batch");
    };
    malformed([](auto& r) { r.front().action = 0; });
    malformed([](auto& r) { r.front().action = 8; });
    malformed([](auto& r) { r.front().kind = ResponseKind(-1); });
    malformed([](auto& r) { r.front().vector.z = std::numeric_limits<float>::quiet_NaN(); });
    malformed([](auto& r) { r.front().vector.x = std::numeric_limits<float>::infinity(); });
    malformed([](auto& r) { r.front().vector.y = std::nextafter(-10000.f, -10001.f); });
    malformed([](auto& r) { r.push_back({7, OnPress, {1, 2, 3}}); });
    auto s = fixture();
    for (double bad : {0., -.1, 1.01, std::numeric_limits<double>::quiet_NaN()})
        reject([&] { applyResponses(s, {0, bad, 0, input}); }, "bad tick duration");
    s.dimension = Dimension(-1);
    reject([&] { applyResponses(s, tick); }, "bad response dimension");
    s.dimension = Dimension::Space;
    auto last = s.entities.front();
    last.velocity.z = std::numeric_limits<float>::quiet_NaN();
    last.id = 2;
    s.entities.push_back(last);
    reject([&] { applyResponses(s, tick); }, "non-finite target velocity");
    check(s.entities.front().velocity == Vec3{}, "bad target caused a partial write");
    s.actions.clear();
    reject([&] { validateResponses(s); }, "orphaned response");
}

void limits() {
    Scene s;
    Entity e;
    for (uint32_t id = 1; id <= 33; ++id) {
        s.actions.push_back({id, std::to_string(id), {}});
        e.responses.push_back({id, Accelerate, {10000, -10000, 0}});
    }
    e.id = 1;
    s.entities.push_back(e);
    reject([&] { validateResponses(s); }, "33 responses on one entity");
    e.responses.pop_back();
    s.entities.assign(2048, e);
    for (std::size_t i = 0; i < s.entities.size(); ++i)
        s.entities[i].id = uint32_t(i + 1);
    validateResponses(s); // 2,048 × 32 = 65,536, including dormant records.
    e.id = 2049;
    e.responses.resize(1);
    s.entities.push_back(e);
    reject([&] { validateResponses(s); }, "65537 responses in one scene");
}

// Optional CPU timing. No allocation or scene setup inside the timed loop.
void benchmark(std::size_t count, uint32_t perBody, bool held) {
    Scene s;
    Entity e;
    e.body = Body::Dynamic;
    ActionInput input;
    for (uint32_t id = 1; id <= perBody; ++id) {
        const auto name = std::to_string(id);
        s.actions.push_back({id, name, {}});
        e.responses.push_back({id, Accelerate, {1, 0, 0}});
        input.set(name, held);
    }
    s.entities.assign(count, e);
    for (std::size_t i = 0; i < count; ++i)
        s.entities[i].id = uint32_t(i + 1);
    const Tick tick{0, 1. / 128, 0, input};
    applyResponses(s, tick);
    const auto batch = held && perBody ? std::max<std::size_t>(4, 65536 / (count * perBody)) : 20000;
    std::array<double, 7> ns{};
    for (auto& sample : ns) {
        const auto start = std::chrono::steady_clock::now();
        for (std::size_t i = 0; i < batch; ++i)
            applyResponses(s, tick);
        const auto elapsed = std::chrono::steady_clock::now() - start;
        sample = std::chrono::duration<double, std::nano>(elapsed).count() / double(batch);
    }
    std::sort(ns.begin(), ns.end());
    const auto expected = held ? double(1 + ns.size() * batch) * perBody / 128. : 0.;
    check(s.entities.front().velocity.x == expected && s.entities.back().velocity.x == expected,
          "benchmark response checksum");
    std::cout << count << " bodies, " << perBody << " responses each, " << (held ? "held" : "idle")
              << ", median " << ns[ns.size() / 2] << " ns per call\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        edgeTiming();
        callbackEdits();
        integration();
        eligibility();
        accumulation();
        validation();
        limits();
        if (argc == 2 && std::string_view(argv[1]) == "--bench") {
            for (auto n : {1u, 8192u}) {
                benchmark(n, 0, false);
                benchmark(n, 1, false);
                benchmark(n, 1, true);
            }
            benchmark(2048, 32, true);
        }
        std::cout << checks << " response checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Response test failed. " << e.what() << '\n';
        return 1;
    }
}
