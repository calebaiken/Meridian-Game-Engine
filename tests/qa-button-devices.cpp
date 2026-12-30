// Foreground keyboard messages and a local, scripted XInput reader. No poll
// in this test uses the native device reader or an operating-system clock.
#include "engine/button_devices.hpp"
#include "engine/runtime.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using namespace meridian;
using Actions = std::vector<Action>;
using Mask = uint64_t;
unsigned checks = 0;
void check(bool ok, const char* reason) {
    if (!ok)
        throw std::runtime_error(reason);
    ++checks;
}
struct State {
    Mask held{}, pressed{}, released{};
    bool operator==(const State&) const = default;
};
constexpr uint32_t extended = 1u << 24, altContext = 1u << 29, repeat = 1u << 30, up = 3u << 30;
constexpr uint16_t a = 0x1000, b = 0x2000, x = 0x4000, y = 0x8000;

// One-based digits encode the exact order of attempted slots, e.g. 123 means
// probes of slots 0, 1 and 2. Failed reads intentionally leave nonzero bits.
struct Reader {
    unsigned online{}, calls{};
    std::array<uint16_t, 4> buttons{};
} reader;
bool synthetic(unsigned slot, uint16_t& value) {
    check(slot < 4 && reader.calls < 1000, "Unexpected controller probe");
    reader.calls = reader.calls * 10 + slot + 1;
    const bool found = (reader.online & (1u << slot)) != 0;
    value = found ? reader.buttons[slot] : 0xffff;
    return found;
}

struct Host {
    Runtime runtime;
    Scene scene;
    ButtonDevices devices;
    ActionInput& input = runtime.input;
    Actions definitions;

    void configure(Actions next) {
        devices.configure(input, next);
        definitions = std::move(next);
    }
    void tick() { runtime.step(scene); }
    void key(unsigned vk, bool down, uint32_t flags = 0, bool consumed = true) {
        const auto native = flags | (down ? 0u : up) | 1u;
        check(devices.key(input, vk, native, down) == consumed, "Unexpected key consumption");
    }
    void poll(uint64_t now, unsigned order, unsigned connected, std::array<uint16_t, 4> sample = {}) {
        reader = {connected, 0, sample};
        devices.poll(input, now, synthetic);
        if (reader.calls != order)
            std::cerr << "Time " << now << " expected probe order " << order << " observed " << reader.calls
                      << '\n';
        check(reader.calls == order, "Wrong controller poll order or retry interval");
    }
    void expect(State target, const char* label, unsigned index = 0) const {
        State got;
        Mask bit = 1;
        for (const auto& action : definitions) {
            if (input.held(action.name))
                got.held |= bit;
            if (input.pressed(action.name))
                got.pressed |= bit;
            if (input.released(action.name))
                got.released |= bit;
            bit <<= 1;
        }
        if (got != target)
            std::cerr << label << " " << index << " expected held/pressed/released " << target.held << "/"
                      << target.pressed << "/" << target.released << " observed " << got.held << "/"
                      << got.pressed << "/" << got.released << '\n';
        check(got == target, label);
    }
};

// The source of the two tables is the numerical Win32 and XInput interface.
// Keep the physical numbers independent of the adapter's conversion code.
struct Key {
    std::string token;
    unsigned vk;
    uint32_t flags = 0;
};
std::vector<Key> keys() {
    std::vector<Key> result{{"Space", 0x20},          {"Left", 0x25, extended},
                            {"Up", 0x26, extended},   {"Right", 0x27, extended},
                            {"Down", 0x28, extended}, {"Tab", 9},
                            {"Backspace", 8},         {"Enter", 13},
                            {"Shift", 16, 0x2a0000},  {"Ctrl", 17},
                            {"Alt", 18, altContext}};
    for (unsigned char ch : std::string("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"))
        result.push_back({std::string(1, char(ch)), ch});
    return result;
}
struct Pad {
    const char* token;
    uint16_t bit;
};
constexpr Pad pads[]{{"PadUp", 1},     {"PadDown", 2},  {"PadLeft", 4},   {"PadRight", 8},
                     {"PadStart", 16}, {"PadBack", 32}, {"PadLB", 0x100}, {"PadRB", 0x200},
                     {"PadA", a},      {"PadB", b},     {"PadX", x},      {"PadY", y}};
void tokens() {
    const auto keyboard = keys();
    Actions actions;
    auto add = [&](std::string token) {
        actions.push_back({uint32_t(actions.size() + 1), "Route " + token, {token}});
    };
    for (const auto& key : keyboard)
        add(key.token);
    for (auto button : pads)
        add(button.token);
    check(keyboard.size() == 47 && actions.size() == 59 && supportedBindings().size() == actions.size(),
          "Device catalog size");
    Host h;
    h.configure(actions);
    check(h.devices.usesPad(), "Missing pad flag");
    for (const auto& action : actions)
        check(h.devices.bound(action.bindings.front()), "Unbound catalog token");
    Mask bit = 1;
    for (const auto& key : keyboard) {
        h.key(key.vk, true, key.flags);
        h.expect({bit, bit}, "Key press", key.vk);
        h.tick();
        h.key(key.vk, true, key.flags | repeat | 6);
        h.expect({bit}, "Key repeat", key.vk);
        h.key(key.vk, false, key.flags);
        h.expect({0, 0, bit}, "Key release", key.vk);
        h.tick();
        h.key(key.vk, true, key.flags);
        h.devices.reset(h.input);
        h.key(key.vk, true, key.flags | repeat);
        h.key(key.vk, false, key.flags);
        h.expect({}, "Focus repeat rearmed key", key.vk);
        bit <<= 1;
    }
    for (auto vk : {0u, 0x1bu, 0x60u, 0x70u, 0xffu, 0x141u}) {
        h.key(vk, true, 0, false);
        h.key(vk, false, 0, false);
    }
    h.expect({}, "Unmapped key");
    uint64_t now = 10;
    h.poll(now++, 1, 1);
    for (auto button : pads) {
        h.poll(now++, 1, 1, {button.bit});
        h.expect({bit, bit}, "Controller press", button.bit);
        h.tick();
        h.poll(now++, 1, 1, {button.bit});
        h.expect({bit}, "Controller repeat", button.bit);
        h.poll(now++, 1, 1);
        h.expect({0, 0, bit}, "Controller release", button.bit);
        h.tick();
        bit <<= 1;
    }
    h.poll(now, 1, 1, {0x0cc0}); // Thumb clicks and reserved bits.
    h.expect({}, "Unmapped controller bit");
    std::cout << "47 keyboard and 12 controller bindings isolated, repeats and reset checked\n";
}

void modifiers() {
    struct Pair {
        const char* token;
        unsigned generic, left, right;
        uint32_t leftFlags, rightFlags;
    };
    constexpr Pair pairs[]{{"Shift", 16, 0xa0, 0xa1, 0x2a0000, 0x360000},
                           {"Ctrl", 17, 0xa2, 0xa3, 0x1d0000, 0x1d0000 | extended},
                           {"Alt", 18, 0xa4, 0xa5, 0x380000 | altContext, 0x380000 | extended | altContext},
                           {"Enter", 13, 13, 13, 0x1c0000, 0x1c0000 | extended},
                           {"Left", 0x25, 0x25, 0x25, 0x4b0000, 0x4b0000 | extended},
                           {"Right", 0x27, 0x27, 0x27, 0x4d0000, 0x4d0000 | extended},
                           {"Up", 0x26, 0x26, 0x26, 0x480000, 0x480000 | extended},
                           {"Down", 0x28, 0x28, 0x28, 0x500000, 0x500000 | extended}};
    Host h;
    unsigned trials = 0;
    for (auto p : pairs)
        for (unsigned variant = 0; variant < (p.left == p.generic ? 4u : 8u); ++variant) {
            h.configure({{1, "Both", {p.token}}});
            auto send = [&](bool right, bool down, bool explicitlySided) {
                const auto vk = explicitlySided ? (right ? p.right : p.left) : p.generic;
                const auto flags = vk != p.generic ? 0u : (right ? p.rightFlags : p.leftFlags);
                h.key(vk, down, flags);
            };
            const bool first = variant & 1, releaseFirst = variant & 2, sided = variant & 4;
            send(first, true, sided);
            h.expect({1, 1}, "First side");
            h.tick();
            send(!first, true, !sided);
            send(releaseFirst, false, !sided);
            send(releaseFirst, false, sided);
            h.expect({1}, "Other side released early");
            h.tick();
            send(!releaseFirst, false, sided);
            h.expect({0, 0, 1}, "Last side failed to release");
            ++trials;
        }
    Actions definitions;
    for (auto p : pairs)
        definitions.push_back({p.generic, p.token, {p.token}});
    h.configure(definitions);
    for (auto p : pairs) {
        h.key(p.generic, true, p.leftFlags);
        h.key(p.generic, true, p.rightFlags);
    }
    h.expect({255, 255}, "Paired controls interfered");
    h.tick();
    for (auto p : pairs)
        h.key(p.generic, false, p.leftFlags);
    h.expect({255}, "Pair lost the second hold");
    h.devices.reset(h.input);
    for (auto p : pairs) {
        h.key(p.generic, true, p.rightFlags | repeat);
        h.key(p.generic, true, p.leftFlags);
        h.key(p.generic, false, p.leftFlags);
    }
    h.expect({0, 255, 255}, "Repeat or stale side prevented a fresh tap");
    std::cout << trials << " side-order sequences and all eight paired controls held together matched\n";
}

void acquisition() {
    Host h;
    h.poll(1, 0, 15, {a, a, a, a});
    h.configure({{1, "Keyboard", {"A"}}, {2, "Script", {}}});
    check(!h.devices.usesPad(), "Keyboard setup requests a pad");
    h.poll(2, 0, 15);
    h.devices.devicesChanged();
    h.poll(10002, 0, 15);
    h.key('B', true, 0, false);
    h.configure({{1, "First", {"PadA"}}, {2, "Second", {"PadB"}}, {3, "Third", {"PadUp"}}});
    h.poll(10003, 1234, 0);
    h.poll(10003, 0, 15);
    h.poll(11002, 0, 15);
    h.poll(11003, 123, 12, {0, 0, a | 1, b});
    h.expect({}, "Acquisition manufactured a press");
    h.poll(11004, 3, 15, {b, b, a | b | 1, 0});
    h.expect({2, 2}, "Fresh button beside ignored holds");
    bool rejected = false;
    try {
        h.configure({{2, "Invalid", {"Pad?"}}});
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    check(rejected && h.devices.usesPad(), "Invalid remap changed polling");
    h.expect({2, 2}, "Invalid remap dropped pending controller activity");
    h.tick();
    h.poll(11005, 3, 15, {a, 0, b | 1, 0});
    h.expect({2}, "Neutralizing a blocked button released it");
    h.poll(11006, 3, 15, {0, 0, a | b | 1, 0});
    h.expect({3, 1}, "Per-button rearm");
    h.tick();
    h.poll(11007, 3, 15, {0, 0, a | b, 0});
    h.poll(11008, 3, 15, {0, 0, a | b | 1, 0});
    h.expect({7, 4}, "D-pad did not rearm after neutral");
    h.devices.reset(h.input);
    h.poll(11009, 1, 15, {a | b | 1});
    h.poll(11010, 1, 15, {a | b | 1});
    h.poll(11011, 1, 15);
    h.expect({}, "Focus regained with held controller");
    h.poll(11012, 1, 15, {a | b | 1});
    h.expect({7, 7}, "Neutral then press after focus");
    h.configure({{1, "Only", {"Space"}}});
    h.poll(13000, 0, 15);
    check(!h.devices.usesPad() && !h.input.held("First") && !h.input.pressed("Third"),
          "Keyboard remap retained controller activity");
    std::cout << "Acquisition, per-button neutral, slot retention and 1000 ms retry matched\n";
}

void disconnect() {
    Host h;
    h.configure({{1, "Combined", {"A", "PadA", "PadB"}},
                 {2, "Pad-only", {"PadA", "PadB"}},
                 {3, "Keyboard", {"A"}},
                 {4, "Manual", {}}});
    h.poll(0, 1234, 8);
    h.poll(1, 4, 8, {0, 0, 0, a | b});
    h.key('A', true);
    h.input.set("Manual", true);
    h.expect({15, 15}, "Cross-device press");
    h.poll(2, 41, 1, {a}); // Slot 3 vanished, slot 0 immediately took over.
    h.expect({13, 13}, "Disconnect kept pad edges or cancelled a surviving action");
    h.tick();
    h.poll(1001, 1, 1, {a});
    h.poll(1002, 1, 1, {a});
    h.poll(1003, 1, 1);
    h.expect({13}, "Hotplug replayed a held button");
    h.poll(1004, 1, 1, {b});
    h.expect({15, 2}, "Fresh controller press under a keyboard hold");
    h.tick();
    h.poll(1005, 1234, 0);
    h.expect({13}, "Disconnect of committed hold fabricated release");
    h.key('A', false);
    h.expect({8, 0, 5}, "Final keyboard release after controller removal");
    h.tick();
    h.poll(2005, 12, 2);
    h.poll(2006, 2, 2, {0, a});
    h.key('A', true);
    h.tick();
    h.key('A', false);
    h.expect({11, 0, 4}, "Controller lost hold on keyboard release");
    h.poll(2007, 2, 2);
    h.expect({8, 0, 7}, "Physical controller release lost an edge");
    h.devices.reset(h.input);
    h.expect({}, "Reset retained queued release or script action");
    std::cout << "Pending and consumed pad holds cancelled silently while keyboard and script survived\n";
}

void replacement() {
    unsigned attempts = 0;
    // For each lost slot, try every subset of the three other controllers.
    for (unsigned old = 0; old < 4; ++old)
        for (unsigned connected = 0; connected < 16; ++connected) {
            if (connected & (1u << old))
                continue;
            Host h;
            h.configure({{1, "Track", {"PadA"}}});
            constexpr unsigned firstScan[]{1, 12, 123, 1234};
            h.poll(0, firstScan[old], 1u << old);
            h.poll(1, old + 1, 1u << old, {a, a, a, a});
            h.tick();
            unsigned visited = old + 1, selected = 0;
            for (unsigned i = 0; i < 4; ++i) {
                if (old == i)
                    continue;
                visited = visited * 10 + i + 1;
                if (connected & (1u << i)) {
                    selected = i + 1;
                    break;
                }
            }
            h.poll(2, visited, connected, {a, a, a, a});
            h.expect({}, "Disconnect / held replacement");
            h.poll(3, selected, 15, {a, a, a, a});
            h.devices.devicesChanged(); // Wake only a disconnected adapter.
            const unsigned active = selected ? selected : 1;
            h.poll(4, active, 15, {a, a, a, a});
            h.poll(5, active, 15);
            h.expect({}, "Notification rearmed a held replacement");
            h.poll(6, active, 15, {a, a, a, a});
            h.expect({1, 1}, "Fresh replacement input unavailable");
            h.devices.devicesChanged();
            h.poll(7, active, 15, {a, a, a, a});
            h.expect({1, 1}, "Device notice cleared a live hold");
            ++attempts;
        }
    std::cout << attempts
              << " replacement topologies probed other slots once and respected hotplug notices\n";
}

// A sample is one atomic device state. Use before and after levels directly.
// Four D-pad bits occupy the low nibble, and four face buttons the high nibble.
Mask levels(unsigned sample) {
    return unsigned(bool(sample & 0xf0)) | (unsigned(bool(sample & 0x0f)) << 1) |
           (unsigned(bool(sample & 0x0c)) << 2) | (unsigned(bool(sample & 0x95)) << 3) |
           (unsigned(bool(sample)) << 4);
}
void swaps() {
    Host h;
    h.configure({{1, "Faces", {"PadA", "PadB", "PadX", "PadY"}},
                 {2, "D-pad", {"PadDown", "PadLeft", "PadRight", "PadUp"}},
                 {3, "Horizontal", {"PadLeft", "PadRight"}},
                 {4, "Mixed", {"PadY", "PadA", "PadUp", "PadLeft"}},
                 {5, "All", {"PadA", "PadB", "PadX", "PadY", "PadDown", "PadLeft", "PadRight", "PadUp"}}});
    uint64_t now = 0;
    auto sample = [&](unsigned value) {
        h.poll(now++, 1, 1, {uint16_t((value & 15u) | ((value & 240u) << 8))});
    };
    sample(0);
    unsigned count = 0, handoffs = 0;
    auto probe = [&](unsigned previous, unsigned next) {
        sample(next);
        const auto old = levels(previous), current = levels(next);
        h.expect({current, current & ~old, old & ~current}, "Non-atomic button swap", 256 * previous + next);
        if (previous && next && !(previous & next))
            ++handoffs;
        ++count;
        h.tick();
    };
    for (unsigned i = 0; i < 256; ++i) {
        sample(i);
        h.tick();
        probe(i, i);
        for (unsigned j = i + 1; j < 256; ++j) {
            probe(i, j);
            probe(j, i);
        }
    }
    check(count == 65536 && handoffs == 6050, "Incomplete controller transition grid");
    std::cout << count << " face and D-pad transitions matched including " << handoffs
              << " complete handoffs\n";
}

void retryBoundary() {
    Host h;
    h.configure({{1, "Late", {"PadBack"}}});
    constexpr auto last = std::numeric_limits<uint64_t>::max();
    h.poll(last - 1500, 1234, 0);
    h.poll(last - 501, 0, 1);
    h.poll(last - 500, 1, 1);
    h.poll(last - 499, 1234, 0);
    h.poll(last - 498, 0, 1);
    h.poll(last, 0, 1);
    Host second;
    second.configure({{1, "Late", {"PadBack"}}});
    second.poll(last - 1, 1234, 0);
    second.poll(last, 0, 1);
    std::cout << "Disconnected polling remained throttled at the uint64 clock boundary\n";
}
} // namespace

int main() {
    try {
        tokens();
        modifiers();
        acquisition();
        disconnect();
        replacement();
        swaps();
        retryBoundary();
        std::cout << checks << " independent device assertions passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks | " << e.what() << '\n';
        return 1;
    }
}
