#include "engine/input_map.hpp"
#include "engine/runtime.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <new>
#include <stdexcept>
#include <utility>

// Measure ordinary C++ allocations on this test thread. InputMap and
// ActionInput use ordinary allocation for their strings and containers.
namespace {
thread_local std::size_t calls = 0;
}
void* operator new(std::size_t n) {
    if (auto p = std::malloc(n ? n : 1)) {
        ++calls;
        return p;
    }
    throw std::bad_alloc();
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
using std::string;
using std::string_view;
int checks = 0;
void expect(bool ok, const char* message) {
    ++checks;
    if (!ok)
        throw std::runtime_error(message);
}
void reject(auto&& run, const char* message) {
    try {
        run();
    } catch (const std::runtime_error&) {
        expect(true, message);
        return;
    }
    expect(false, message);
}
struct Flags {
    bool down = false, press = false, release = false;
    bool operator==(const Flags&) const = default;
};
Flags read(const ActionInput& input, string_view name) {
    return {input.held(name), input.pressed(name), input.released(name)};
}
constexpr Flags idle{}, held{true}, pressed{true, true}, released{false, false, true}, tap{false, true, true};

void catalog() {
    InputMap map;
    ActionInput input;
    expect(!map.bound("") && !map.bound("A"), "Unconfigured map had bindings");
    map.set(input, "A", true);
    map.cancel(input, "A");
    const auto tokens = supportedBindings();
    expect(tokens.size() == 59 && tokens[0] == "A" && tokens[25] == "Z" && tokens[26] == "0" &&
               tokens[35] == "9" && tokens.back() == "PadBack",
           "Token catalog order or size");
    std::vector<Action> actions;
    for (auto token : tokens) {
        expect(!token.empty() && std::count(tokens.begin(), tokens.end(), token) == 1, "Token alias");
        actions.push_back({uint32_t(actions.size() + 1), "Token " + string(token), {string(token)}});
    }
    map.configure(actions);
    for (size_t i = 0; i < tokens.size(); ++i) {
        expect(map.bound(tokens[i]), "Catalog token does not round-trip");
        map.set(input, tokens[i], true);
        for (size_t j = 0; j < actions.size(); ++j)
            expect(read(input, actions[j].name) == (i == j ? pressed : idle), "Crossed button routes");
        map.cancel(input, tokens[i]);
        expect(read(input, actions[i].name) == idle, "Catalog cancellation retained a queued edge");
    }
    for (auto key : {"", "a", "space", "ArrowLeft", "Control", "F1", "Esc", "Pad1", "PadBack "}) {
        expect(!map.bound(key), "Unknown token reported as bound");
        map.set(input, key, true);
        map.set(input, key, false);
        map.cancel(input, key);
    }
    for (auto& a : actions)
        expect(read(input, a.name) == idle, "Ignored event affected an action");
}

void validation() {
    validateActions({});
    validateActions({{1, "Action"},
                     {2, "action"},
                     {3, " Action "},
                     {4, "Κίνηση", {"A"}},
                     {5, "کتاب\u200cها", {"A"}},
                     {0x7fffffffu, string(60, 'a') + "\xf0\x9f\x8c\x90"}});
    auto invalid = [](Action a) { reject([&] { validateActions({a}); }, "Invalid action was accepted"); };
    invalid({0, "No ID"});
    invalid({0x80000000u, "Reserved ID"});
    invalid({1, string(61, 'a') + "\xf0\x9f\x8c\x90"});
    invalid({1, string("a\0b", 3)});
    for (auto name : {"",
                      "  ",
                      "\t",
                      "a\nb",
                      "\x7f",
                      "\xc2\x85",
                      "\xc2\xa0",
                      "\xe3\x80\x80",
                      "\xe2\x80\x8b",
                      "\xe2\x80\x8d",
                      "\xef\xbb\xbf",
                      "\xcd\x8f",
                      "\xe1\xa0\x8e",
                      "\xe2\x80\xae",
                      "\xf3\xa0\x80\x81",
                      "\xef\xb8\x8f",
                      "\x80",
                      "\xc0\xaf",
                      "\xe1\x80z",
                      "\xe2\x82",
                      "\xed\xa0\x80",
                      "\xf0\x80\x80\xaf",
                      "\xf4\x8f\xbf\xbf",
                      "\xf4\x90\x80\x80"})
        invalid({1, name});
    invalid({1, "Unknown", {"Space", "up"}});
    invalid({1, "Duplicate", {"Space", "PadA", "Space"}});
    invalid({1, "Empty", {""}});
    invalid({1, "Embedded", {string("A\0", 2)}});
    invalid({1, "Too many", {"A", "B", "C", "D", "E", "F", "G", "H", "I"}});
    reject([] { validateActions({{7, "X"}, {7, "Y"}}); }, "Duplicate ID accepted");
    reject([] { validateActions({{7, "X"}, {8, "X"}}); }, "Duplicate action name accepted");
    std::vector<Action> full;
    for (uint32_t i = 1; i <= 129; ++i)
        full.push_back({i, std::to_string(i)});
    reject([&] { validateActions(full); }, "129 actions accepted");
}

void remap() {
    InputMap map;
    ActionInput input;
    std::vector<Action> original{{1, "First", {"A", "PadA"}}, {2, "Script"}};
    map.configure(original);
    original[0].bindings.clear();
    original[0].name = "Changed";
    input.set("Script", true);
    map.set(input, "A", true);
    map.set(input, "PadA", true);
    expect(read(input, "First") == pressed && read(input, "Changed") == idle && !map.bound("Script"),
           "Configuration retained a source reference");
    reject([&] { map.configure({{1, "Broken", {"Left", "Right", "Left"}}}); }, "Bad replacement accepted");
    map.set(input, "A", false);
    expect(read(input, "First") == pressed && map.bound("PadA"), "Failed remap dropped a hold");
    map.set(input, "PadA", false);
    expect(read(input, "First") == tap && read(input, "Script") == pressed, "Script action interfered");
    map.set(input, "A", true);
    expect(read(input, "First") == Flags{true, true, true}, "Same-tick re-press lost the release");
    map.configure({{1, "Second", {"A", "PadBack"}}});
    map.reset(input);
    expect(read(input, "First") == idle && read(input, "Script") == idle && !map.bound("PadA") &&
               map.bound("PadBack"),
           "Reset retained old action edges");
    map.set(input, "A", true);
    expect(read(input, "Second") == pressed, "Same button could not re-arm after remap");
    map.configure({});
    map.reset(input);
    map.set(input, "A", true);
    expect(!map.bound("A") && read(input, "Second") == idle, "Empty configuration retained routes");
}

void ticks() {
    InputMap map;
    map.configure({{1, "Primary", {"A", "Space", "PadA"}}, {2, "Aux", {"PadA", "PadX"}}});
    Scene scene;
    scene.physics.hz = 120;
    Runtime rt;
    using Pair = std::array<Flags, 2>;
    auto state = [](const ActionInput& input) -> Pair {
        return {read(input, "Primary"), read(input, "Aux")};
    };
    std::vector<Pair> snapshots;
    rt.beforeStep = [&](Scene&, const Tick& tick) { snapshots.push_back(state(tick.input)); };
    rt.afterStep = [&](Scene&, const Tick& tick) {
        expect(state(tick.input) == snapshots.back(), "Input snapshot changed during the tick");
    };
    auto set = [&](string_view key, bool down) { map.set(rt.input, key, down); };
    auto step = [&](Flags primary, Flags aux) {
        rt.step(scene);
        expect(snapshots.back() == Pair{primary, aux}, "Incorrect aggregate action edges");
    };
    set("A", true);
    set("A", true);
    expect(rt.advance(scene, 1. / 480) == 0 && snapshots.empty(), "Partial tick consumed input");
    set("A", false);
    set("A", false);
    expect(rt.advance(scene, 11. / 480) == 3 && snapshots.size() == 3 && snapshots[0] == Pair{tap, idle} &&
               snapshots[1] == Pair{} && snapshots[2] == Pair{},
           "Catch-up repeated or dropped a quick tap");
    set("A", true);
    set("PadA", true);
    step(pressed, pressed);
    set("PadX", true);
    set("A", false);
    step(held, held);
    set("Space", true);
    set("PadA", false);
    step(held, held);
    // Normal button-up reports release the last held alternative exactly once.
    for (auto token : supportedBindings())
        if (token.starts_with("Pad"))
            set(token, false);
    step(held, released);
    step(held, idle);
    set("Space", false);
    step(released, idle);

    set("PadA", true);
    rt.beforeStep = [&](Scene&, const Tick& tick) {
        snapshots.push_back(state(tick.input));
        map.reset(rt.input);
        set("PadX", true);
        expect(state(tick.input) == Pair{pressed, pressed}, "Callback reset altered the active snapshot");
    };
    step(pressed, pressed);
    rt.beforeStep = [&](Scene&, const Tick& tick) { snapshots.push_back(state(tick.input)); };
    step(idle, pressed);
    map.reset(rt.input);
    step(idle, idle);
    set("PadX", true);
    step(idle, pressed);
}

void cancellation() {
    InputMap map;
    map.configure({{1, "Shared", {"Space", "PadA"}}, {2, "Pad only", {"PadA", "PadX"}}, {3, "Script"}});
    Runtime runtime;
    Scene scene;
    auto& input = runtime.input;
    auto state = [](const ActionInput& in) {
        return std::array{read(in, "Shared"), read(in, "Pad only"), read(in, "Script")};
    };
    input.set("Script", true);
    map.set(input, "PadA", true);
    map.set(input, "Space", true);
    map.cancel(input, "PadX"); // Bound but up.
    map.cancel(input, "PadY"); // Unbound.
    map.cancel(input, "Unknown");
    expect(state(input) == std::array{pressed, pressed, pressed}, "Inactive cancellation changed input");
    map.cancel(input, "PadA");
    map.cancel(input, "PadA");
    map.set(input, "PadA", false);
    expect(state(input) == std::array{pressed, idle, pressed},
           "Cancel lost another source or retained a pad-only press");
    runtime.step(scene);
    expect(state(input) == std::array{held, idle, held}, "Canceled edge reached the next tick");

    // The surviving Space hold and the canceled PadA must both move with
    // the layout. Calling cancel on the source must not index moved storage.
    InputMap moved(std::move(map));
    ActionInput spare;
    map.cancel(spare, "Space");
    map.configure({{4, "Fresh", {"Space"}}});
    map.set(spare, "Space", true);
    expect(read(spare, "Fresh") == pressed, "Moved-from layout could not be configured again");
    moved.set(input, "Space", false);
    expect(state(input) == std::array{released, idle, held}, "Moving the map dropped a surviving hold");
    moved.set(input, "Space", true);
    runtime.step(scene);
    moved.set(input, "PadA", true);
    expect(state(input) == std::array{held, pressed, held},
           "Moved layout could not re-arm a canceled button");
    moved.set(input, "PadX", true);
    moved.set(input, "Space", false);
    expect(state(input) == std::array{held, pressed, held}, "Moved layout lost holds or failed to re-arm");
    moved.cancel(input, "PadX");
    expect(state(input) == std::array{held, pressed, held}, "Cancel lost the other gamepad alternative");
    runtime.beforeStep = [&](Scene&, const Tick& tick) {
        moved.cancel(input, "PadA");
        expect(state(tick.input) == std::array{held, pressed, held}, "Cancel mutated the active snapshot");
    };
    runtime.afterStep = [&](Scene&, const Tick& tick) {
        expect(state(tick.input) == std::array{held, pressed, held}, "Cancel leaked into the active tick");
    };
    runtime.step(scene);
    expect(state(input) == std::array{idle, idle, held},
           "Lost device generated a release or cleared a script");
    moved.set(input, "PadA", true);
    moved.set(input, "PadA", false);
    moved.cancel(input, "PadA");
    expect(state(input) == std::array{tap, tap, held}, "Cancel erased a completed tap after normal up");
    moved.set(input, "PadA", true);
    moved.cancel(input, "PadA");
    expect(state(input) == std::array{idle, idle, held}, "Cancel retained old edges on a held action");
}

void steadyState() {
    std::vector<Action> actions;
    const std::vector<string> keys{"A", "Z", "0", "9", "Space", "Ctrl", "PadA", "PadBack"};
    for (uint32_t i = 1; i <= 128; ++i)
        actions.push_back({i, string(48, 'x') + std::to_string(i), keys});
    InputMap map;
    ActionInput input;
    map.configure(actions);
    map.set(input, "PadBack", true);
    for (auto& a : actions)
        expect(read(input, a.name) == pressed, "Maximum fan-out missed an action");
    map.reset(input);
    constexpr int repeats = 512;
    const auto start = std::chrono::steady_clock::now();
    const auto baseline = calls;
    for (int i = 0; i < repeats; ++i) {
        for (auto& key : keys) {
            expect(map.bound(key), "Missing configured binding");
            map.set(input, key, true);
            map.set(input, key, true);
        }
        map.set(input, "Unknown button", true);
        for (auto& key : keys)
            map.set(input, key, false);
        expect(read(input, actions[i % actions.size()].name) == tap, "Maximum layout lost an edge");
        map.set(input, "PadBack", true);
        map.cancel(input, "PadBack");
        expect(read(input, actions[i % actions.size()].name) == idle,
               "Maximum layout retained a canceled edge");
        map.reset(input);
    }
    auto allocations = calls - baseline;
    const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start);
    std::cout << sizeof(InputMap) << " fixed bytes. " << repeats << " full cycles across 1024 routes in "
              << elapsed.count() << " ms, " << allocations << " ordinary new calls after warm-up\n";
    expect(allocations == 0, "Warm dispatch, cancellation or reset allocated");
}
} // namespace

int main() {
    try {
        catalog();
        validation();
        remap();
        ticks();
        cancellation();
        steadyState();
        std::cout << checks << " input map checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << "After " << checks << " checks, " << error.what() << '\n';
        return 1;
    }
}
