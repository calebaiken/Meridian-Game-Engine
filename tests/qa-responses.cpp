// Independent action-response checks. No devices, assets, UI or event pumps.
#include "engine/runtime.hpp"
#include "engine/input_map.hpp"
#include "engine/responses.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
thread_local std::size_t allocations = 0;
}
void* operator new(std::size_t n) {
    ++allocations;
    if (void* p = std::malloc(n ? n : 1))
        return p;
    throw std::bad_alloc{};
}
void* operator new[](std::size_t n) {
    return ::operator new(n);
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
using enum ResponseKind;
constexpr uint32_t drive = 0x7fffffffu, brake = 4, trim = 23;
int checks = 0, failures = 0;
std::string context;

void check(bool ok, std::string_view what) {
    ++checks;
    if (!ok) {
        ++failures;
        std::cerr << "FAIL " << context << " " << what << '\n';
    }
}
template <class Error = std::runtime_error, class F> void rejects(F call, std::string_view what) {
    try {
        call();
        check(false, what);
    } catch (const Error&) {
        check(true, what);
    }
}

Scene fixture(Dimension mode = Dimension::Space) {
    Scene s;
    s.dimension = mode;
    s.physics.gravity = {};
    s.physics.damping = 0;
    s.physics.hz = 8;
    s.actions = {{trim, "Trim", {}}, {drive, "Drive", {}}, {brake, "Brake", {}}};
    Entity e;
    e.id = 1;
    e.body = Body::Dynamic;
    e.mask = 0;
    e.size = {8, 8, 8};
    e.responses = {
        {drive, Accelerate, {8, -4, 16}}, {drive, OnPress, {2, 1, 3}}, {drive, OnRelease, {-1, 1, -2}}};
    s.entities.push_back(e);
    return s;
}

void edges(Dimension mode, bool continuous) {
    context = "edge trace " + std::to_string(int(mode)) + (continuous ? " continuous" : " discrete");
    auto s = fixture(mode);
    s.physics.continuous = continuous;
    const bool space = mode == Dimension::Space;
    auto& e = s.entities.front();
    if (!space) {
        e.position.z = 7;
        e.velocity.z = -13;
    }
    validate(s);
    Runtime r;
    std::vector<Vec3> velocities, positions;
    r.afterStep = [&](Scene& scene, const Tick&) {
        velocities.push_back(scene.entities[0].velocity);
        positions.push_back(scene.entities[0].position);
    };
    r.input.set("Drive", true);
    r.input.set("Drive", true);
    check(r.advance(s, .0625) == 0 && e.velocity.x == 0, "pending press does not move a partial tick");
    check(r.advance(s, .1875) == 2, "catch-up contains two ticks");
    r.input.releaseAll();
    r.step(s);
    for (int i = 0; i < 3; ++i) {
        r.input.set("Drive", true);
        r.input.set("Drive", false);
    }
    r.step(s);
    r.input.set("Drive", true);
    r.input.set("Drive", false);
    r.input.set("Drive", true);
    r.step(s);
    // Press plus hold, hold alone, release, coalesced tap, both edges ending held.
    constexpr std::array speed{Vec3{3, .5f, 5}, Vec3{4, 0, 7}, Vec3{3, 1, 5}, Vec3{4, 3, 6},
                               Vec3{6, 4.5f, 9}};
    constexpr std::array pose{Vec3{.375f, .0625f, .625f}, Vec3{.875f, .0625f, 1.5f},
                              Vec3{1.25f, .1875f, 2.125f}, Vec3{1.75f, .5625f, 2.875f},
                              Vec3{2.5f, 1.125f, 4}};
    check(velocities.size() == speed.size() && positions.size() == pose.size(), "one trace row per tick");
    for (std::size_t i = 0; i < speed.size(); ++i) {
        auto v = speed[i], p = pose[i];
        if (!space) {
            p.z = 7;
            v.z = -13;
        }
        check(velocities.at(i) == v, "exact edge velocity and locked depth velocity");
        check(positions.at(i) == p, "post-response drift and visual depth");
    }
    const auto beforeReset = e.velocity;
    r.reset();
    r.step(s);
    check(e.velocity == beforeReset, "reset removes held state without synthesizing a release");
}

void rates() {
    context = "one-second hold";
    for (int hz : {8, 32, 128}) {
        auto s = fixture();
        s.physics.hz = hz;
        s.physics.continuous = true;
        Runtime r;
        r.input.set("Drive", true);
        for (int i = 0; i < 4; ++i)
            r.advance(s, .25);
        const auto& e = s.entities[0];
        check(r.ticks() == uint64_t(hz) && r.time() == 1, "fixed-rate tick total");
        check(e.velocity == Vec3{10, -3, 19}, "one press and exactly one second of acceleration");
        // v_n = 2 + 8 n/hz, accumulated using the end-of-tick velocity.
        check(e.position.x == 6 + 4. / hz, "analytical drift at the selected rate");
        std::cout << hz << " Hz hold, final X velocity " << e.velocity.x << " m/s and X position "
                  << e.position.x << " m\n";
    }
}

void bindingBridge() {
    context = "shared and alternative bindings";
    auto s = fixture();
    s.actions[1].bindings = {"Up", "W"};
    s.actions[2].bindings = {"W"};
    auto& e = s.entities.front();
    e.responses = {{drive, Accelerate, {8, 0, 0}},
                   {drive, OnPress, {3, 0, 0}},
                   {drive, OnRelease, {-7, 0, 0}},
                   {brake, OnPress, {0, 4, 0}},
                   {brake, OnRelease, {0, -4, 0}}};
    validate(s);
    Runtime r;
    InputMap keys;
    keys.configure(s.actions);
    keys.set(r.input, "W", true);
    r.step(s);
    check(e.velocity == Vec3{4, 4, 0}, "one binding feeds both responses");
    keys.set(r.input, "Up", true);
    keys.set(r.input, "W", false);
    r.step(s);
    check(e.velocity == Vec3{5, 0, 0}, "alternative hold prevents a second press or early release");
    keys.set(r.input, "Up", false);
    r.step(s);
    check(e.velocity == Vec3{-2, 0, 0} && e.position == Vec3{.875f, .5f, 0},
          "last alternative releases only its own action");
    keys.set(r.input, "W", true);
    r.step(s);
    keys.reset(r.input);
    r.step(s);
    check(e.velocity == Vec3{2, 4, 0}, "silent map reset clears holds without release impulses");
}

void targets(Dimension mode) {
    context = "eligibility " + std::to_string(int(mode));
    auto s = fixture(mode);
    const auto seed = s.entities.front();
    for (uint32_t id = 2; id <= 8; ++id) {
        auto& e = s.entities.emplace_back(seed);
        e.id = id;
        e.locked = id == 2;
        e.sensor = id == 3;
        e.rotateBody = id == 4;
        e.rotation.z = id == 4 ? 90.f : 0.f;
        e.mass = id == 4 ? 1000.f : .25f;
        e.enabled = id != 5;
        e.body = id == 6 ? Body::Static : id == 7 ? Body::Kinematic : id == 8 ? Body::None : Body::Dynamic;
        e.angularVelocity = {3, 4, 5};
    }
    validate(s);
    ActionInput input;
    input.set("drive", true);
    applyResponses(s, Tick{0, .25, 0, input});
    check(
        std::all_of(s.entities.begin(), s.entities.end(), [](const auto& e) { return e.velocity == Vec3{}; }),
        "case-sensitive script input");
    s.actions[1].name = "Renamed";
    std::rotate(s.actions.begin(), s.actions.begin() + 1, s.actions.end());
    input.set("Drive", true);
    applyResponses(s, Tick{1, .25, .25, input});
    check(s.entities[0].velocity == Vec3{}, "old name does not trigger a renamed action");
    input.set("Renamed", true);
    const auto original = s;
    applyResponses(s, Tick{2, .25, .5, input});
    const Vec3 active{4, 0, mode == Dimension::Space ? 7.f : 0.f};
    for (std::size_t i = 0; i < s.entities.size(); ++i) {
        const auto& e = s.entities[i];
        check(e.velocity == (e.id <= 4 ? active : Vec3{}), "eligible dynamic targets only");
        check(e.position == original.entities[i].position &&
                  e.angularVelocity == original.entities[i].angularVelocity,
              "no direct translation or torque");
    }
}

void callbackEdits() {
    context = "before-step editing";
    auto s = fixture();
    Runtime r;
    r.input.set("Drive", true);
    r.beforeStep = [&](Scene& scene, const Tick& tick) {
        if (tick.index)
            return;
        auto& e = scene.entities.front();
        e.responses = {{drive, Accelerate, {16, 0, 0}},
                       {drive, OnPress, {1, 0, 0}},
                       {drive, OnRelease, {-4, 0, 0}},
                       {brake, OnPress, {2, 0, 0}},
                       {brake, Accelerate, {0, 16, 0}}};
        e.velocity.x = 3;
        scene.physics.hz = 16;
        r.input.set("Drive", false);
        r.input.set("Brake", true);
    };
    r.step(s);
    const auto& e = s.entities.front();
    check(e.velocity == Vec3{6, 0, 0} && e.position == Vec3{.75f, 0, 0},
          "new response list and velocity use old input and tick duration");
    r.step(s);
    check(e.velocity == Vec3{4, 1, 0} && e.position == Vec3{1, .0625f, 0},
          "queued release, new press and requested rate apply on next tick");
    r.step(s);
    check(e.velocity == Vec3{4, 2, 0} && r.time() == .25, "only acceleration repeats");
}

void integrationOrder() {
    context = "field, gravity and damping order";
    auto s = fixture();
    s.physics.hz = 4;
    s.physics.gravity.x = 2;
    s.physics.damping = 1;
    s.entities[0].responses = {{drive, OnPress, {6, 0, 0}}};
    ForceField drag;
    drag.id = 3;
    drag.kind = FieldKind::Vortex;
    drag.strength = 0;
    drag.response = 2;
    s.fields = {drag};
    validate(s);
    Runtime r;
    r.input.set("Drive", true);
    r.beforeStep = [](Scene& scene, const Tick&) { scene.entities.front().velocity.x = 2; };
    r.step(s);
    const double expected = (8 * std::exp(-.5) + .5) * std::exp(-.25);
    const auto& e = s.entities[0];
    check(std::abs(e.velocity.x - expected) < 1e-6 && std::abs(e.position.x - expected / 4) < 4e-7 &&
              r.physicsTotals().fieldContributions == 1,
          "response feeds field before ordinary gravity, damping and drift");
    std::cout << "Post-field X velocity " << e.velocity.x << " m/s\n";
}

void accumulation() {
    context = "simultaneous response limits";
    auto s = fixture();
    auto& e = s.entities[0];
    ActionInput input;
    for (const auto& a : s.actions)
        input.set(a.name, true);
    const Tick tick{0, .25, 0, input};
    // Capping immediately after the first contribution would destroy the
    // large opposing pair. A float accumulator would lose the tiny Z term.
    e.responses = {{drive, OnPress, {10000, -10000, 10000}},
                   {brake, OnPress, {.5f, -.5f, 1.f / 4096}},
                   {trim, OnPress, {-10000, 10000, -10000}}};
    auto index = std::array{0, 1, 2};
    const auto responses = e.responses;
    do {
        e.velocity = {999999.25f, -999999.25f, 0};
        for (int i = 0; i < 3; ++i)
            e.responses[i] = responses[index[i]];
        applyResponses(s, tick);
        check(e.velocity == Vec3{999999.75f, -999999.75f, 1.f / 4096}, "sum in double before clamping");
    } while (std::next_permutation(index.begin(), index.end()));
    e.velocity = {999999, -999999, -0.f};
    e.responses = {{drive, OnPress, {10000, -10000, 5}}, {trim, Accelerate, {0, 0, -20}}};
    applyResponses(s, tick);
    check(e.velocity.x == 1e6f && e.velocity.y == -1e6f, "component bounds in both directions");
    check(e.velocity.z == 0 && std::signbit(e.velocity.z), "exact cancellation retains signed zero");

    // 0.3f exceeds 3/10 by 1/83886080. Rounding the tick duration or
    // acceleration term to float early gives a different answer.
    e.velocity = {};
    e.responses = {{drive, OnPress, {-.3f, 0, 0}}, {drive, Accelerate, {3, 0, 0}}};
    applyResponses(s, Tick{0, .1, 0, input});
    check(e.velocity.x == float(-1. / 83886080), "retain double tick precision to the final addition");
}

enum class Fault { Field, Target, Response };

void failedPreflight(Fault fault) {
    context = fault == Fault::Field    ? "invalid field"
              : fault == Fault::Target ? "invalid field target"
                                       : "invalid response";
    auto s = fixture();
    s.entities[0].mask = 1;
    s.entities[0].responses = {{drive, Accelerate, {8, 0, 0}}};
    Entity sensor;
    sensor.id = 2;
    sensor.sensor = true;
    sensor.body = Body::Static;
    sensor.size = {20, 20, 20};
    s.entities.push_back(sensor);
    Entity other;
    other.id = 3;
    other.body = Body::Dynamic;
    other.mask = 0;
    other.position.x = 2;
    s.entities.push_back(other);
    ForceField f;
    f.id = 5;
    f.kind = FieldKind::Directional;
    f.direction = {0, 1, 0};
    f.strength = 4;
    f.enabled = false;
    s.fields.push_back(f);
    validate(s);
    Runtime r;
    std::vector<ContactPhase> events;
    r.onContact = [&](Scene&, const ContactEvent& event) { events.push_back(event.phase); };
    r.step(s);
    r.input.set("Drive", true);
    r.beforeStep = [&](Scene& edited, const Tick&) {
        edited.entities.front().name = "Edited";
        edited.fields[0].enabled = true;
        if (fault == Fault::Field)
            edited.fields[0].radius = 0;
        else if (fault == Fault::Target)
            edited.entities.back().position.x = std::numeric_limits<float>::quiet_NaN();
        else
            edited.entities[1].responses.push_back({42, OnRelease, {1, 0, 0}});
    };
    if (fault != Fault::Response)
        rejects<std::invalid_argument>([&] { r.step(s); }, "field preflight rejects malformed data");
    else
        rejects([&] { r.step(s); }, "dormant bad reference blocks active response batch");
    const auto& e = s.entities.front();
    check(e.name == "Edited" && e.velocity == Vec3{} && e.position == Vec3{},
          "host edit retained, neither action nor field impulse applied");
    check(r.ticks() == 1 && r.time() == .125 && r.physics.time() == .125 && r.sensorCount() == 1 &&
              !r.physicsTotals().fieldContributions && events == std::vector{ContactPhase::Enter},
          "failed preflight preserves last tick and contact history");
    r.beforeStep = {};
    s.entities[1].responses.clear();
    s.entities.back().position.x = 2;
    s.fields[0].radius = 10;
    r.step(s);
    check(e.velocity == Vec3{1, .5f, 0} && e.position == Vec3{.125f, .0625f, 0} &&
              events == std::vector{ContactPhase::Enter, ContactPhase::Stay},
          "repair continues without a duplicated impulse or contact enter");
}

void validation() {
    context = "response validation";
    auto s = fixture(Dimension::Flat);
    ActionInput input;
    input.set("Drive", true);
    const Tick tick{0, .25, 0, input};
    for (double dt : {0., -.125, std::nextafter(1., 2.), std::numeric_limits<double>::quiet_NaN(),
                      std::numeric_limits<double>::infinity()})
        rejects([&] { applyResponses(s, Tick{0, dt, 0, input}); }, "invalid active tick duration");
    s.dimension = Dimension(99);
    rejects([&] { applyResponses(s, tick); }, "invalid active dimension");
    s.dimension = Dimension::Flat;
    s.actions.push_back({drive, "Conflicting", {}});
    rejects([&] { applyResponses(s, tick); }, "ambiguous stable ID");
    s.actions.pop_back();
    Entity dormant;
    dormant.id = 2;
    dormant.enabled = false;
    dormant.body = Body::Static;
    s.entities.push_back(dormant);
    auto checkInvalid = [&](std::vector<Response> records, std::string_view why) {
        s.entities.back().responses = std::move(records);
        rejects([&] { validateResponses(s); }, why);
        rejects([&] { validate(s); }, why);
        rejects([&] { applyResponses(s, tick); }, why);
        check(s.entities[0].velocity == Vec3{}, "invalid late record prevents earlier velocity writes");
    };
    const float inf = std::numeric_limits<float>::infinity();
    checkInvalid({{0, OnPress, {}}}, "zero reference");
    checkInvalid({{42, Accelerate, {}}}, "unknown action");
    checkInvalid({{drive, ResponseKind(99), {}}}, "unknown trigger");
    checkInvalid({{drive, OnPress, {}}, {brake, OnPress, {}}, {drive, OnPress, {1, 0, 0}}},
                 "nonadjacent duplicate trigger");
    checkInvalid({{drive, OnRelease, {0, 0, std::nextafter(10000.f, inf)}}}, "planar Z just above bound");
    checkInvalid({{drive, OnRelease, {std::nextafter(-10000.f, -inf), 0, 0}}}, "X just below bound");
    checkInvalid({{drive, OnRelease, {0, -inf, 0}}}, "infinite vector");
    checkInvalid({{drive, OnRelease, {std::numeric_limits<float>::quiet_NaN(), 0, 0}}}, "NaN vector");

    auto& second = s.entities.back();
    second.responses = {{drive, OnPress, {10000, -10000, -10000}}};
    second.enabled = true;
    second.body = Body::Dynamic;
    validate(s);
    second.velocity.x = inf;
    rejects([&] { applyResponses(s, tick); }, "nonfinite active velocity");
    check(s.entities.front().velocity == Vec3{}, "second invalid target blocks first response");
    second.velocity = {};
    s.actions.clear();
    rejects([&] { validateResponses(s); }, "orphan response with no actions");
    rejects([&] { validate(s); }, "scene validation catches orphan response");
}

void budgets() {
    context = "record limits";
    Scene s;
    Entity e;
    e.id = 1;
    e.body = Body::Dynamic;
    for (uint32_t id = 1; id <= 11; ++id) {
        s.actions.push_back({id, "Channel" + std::to_string(id), {}});
        for (auto kind : {Accelerate, OnPress, OnRelease})
            e.responses.push_back({id, kind, {1, 0, 0}});
    }
    s.entities.push_back(e);
    rejects([&] { validateResponses(s); }, "33 distinct triggers on one body");
    s.entities.front().responses.pop_back();
    validateResponses(s);
    e = s.entities.front();
    e.enabled = false;
    s.entities.reserve(2049);
    for (e.id = 2; e.id <= 2048; ++e.id)
        s.entities.push_back(e);
    ActionInput input;
    input.set("Channel1", true);
    const Tick tick{0, 1, 0, input};
    validateResponses(s);
    applyResponses(s, tick);
    check(s.entities.front().velocity == Vec3{2, 0, 0} && s.entities.back().velocity == Vec3{},
          "65536 records include dormant bodies and allow exactly one second");
    e.responses.resize(1);
    s.entities.push_back(e);
    rejects([&] { validateResponses(s); }, "65537 total records");
    rejects([&] { applyResponses(s, tick); }, "active oversized scene");
    check(s.entities.front().velocity.x == 2, "aggregate failure precedes first velocity write");
}

void crossings(bool continuous) {
    context = continuous ? "continuous crossing" : "subdivided crossing";
    auto s = fixture();
    auto& body = s.entities.front();
    body.mask = 1;
    body.size = {.125f, .125f, .125f};
    body.responses = {{drive, Accelerate, {32, 0, 0}}, {drive, OnPress, {8, 0, 0}}};
    Entity sensor;
    sensor.id = 2;
    sensor.sensor = true;
    sensor.body = Body::Static;
    sensor.position.x = .75f;
    sensor.size = {.125f, 1, 1};
    s.entities.push_back(sensor);
    s.physics.maxSubsteps = 8;
    s.physics.continuous = continuous;
    validate(s);
    Runtime r;
    r.input.set("Drive", true);
    std::vector<ContactPhase> events;
    r.onContact = [&](Scene&, const ContactEvent& contact) { events.push_back(contact.phase); };
    r.step(s);
    check(s.entities[0].velocity.x == 12 && s.entities[0].position.x == 1.5f,
          "one acceleration and press across the entire crossing");
    check(events == std::vector{ContactPhase::Enter} && r.sensorCount() == 1,
          "same tick trigger sees the response");
    check(continuous ? !r.physics.stats.substepLimit
                     : r.physics.stats.substepLimit && r.physics.stats.substeps == 8,
          "continuous translation or capped discrete subdivision exercised");
    r.step(s);
    check(events == std::vector{ContactPhase::Enter, ContactPhase::Exit} && s.entities[0].velocity.x == 16 &&
              s.entities[0].position.x == 3.5f,
          "contact exits on next tick with only acceleration repeated");
}

void steadyState() {
    context = "warmed allocations";
    auto s = fixture();
    s.physics.hz = 128;
    s.actions[1].name = std::string(64, 'X');
    for (uint32_t id = 100; id < 225; ++id)
        s.actions.push_back({id, "Input" + std::to_string(id), {}});
    s.entities[0].responses = {{drive, Accelerate, {1, 0, 0}}};
    validate(s);
    Runtime runtime;
    const auto& name = s.actions[1].name;
    runtime.input.set(name, true);
    for (int i = 0; i < 8; ++i)
        runtime.step(s);
    const auto beforeRuntime = allocations;
    for (int i = 0; i < 256; ++i)
        runtime.step(s);
    const auto duringRuntime = allocations - beforeRuntime;
    check(!duringRuntime && s.entities[0].velocity.x == 264.f / 128,
          "full action table and held long name across 256 warmed ticks");

    const Tick active{0, 1. / 128, 0, runtime.input};
    ActionInput idle;
    const Tick inactive{0, 1. / 128, 0, idle};
    const auto beforeDirect = allocations;
    for (int i = 0; i < 256; ++i) {
        applyResponses(s, inactive);
        applyResponses(s, active);
    }
    const auto duringDirect = allocations - beforeDirect;
    check(!duringDirect && s.entities[0].velocity.x == 520.f / 128,
          "idle and held direct calls preserve allocation count and expected work");
    std::cout << "Warmed allocations, 256 Runtime ticks " << duringRuntime << ", 512 direct calls "
              << duringDirect << '\n';
    s.actions.push_back({225, "Overflow", {}});
    rejects([&] { applyResponses(s, active); }, "129 actions while active");
    check(s.entities[0].velocity.x == 520.f / 128, "action capacity failure precedes velocity update");
}
} // namespace

int main() {
    try {
        for (auto mode : {Dimension::Flat, Dimension::Layered, Dimension::Space}) {
            edges(mode, false);
            edges(mode, true);
            targets(mode);
        }
        rates();
        bindingBridge();
        crossings(false);
        crossings(true);
        callbackEdits();
        integrationOrder();
        accumulation();
        for (auto fault : {Fault::Field, Fault::Target, Fault::Response})
            failedPreflight(fault);
        validation();
        budgets();
        steadyState();
    } catch (const std::exception& e) {
        ++failures;
        std::cerr << "FAIL " << context << " raised " << e.what() << '\n';
    }
    std::cout << checks << " response QA checks and " << failures << " failures\n";
    return failures != 0;
}
