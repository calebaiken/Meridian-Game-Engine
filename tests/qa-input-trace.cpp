// Independent replay checks. The manual injectors and exact reference rows
// do not parse the recording or query the engine to construct expectations.
#include "engine/input_trace.hpp"
#include "engine/playback.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
thread_local std::size_t allocations = 0;
}
void* operator new(std::size_t bytes) {
    ++allocations;
    if (auto* p = std::malloc(bytes ? bytes : 1))
        return p;
    throw std::bad_alloc{};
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
using namespace std::string_view_literals;
int checks = 0, failures = 0;
std::string_view context;

void check(bool ok, std::string_view name) {
    ++checks;
    if (!ok && ++failures <= 20)
        std::cerr << "FAIL " << context << " " << name << '\n';
}

constexpr auto probe = "Élan"sv;
constexpr auto recording = R"([
    {"tick":0,"action":"Drive","down":false},
    {"tick":0,"action":"Drive","down":true},
    {"tick":0,"action":"Drive","down":true},
    {"tick":1,"action":"\u00C9lan","down":true},
    {"tick":1,"action":"Élan","down":false},
    {"tick":2,"action":"Drive","down":false},
    {"tick":2,"action":"Élan","down":true},
    {"tick":2,"action":"Drive","down":true},
    {"tick":2,"action":"Élan","down":true},
    {"tick":2,"action":"Drive","down":false},
    {"tick":4,"action":"Drive","down":true},
    {"tick":4,"action":"Drive","down":false},
    {"tick":4,"action":"Élan","down":false},
    {"tick":4,"action":"Drive","down":true},
    {"tick":5,"action":"Drive","down":true},
    {"tick":6,"action":"Drive","down":false},
    {"tick":6,"action":"Drive","down":false},
    {"tick":6,"action":"Élan","down":true},
    {"tick":7,"action":"Élan","down":false},
    {"down":true,"action":"Drive","tick":7}
])"sv;

Scene fixture() {
    using enum ResponseKind;
    Scene s;
    s.physics.hz = 8;
    s.physics.damping = 0;
    s.physics.gravity = {};
    s.actions = {{1, std::string(probe), {}}, {0x7fffffffu, "Drive", {}}};
    Entity e;
    e.id = 1;
    e.body = Body::Dynamic;
    e.size = {4, 4, 4};
    e.responses = {{0x7fffffffu, Accelerate, {8, 0, 0}},
                   {0x7fffffffu, OnPress, {3, 0, 0}},
                   {0x7fffffffu, OnRelease, {-2, 0, 0}},
                   {1, Accelerate, {0, 8, 0}},
                   {1, OnPress, {0, 4, 0}},
                   {1, OnRelease, {0, -4, 0}}};
    Entity sensor;
    sensor.id = 2;
    sensor.body = Body::Static;
    sensor.sensor = true;
    sensor.size = {.5f, 20, 20};
    sensor.position.x = 4.5f;
    s.entities = {e, sensor};
    return s;
}

void inject(ActionInput& input, uint32_t tick) {
    // Send intentional transitions only. Duplicate down/up records in the
    // recording must leave both edges and motion identical to these calls.
    auto drive = [&](bool down) { input.set("Drive", down); };
    auto vertical = [&](bool down) { input.set(probe, down); };
    switch (tick) {
    case 0:
        drive(true);
        break;
    case 1:
        vertical(true);
        vertical(false);
        break;
    case 2:
        drive(false);
        vertical(true);
        drive(true);
        drive(false);
        break;
    case 4:
        drive(true);
        drive(false);
        vertical(false);
        drive(true);
        break;
    case 6:
        drive(false);
        vertical(true);
        break;
    case 7:
        vertical(false);
        drive(true);
        break;
    }
}

int bits(const ActionInput& input, std::string_view action) {
    return int(input.held(action)) + 2 * input.pressed(action) + 4 * input.released(action);
}

struct Row {
    int drive, vertical;
    Vec3 velocity, position;
    char event;
    bool operator==(const Row&) const = default;
};
constexpr std::array<Row, 8> expected{{
    {3, 0, {4, 0, 0}, {.5f, 0, 0}, '-'},
    {1, 6, {5, 0, 0}, {1.125f, 0, 0}, '-'},
    {6, 3, {6, 5, 0}, {1.875f, .625f, 0}, '-'},
    {0, 1, {6, 6, 0}, {2.625f, 1.375f, 0}, 'E'},
    {7, 4, {8, 2, 0}, {3.625f, 1.625f, 0}, 'S'},
    {1, 0, {9, 2, 0}, {4.75f, 1.875f, 0}, 'S'},
    {4, 3, {7, 7, 0}, {5.625f, 2.75f, 0}, 'S'},
    {3, 4, {11, 3, 0}, {7, 3.125f, 0}, 'X'},
}};

struct Capture {
    std::vector<Row> rows;
    char event = '-';

    void observe(Runtime& r) {
        r.onContact = [this](Scene&, const ContactEvent& e) {
            check(event == '-' && e.tick == rows.size() && e.contact.sensor && e.contact.a == 1 &&
                      e.contact.b == 2 && e.contact.normalImpulse == 0,
                  "unique sensor event");
            event = e.phase == ContactPhase::Enter ? 'E' : e.phase == ContactPhase::Stay ? 'S' : 'X';
        };
        r.afterStep = [this](Scene& s, const Tick& t) {
            const auto& body = s.entities.front();
            check(t.index == rows.size() && t.dt == .125 && t.time == rows.size() / 8. &&
                      s.sampleTime == t.time + t.dt,
                  "tick and transient time");
            rows.push_back(
                {bits(t.input, "Drive"), bits(t.input, probe), body.velocity, body.position, event});
            check(rows.size() <= expected.size() && rows.back() == expected[rows.size() - 1],
                  "reference row");
            event = '-';
        };
    }
};

void replay() {
    context = "manual input";
    const auto authored = fixture();
    const auto trace = InputTrace::parse(authored, recording, 8);
    check(trace.size() == 20, "all repeated records counted");
    Scene scene = authored;
    Runtime r;
    Playback player(authored, PlaybackMode::Simulation);
    player.pause(true);
    Capture a, b;
    a.observe(r);
    b.observe(player.runtime());
    for (uint32_t tick = 0; tick < 8; ++tick) {
        inject(r.input, tick);
        inject(player.runtime().input, tick);
        r.step(scene);
        player.step();
    }
    const auto manual = a.rows;
    check(manual.size() == expected.size() && manual == b.rows, "manual Runtime and Playback agree");

    context = "staggered replay";
    r.reset();
    scene = authored;
    player.restart();
    player.pause(true);
    a.rows.clear();
    b.rows.clear();
    // Dispatch indices 0,1,2,0,3,1,... to expose cursor sharing. The
    // consumers have independent held state and independent clocks.
    for (uint32_t i = 0; i < 10; ++i) {
        if (i < 8) {
            trace.apply(r.input, i);
            r.step(scene);
        }
        if (i >= 2) {
            trace.apply(player.runtime().input, i - 2);
            player.step();
        }
    }
    check(a.rows == manual && b.rows == manual, "both delayed consumers match the manual run");
    check(r.time() == 1 && player.time() == 1 && authored.entities.front().position == Vec3{},
          "both clocks complete and authored pose survives");
    trace.apply(r.input, 8);
    check(bits(r.input, "Drive") == 1 && !bits(r.input, probe), "past-end dispatch leaves a hold intact");

    context = "queued replay";
    auto prime = [&](Runtime& target) {
        trace.apply(target.input, 0);
        target.beforeStep = [&target, &trace](Scene&, const Tick& t) {
            // The current snapshot is frozen. Queue the next tick only.
            trace.apply(target.input, uint32_t(t.index + 1));
        };
    };
    r.reset();
    scene = authored;
    player.restart();
    a.rows.clear();
    b.rows.clear();
    prime(r);
    prime(player.runtime());
    check(r.advance(scene, .0625) == 0 && r.advance(scene, .1875) == 2, "partial tick then catch-up");
    const auto work = player.advanceRealtime(.5, 1);
    check(work.ticks == 1 && work.droppedSeconds == .375, "stall discards wall time only");
    player.advance(.125);
    for (int i = 0; i < 3; ++i) {
        r.advance(scene, .25);
        player.advance(.25);
    }
    check(a.rows == manual && b.rows == manual, "catch-up and stalled schedules match every manual row");
    std::cout << "Replay rows " << b.rows.size() << ", final XY " << player.scene().entities[0].position.x
              << " " << player.scene().entities[0].position.y << " m\n";
}

void shortWords() {
    context = "ordered changes";
    auto s = fixture();
    Scene empty;
    Runtime consumer;
    int tested = 0;
    // All words through eight binary writes, starting either up or held.
    // Every actual transition produces an edge once, regardless of repeats.
    for (unsigned length = 0; length <= 8; ++length) {
        for (unsigned word = 0; word < (1u << length); ++word) {
            std::string text = "[";
            for (unsigned i = 0; i < length; ++i) {
                if (i)
                    text += ',';
                text += R"({"tick":0,"action":"Drive","down":)";
                text += (word >> i) & 1u ? "true}" : "false}";
            }
            text += ']';
            const auto trace = InputTrace::parse(s, text, 1);
            check(trace.size() == length, "exact write count");
            for (bool held : {false, true}) {
                consumer.reset();
                consumer.input.set("Drive", held);
                consumer.step(empty); // Consume the setup edge.
                const unsigned history = (word << 1) | unsigned(held);
                const unsigned changes = (history ^ (history >> 1)) & ((1u << length) - 1u);
                const unsigned last = history >> length;
                const int want = int(last) + 2 * bool(changes & word) + 4 * bool(changes & ~word);
                trace.apply(consumer.input, 0);
                check(bits(consumer.input, "Drive") == want, "edge mask");
                consumer.step(empty);
                check(bits(consumer.input, "Drive") == int(last), "only the final hold survives consumption");
                ++tested;
            }
        }
    }
    std::cout << "Ordered same-tick histories " << tested << '\n';
}

void randomAccess() {
    context = "sparse random access";
    constexpr auto end = std::numeric_limits<uint32_t>::max();
    auto s = fixture();
    const auto trace = InputTrace::parse(s, R"([
        {"tick":0,"action":"Drive","down":true},
        {"tick":2147483647,"action":"Drive","down":false},
        {"tick":2147483648,"action":"Élan","down":true},
        {"tick":4294967294,"action":"Drive","down":true},
        {"tick":4294967294,"action":"Drive","down":false}
    ])",
                                         end);
    ActionInput input;
    input.set("Unrelated", true);
    trace.apply(input, end - 2);
    check(!bits(input, "Drive") && !bits(input, probe), "late empty tick synthesizes no history");
    trace.apply(input, end - 1);
    check(bits(input, "Drive") == 6 && !bits(input, probe), "last legal tick dispatches a tap");
    trace.apply(input, end);
    check(bits(input, "Drive") == 6 && bits(input, "Unrelated") == 3,
          "end index leaves pending edges intact");
    input = {};
    trace.apply(input, 0x7fffffffu);
    check(!bits(input, "Drive"), "late release without a preceding press");
    trace.apply(input, 0x80000000u);
    check(bits(input, probe) == 3 && !bits(input, "Drive"), "unsigned comparison across 2^31");
    trace.apply(input, 0);
    check(bits(input, probe) == 3 && bits(input, "Drive") == 3, "backward lookup preserves caller state");
    trace.apply(input, 0x7fffffffu);
    check(bits(input, "Drive") == 6, "same release with caller-supplied hold");
}

void scrambledAccess() {
    context = "full index";
    constexpr uint32_t count = 16384, stride = 1u << 18;
    std::string json = "[";
    for (uint32_t i = 0; i < count; ++i) {
        if (i)
            json += ',';
        const auto tick = i * stride + (stride - 2);
        json += R"({"tick":)" + std::to_string(tick);
        json += (i & 1u) ? R"(,"action":"Drive","down":true})" : R"(,"action":"Élan","down":true})";
    }
    json += ']';
    const auto trace = InputTrace::parse(fixture(), json, std::numeric_limits<uint32_t>::max());
    // The odd multiplier visits every index modulo 2^14 exactly once.
    uint32_t matches = 0;
    for (uint32_t j = 0; j < count; ++j) {
        const uint32_t i = (j * 4051) % count;
        const uint32_t tick = i * stride + (stride - 2);
        ActionInput input;
        trace.apply(input, tick + 1);
        trace.apply(input, tick - 1);
        if (bits(input, "Drive") || bits(input, probe))
            continue;
        trace.apply(input, tick);
        matches += bits(input, "Drive") == (i % 2 ? 3 : 0) && bits(input, probe) == (i % 2 ? 0 : 3);
    }
    check(matches == count && trace.size() == count, "every sparse event and both empty neighbors");
    std::cout << "Scrambled exact lookups with adjacent misses " << matches << "/" << count << '\n';
}

InputTrace detached() {
    Scene s;
    const std::string prefix(60, 'Z');
    s.actions.push_back({128, prefix + "🔬", {}});
    for (uint32_t i = 1; i < 128; ++i)
        s.actions.push_back({i, "A" + std::to_string(i), {}});
    std::string bytes = R"([{"tick":0,"action":")" + prefix + R"(\ud83d\udd2c","down":true},)" +
                        R"({"tick":1,"action":")" + prefix + R"(🔬","down":false}])";
    const auto out = InputTrace::parse(s, bytes, 2);
    std::fill(bytes.begin(), bytes.end(), 'x');
    std::fill(s.actions[0].name.begin(), s.actions[0].name.end(), 'y');
    return out;
}

void ownedNames() {
    context = "UTF-8 and lifetime";
    const auto trace = detached();
    const std::string name = std::string(60, 'Z') + "🔬";
    ActionInput input;
    trace.apply(input, 0);
    check(name.size() == 64 && bits(input, name) == 3, "escaped surrogate pair and last sorted name");
    trace.apply(input, 1);
    check(bits(input, name) == 6, "literal UTF-8 resolves to the same copied name");
    int held = 0;
    const auto before = allocations;
    for (unsigned i = 0; i < 1024; ++i) {
        trace.apply(input, i % 2);
        held += input.held(name);
    }
    const auto added = allocations - before;
    check(held == 512 && !added, "warmed repeated application is allocation free");
    std::cout << "Warmed ordinary allocations in 1024 changes " << added << '\n';
}

void rejects(const Scene& scene, std::string_view json, uint32_t ticks, std::string_view why) {
    try {
        (void)InputTrace::parse(scene, json, ticks);
        check(false, why);
    } catch (const std::runtime_error&) {
        check(true, why);
    }
}

void malformed() {
    context = "malformed recordings";
    const auto s = fixture();
    constexpr struct {
        std::string_view text, reason;
    } bad[] = {{"", "zero bytes"},
               {" ", "whitespace only"},
               {"{}", "object root"},
               {"[null]", "null record"},
               {"[[]]", "nested array"},
               {"[{}]", "empty record"},
               {"[] []", "multiple documents"},
               {"[]\0trailer"sv, "content after embedded NUL"},
               {R"([{"tick":0,"action":"Drive"}])", "missing state"},
               {R"([{"tick":0,"down":true}])", "missing action"},
               {R"([{"action":"Drive","down":true}])", "missing tick"},
               {R"([{"tick":0,"action":"Drive","down":true,"id":1}])", "unknown member"},
               {R"([{"tick":0,"action":"Drive","down":false,"down":true}])", "duplicate state"},
               {R"([{"tick":0,"action":"Drive","down":true,"\u0074ick":0}])", "escaped duplicate member"},
               {R"([{"tick":0,"action":"Drive","down":"true"}])", "string state"},
               {R"([{"tick":0,"action":"Drive","down":1}])", "integer state"},
               {R"([{"tick":0,"action":"Drive","down":{}}])", "nested state"},
               {R"([{"tick":0,"action":1,"down":true}])", "numeric action ID"},
               {R"([{"tick":0,"action":"drive","down":true}])", "case mismatch"},
               {R"([{"tick":0,"action":"Drive\u0000","down":true}])", "NUL in action"},
               {R"([{"tick":0,"action":"E\u0301lan","down":true}])", "different Unicode normalization"},
               {R"([{"tick":0,"action":"\ud83d","down":true}])", "unpaired high surrogate"},
               {"[{\"tick\":0,\"action\":\"\xc0\xaf\",\"down\":true}]", "overlong UTF-8"},
               {R"([{"tick":0,"action":"Drive","down":true},{"tick":1,"action":"Missing","down":false}])",
                "later orphan release"},
               {R"([{"tick":1,"action":"Drive","down":true},{"tick":0,"action":"Élan","down":true}])",
                "decreasing tick on another channel"}};
    for (const auto& item : bad)
        rejects(s, item.text, 8, item.reason);
    for (const std::string token :
         {"-1", "-0", "0.0", "0e0", "true", R"("0")", "8", "4294967296", "18446744073709551616", "1e500"})
        rejects(s, R"([{"tick":)" + token + R"(,"action":"Drive","down":true}])", 8, token);
    check(InputTrace::parse(s, "[]", 0).size() == 0, "empty trace with zero ticks");
    constexpr auto first = R"([{"tick":0,"action":"Drive","down":true}])"sv;
    rejects(s, first, 0, "any event at zero duration");
    rejects(s, R"([{"tick":4294967295,"action":"Drive","down":false}])", std::numeric_limits<uint32_t>::max(),
            "exclusive unsigned upper bound");
    Scene orphan;
    rejects(orphan, first, 1, "scene with no actions");
    orphan.actions = {{1, "Drive", {}}, {2, "Drive", {}}};
    rejects(orphan, first, 1, "ambiguous action name");
    orphan.actions[1] = {1, "Other", {}};
    rejects(orphan, "[]", 1, "duplicate scene action IDs even for an empty trace");
}

void capacity() {
    context = "inclusive capacity";
    const auto s = fixture();
    constexpr std::size_t byteLimit = 1048576, eventLimit = 16384;
    std::string bytes = "\xef\xbb\xbf[]";
    bytes.resize(byteLimit, ' ');
    check(InputTrace::parse(s, bytes, 1).size() == 0, "one MiB including the UTF-8 marker");
    bytes.push_back(' ');
    rejects(s, bytes, 1, "one byte over limit");

    std::string text = "[";
    for (std::size_t i = 1; i < eventLimit; ++i)
        text += R"({"tick":0,"action":"Drive","down":true},)";
    text += R"({"tick":0,"action":"Drive","down":false}])";
    const auto trace = InputTrace::parse(s, text, 1);
    ActionInput input;
    trace.apply(input, 0);
    check(trace.size() == eventLimit && bits(input, "Drive") == 6, "last change at full capacity");
    text.pop_back();
    text += R"(,{"tick":0,"action":"Drive","down":true}])";
    check(text.size() < byteLimit, "event limit test isolated from byte limit");
    rejects(s, text, 1, "one event over limit");
}
} // namespace

int main() {
    try {
        replay();
        shortWords();
        randomAccess();
        scrambledAccess();
        ownedNames();
        malformed();
        capacity();
    } catch (const std::exception& e) {
        ++failures;
        std::cerr << "FAIL " << context << " raised " << e.what() << '\n';
    }
    std::cout << checks << " input trace QA checks and " << failures << " failures\n";
    return failures != 0;
}
