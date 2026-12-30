// Independent public-API tests. All events are synthetic. No window, device,
// gameplay callbacks or serialized input fixtures are required.
#include "engine/input_map.hpp"
#include "engine/runtime.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace meridian;
using namespace std::literals;
using Actions = std::vector<Action>;
unsigned checks = 0;
void require(bool ok, std::string_view reason) {
    if (!ok)
        throw std::runtime_error(std::string(reason));
    ++checks;
}

// Each column is an action, ordered independently of its ID and binding order.
constexpr std::array names{"Gate"sv, "gate"sv, "Δ"sv, "Scope"sv, "Script"sv};
constexpr std::array sources{"A"sv, "B"sv, "C"sv, "PadA"sv, "PadB"sv};
Actions layout() {
    return {{23, "Script", {}},
            {41, "Δ", {"B", "PadB"}},
            {1, "Gate", {"PadB", "PadA", "A", "B"}},
            {3, "Scope", {"PadB"}},
            {0x7fffffff, "gate", {"C", "PadA"}}};
}
struct State {
    unsigned held{}, pressed{}, released{};
    bool operator==(const State&) const = default;
};
State read(const ActionInput& input) {
    State result;
    for (unsigned i = 0; i < names.size(); ++i) {
        result.held |= unsigned(input.held(names[i])) << i;
        result.pressed |= unsigned(input.pressed(names[i])) << i;
        result.released |= unsigned(input.released(names[i])) << i;
    }
    return result;
}
void compare(State actual, State expected, const char* where, unsigned index) {
    if (actual != expected) {
        std::cerr << where << " " << index << " expected held/pressed/released " << expected.held << "/"
                  << expected.pressed << "/" << expected.released << ", observed " << actual.held << "/"
                  << actual.pressed << "/" << actual.released << '\n';
    }
    require(actual == expected, where);
}
// Independent truth table in physical bit order A, B, C, PadA, PadB.
unsigned levels(unsigned physical) {
    return ((physical & 0b11011) ? 1 : 0) | ((physical & 0b01100) ? 2 : 0) | ((physical & 0b10010) ? 4 : 0) |
           ((physical & 0b10000) ? 8 : 0);
}
unsigned update(unsigned physical, unsigned event) {
    unsigned bit = 1u << (event / 2);
    return event % 2 ? physical | bit : physical & ~bit;
}
void pairs() {
    InputMap map;
    map.configure(layout());
    Runtime runtime;
    Scene scene;
    State before, after;
    runtime.beforeStep = [&](Scene&, const Tick& tick) { before = read(tick.input); };
    runtime.afterStep = [&](Scene&, const Tick& tick) { after = read(tick.input); };
    unsigned trials = 0;
    for (unsigned initial = 0; initial < 32; ++initial)
        for (unsigned first = 0; first < 10; ++first)
            for (unsigned second = 0; second < 10; ++second) {
                map.reset(runtime.input);
                for (unsigned i = 0; i < sources.size(); ++i)
                    if (initial & (1u << i))
                        map.set(runtime.input, sources[i], true);
                runtime.step(scene); // Consume the setup presses.
                const auto mid = update(initial, first);
                const auto a = levels(initial), b = levels(mid), c = levels(update(mid, second));
                const State expect{c, (b & ~a) | (c & ~b), (a & ~b) | (b & ~c)};
                map.set(runtime.input, sources[first / 2], bool(first % 2));
                compare(read(runtime.input), {b, b & ~a, a & ~b}, "First event", trials);
                map.set(runtime.input, sources[second / 2], bool(second % 2));
                compare(read(runtime.input), expect, "Second event", trials);
                runtime.step(scene);
                compare(before, expect, "Before tick", trials);
                compare(after, expect, "After tick", trials);
                compare(read(runtime.input), {c}, "Consumed edges", trials);
                ++trials;
            }
    std::cout << trials << " ordered event pairs over 32 starting states matched before and after ticks\n";
}

// A second oracle is a fixed trace of aggregate actions. Capital letters are
// down, lowercase up. P and Q are the two pad buttons, S is a script event.
struct Segment {
    std::string_view events;
    unsigned ticks;
    State first;
};
constexpr Segment trace[]{
    {"AA", 2, {1, 1, 0}},  {"PBap", 3, {5, 6, 2}}, {"QCqb", 1, {2, 10, 13}}, {"PpQ", 4, {15, 13, 1}},
    {"ca", 2, {13, 0, 2}}, {"Bqp", 3, {5, 0, 8}},  {"bA", 1, {1, 1, 5}},     {"aQq", 2, {0, 13, 13}},
    {"P!", 4, {}},         {"!Pq", 2, {3, 3, 0}},  {"SBsp", 3, {5, 20, 18}}, {"AbSP", 2, {19, 18, 4}},
    {"pq", 1, {17, 0, 2}}, {"aqs", 4, {0, 0, 17}}, {"BbB", 2, {5, 5, 5}},    {"!b?A", 3, {1, 1, 0}}};
void event(InputMap& map, ActionInput& input, char code) {
    if (code == '!')
        return map.reset(input);
    if (code == '?')
        return map.set(input, "PadUnknown", true);
    const bool down = code < 'a';
    const char key = down ? code : char(code - 'a' + 'A');
    if (key == 'S')
        return input.set("Script", down);
    map.set(input, sources.at("ABCPQ"sv.find(key)), down);
}
void playback() {
    Runtime runtime;
    Scene scene;
    scene.physics.hz = 64;
    InputMap map;
    map.configure(layout());
    std::vector<State> expected, before, after;
    for (auto& segment : trace) {
        expected.push_back(segment.first);
        expected.insert(expected.end(), segment.ticks - 1, State{segment.first.held});
    }
    runtime.beforeStep = [&](Scene&, const Tick& tick) {
        require(tick.index == before.size(), "Replay tick index");
        before.push_back(read(tick.input));
    };
    runtime.afterStep = [&](Scene&, const Tick& tick) { after.push_back(read(tick.input)); };
    for (unsigned schedule = 0; schedule < 3; ++schedule) {
        runtime.reset();
        map.reset(runtime.input);
        before.clear();
        after.clear();
        for (auto& segment : trace) {
            for (char c : segment.events)
                event(map, runtime.input, c);
            if (schedule == 0) {
                for (unsigned i = 0; i < segment.ticks; ++i)
                    runtime.step(scene);
            } else {
                const double split = schedule == 1 ? 0 : 1. / 256;
                require(runtime.advance(scene, split) == 0, "Subtick input was consumed");
                compare(read(runtime.input), segment.first, "Pending replay", unsigned(before.size()));
                require(runtime.advance(scene, segment.ticks / 64. - split) == int(segment.ticks),
                        "Replay catch-up tick count");
            }
        }
        require(before == expected && after == expected && runtime.ticks() == 39, "Replay trace mismatch");
    }
    std::cout << "48 recorded events matched all 39 ticks under manual, batched and split delivery\n";
}

void focus() {
    Scene scene;
    Runtime runtime;
    InputMap map;
    map.configure(layout());
    auto& input = runtime.input;
    map.set(input, "PadA", true);
    map.set(input, "PadA", false);
    map.set(input, "B", true);
    input.set("Script", true);
    input.set("Unrelated", true);
    map.reset(input);
    map.reset(input);
    require(read(input) == State{} && !input.held("Unrelated") && !input.pressed("Unrelated") &&
                !input.released("Unrelated") && map.bound("PadA"),
            "Focus loss retained a hold or manufactured an edge");
    map.set(input, "B", false);
    map.set(input, "PadA", true);
    std::vector<State> snapshots;
    runtime.beforeStep = [&](Scene&, const Tick& tick) {
        snapshots.push_back(read(tick.input));
        if (tick.index == 0) {
            map.set(input, "B", true);
            map.reset(input);
            map.set(input, "C", true);
            bool blocked = false;
            try {
                runtime.reset();
            } catch (const std::logic_error&) {
                blocked = true;
            }
            require(blocked, "Focus reset bypassed the runtime callback guard");
        }
    };
    runtime.afterStep = [&](Scene&, const Tick& tick) {
        require(read(tick.input) == snapshots.back(), "Input changed inside an active tick");
        if (tick.index == 1)
            map.set(input, "C", false);
    };
    for (int i = 0; i < 4; ++i)
        runtime.step(scene);
    require(snapshots == std::vector<State>{{3, 3, 0}, {2, 2, 0}, {0, 0, 2}, {}},
            "Callback reset or deferred release lost its tick boundary");
    map.set(input, "A", true);
    map.configure({{1, "Scope", {"A"}}});
    map.reset(input);
    map.set(input, "PadA", true);
    require(!map.bound("PadA") && read(input) == State{}, "Remap retained an old source");
    map.set(input, "A", true);
    require(read(input) == State{8, 8, 0}, "Reused physical button failed after remap");
    map.configure({});
    map.reset(input);
    map.set(input, "A", true);
    require(!map.bound("A") && read(input) == State{}, "Empty layout retained a binding");
    std::cout << "Focus clear, callback snapshots, deferred edges and remap matched\n";
}

constexpr std::string_view tokens[]{
    "A",    "B",     "C",       "D",         "E",        "F",     "G",     "H",        "I",      "J",
    "K",    "L",     "M",       "N",         "O",        "P",     "Q",     "R",        "S",      "T",
    "U",    "V",     "W",       "X",         "Y",        "Z",     "0",     "1",        "2",      "3",
    "4",    "5",     "6",       "7",         "8",        "9",     "Space", "Left",     "Right",  "Up",
    "Down", "Enter", "Tab",     "Backspace", "Shift",    "Ctrl",  "Alt",   "PadA",     "PadB",   "PadX",
    "PadY", "PadUp", "PadDown", "PadLeft",   "PadRight", "PadLB", "PadRB", "PadStart", "PadBack"};
static_assert(std::size(tokens) == 59);
void catalog() {
    const auto available = supportedBindings();
    require(available.size() == std::size(tokens), "Binding catalog size");
    InputMap map;
    Runtime runtime;
    Scene scene;
    Actions table;
    for (auto key : tokens) {
        require(std::count(available.begin(), available.end(), key) == 1 && !map.bound(key),
                "Missing or repeated token or nonempty default map");
        table.push_back({uint32_t(table.size() + 1), "Input " + std::string(key), {std::string(key)}});
    }
    map.configure(table);
    for (auto key : tokens) {
        const auto padded = "<" + std::string(key) + ">";
        const auto view = std::string_view(padded).substr(1, key.size());
        require(map.bound(view), "Non-terminated token not recognized");
        map.set(runtime.input, view, true);
        for (const auto& action : table) {
            const bool selected = action.bindings.front() == key;
            require(runtime.input.held(action.name) == selected &&
                        runtime.input.pressed(action.name) == selected &&
                        !runtime.input.released(action.name),
                    "Physical button alias or missing token");
        }
        runtime.step(scene);
        map.set(runtime.input, view, false);
        for (const auto& action : table)
            require(!runtime.input.held(action.name) && !runtime.input.pressed(action.name) &&
                        runtime.input.released(action.name) == (action.bindings.front() == key),
                    "Token released the wrong action");
        runtime.step(scene);
    }
    for (auto key : {""sv, "Aa"sv, "A\0B"sv, "a"sv, "Pad"sv, "PadA "sv, "Input A"sv}) {
        require(!map.bound(key), "Unknown token recognized");
        map.set(runtime.input, key, true);
        map.set(runtime.input, key, false);
    }
    for (const auto& action : table)
        require(!runtime.input.held(action.name) && !runtime.input.pressed(action.name) &&
                    !runtime.input.released(action.name),
                "Unknown token generated an edge");
    std::cout << available.size() << " binding tokens independently isolated on press and release\n";
}

void exactNames() {
    // Equal visual forms and whitespace variations must remain separate keys.
    // Mutate the source after configuration to check the promised snapshot.
    constexpr std::array raw{"é"sv, "e\u0301"sv, " é "sv, "片\u200d語"sv, "\U0001f4a1"sv};
    Actions actions;
    for (unsigned i = 0; i < raw.size(); ++i)
        actions.push_back({i + 1, std::string(raw[i]), {std::string(sources[i])}});
    InputMap map;
    ActionInput input;
    map.configure(actions);
    for (auto& a : actions) {
        a.name = "Rewritten";
        a.bindings = {"X"};
    }
    for (unsigned i = 0; i < raw.size(); ++i) {
        map.reset(input);
        map.set(input, sources[i], true);
        for (unsigned j = 0; j < raw.size(); ++j)
            require(input.held(raw[j]) == (i == j) && input.pressed(raw[j]) == (i == j),
                    "Lost exact UTF-8 action identity");
        require(!map.bound("X") && !input.held("Rewritten"), "Map retained the source definition");
    }
    std::cout << "Five distinct UTF-8 names survived external edits to the source layout\n";
}

Actions full() {
    Actions actions;
    for (unsigned i = 0; i < 128; ++i)
        actions.push_back({i + 1,
                           "Channel " + std::to_string(i),
                           {"Space", "PadB", "0", "Shift", "PadLeft", "Ctrl", "Left", "PadBack"}});
    actions.front().name = std::string(62, 'x') + "Δ"; // Exactly 64 UTF-8 bytes.
    actions[1].name = "é";
    actions[2].name = "e\u0301";
    actions[3].name = " é ";
    actions[4].name = "山\U000e0100";
    actions[5].name = "A\u034fB";
    return actions;
}
void capacity() {
    const auto actions = full();
    validateActions(actions);
    InputMap map;
    map.configure(actions);
    Scene scene;
    Runtime runtime;
    for (int i = 0; i < 16; ++i) {
        const auto& key = actions[0].bindings[i % 8];
        map.set(runtime.input, key, i < 8);
        map.set(runtime.input, key, i < 8);
        for (const auto& a : actions)
            require(runtime.input.held(a.name) == (i != 15) && runtime.input.pressed(a.name) == (i == 0) &&
                        runtime.input.released(a.name) == (i == 15),
                    "Shared button at maximum layout size");
        runtime.step(scene);
    }
    std::cout << "128 actions shared eight sources with one press and one final release each\n";
}

void malformed() {
    InputMap map;
    map.configure(layout());
    Runtime runtime;
    Scene scene;
    auto& input = runtime.input;
    unsigned rejected = 0;
    auto reject = [&](Actions actions) {
        map.reset(input);
        map.set(input, "A", true);
        runtime.step(scene);
        map.set(input, "B", true);
        bool validation = false, configuration = false;
        try {
            validateActions(actions);
        } catch (const std::runtime_error&) {
            validation = true;
        }
        try {
            map.configure(actions);
        } catch (const std::runtime_error&) {
            configuration = true;
        }
        if (!validation || !configuration)
            std::cerr << "Invalid layout index " << rejected << '\n';
        require(validation && configuration, "Invalid layout accepted");
        require(map.bound("PadB") && map.bound("A") && !map.bound("X") && read(input) == State{5, 4, 0},
                "Rejected layout changed the active map or pending input");
        map.set(input, "A", false);
        require(read(input) == State{5, 4, 0}, "Rejected layout lost a second holder");
        map.set(input, "B", false);
        require(read(input) == State{0, 4, 5}, "Rejected layout lost the final release");
        ++rejected;
    };
    for (auto id : {0u, 0x80000000u, 0xffffffffu})
        reject({{id, "Identifier", {"X"}}});
    reject({{1, "One", {}}, {1, "Two", {}}});
    reject({{1, "Δ", {}}, {2, "Δ", {}}});
    reject({{1, "Keys", {"X", "PadA", "X"}}});
    for (auto binding : {""sv, " A"sv, "padA"sv, "A\0B"sv, "F24"sv, "PadMenu"sv})
        reject({{1, "Bad token", {"X", std::string(binding)}}});
    auto overflow = full();
    overflow.back().bindings.push_back("X");
    reject(overflow);
    overflow = full();
    overflow.push_back({129, "Extra", {}});
    reject(overflow);
    for (const auto& name : std::vector<std::string>{"\u034f",
                                                     "x\u180e",
                                                     "x\U000e0020",
                                                     "\u115f",
                                                     "\u1160",
                                                     "\u3164",
                                                     "\uffa0",
                                                     "\u2800",
                                                     "\ufe0f",
                                                     "\U000e0100",
                                                     "\u200c",
                                                     "x\u00ad",
                                                     "",
                                                     "    ",
                                                     "\u00a0",
                                                     "\u2003",
                                                     "\u200d",
                                                     "x\t",
                                                     "x\x7f",
                                                     "x\xc2\x85",
                                                     std::string("x\0y", 3),
                                                     "x\u2028",
                                                     "x\u2029",
                                                     "x\u200b",
                                                     "x\ufeff",
                                                     "x\u202e",
                                                     "\xef\xbf\xbf",
                                                     "\xef\xb7\x90",
                                                     "\x80",
                                                     "\xc0\xaf",
                                                     "\xe2\x82",
                                                     "\xed\xa0\x80",
                                                     "\xf4\x90\x80\x80",
                                                     std::string(63, 'x') + "Δ"})
        reject({{1, name, {"X"}}});
    std::cout << rejected
              << " malformed layouts rejected by validation and configuration with live holds intact\n";
}
} // namespace

int main() {
    try {
        catalog();
        pairs();
        playback();
        focus();
        exactNames();
        capacity();
        malformed();
        std::cout << checks << " independent input assertions passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL after " << checks << " checks | " << error.what() << '\n';
        return 1;
    }
}
