#include "engine/input_trace.hpp"
#include "engine/files.hpp"
#include "engine/runtime.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
using namespace meridian;
using std::string;
using std::string_view;
static_assert(InputTrace::maxBytes == 1048576 && InputTrace::maxEvents == 16384);
int checks = 0;
void check(bool pass, const char* why) {
    ++checks;
    if (!pass)
        throw std::runtime_error(why);
}
void reject(auto&& run, const char* why) {
    try {
        run();
    } catch (const std::runtime_error&) {
        ++checks;
        return;
    }
    throw std::runtime_error(why);
}

Scene fixture() {
    Scene s;
    s.physics.hz = 8;
    s.physics.gravity = {};
    s.physics.damping = 0;
    s.actions = {{17, "Thrust", {}}, {7, "Δ", {}}};
    auto& e = s.entities.emplace_back();
    e.id = 1;
    e.body = Body::Dynamic;
    e.size = {16, 16, 16};
    e.responses = {{17, ResponseKind::Accelerate, {8, 0, 0}},
                   {17, ResponseKind::OnPress, {0, 2, 0}},
                   {17, ResponseKind::OnRelease, {0, -1, 0}},
                   {7, ResponseKind::OnPress, {0, 0, 3}}};
    return s;
}

void replay() {
    const auto seed = fixture();
    const auto trace = InputTrace::parse(seed, R"([
        {"tick":0,"action":"Thrust","down":true},
        {"tick":0,"action":"Thrust","down":true},
        {"action":"\u0394","down":true,"tick":1},
        {"tick":1,"action":"Δ","\u0064own":false},
        {"tick":2,"action":"Thrust","down":false},
        {"tick":2,"action":"Thrust","down":true},
        {"tick":4,"action":"Thrust","down":false}
    ])",
                                         6);
    check(trace.size() == 7, "coalesced stored events");
    constexpr std::array<Vec3, 6> velocity{
        {{1, 2, 0}, {2, 2, 3}, {3, 3, 3}, {4, 3, 3}, {4, 2, 3}, {4, 2, 3}}};
    constexpr std::array<Vec3, 6> position{{{.125f, .25f, 0},
                                            {.375f, .5f, .375f},
                                            {.75f, .875f, .75f},
                                            {1.25f, 1.25f, 1.125f},
                                            {1.75f, 1.5f, 1.5f},
                                            {2.25f, 1.75f, 1.875f}}};
    for (int pass = 0; pass < 2; ++pass) {
        Runtime r;
        auto s = seed;
        for (uint32_t i = 0; i < velocity.size(); ++i) {
            trace.apply(r.input, i);
            if (i == 1)
                check(!r.input.held("Δ") && r.input.pressed("Δ") && r.input.released("Δ"),
                      "same-tick tap lost an edge");
            r.step(s);
            check(s.entities.front().velocity == velocity[i] && s.entities.front().position == position[i],
                  "replay motion diverged");
        }
    }
    ActionInput independent;
    trace.apply(independent, 3);
    check(!independent.held("Thrust"), "random access reconstructed skipped state");
    trace.apply(independent, 2);
    check(independent.held("Thrust") && independent.pressed("Thrust") && !independent.released("Thrust"),
          "same-tick input order");
    trace.apply(independent, 50);
    check(independent.held("Thrust"), "out-of-run call modified input");
}

void malformed() {
    const auto s = fixture();
    check(!InputTrace::parse(s, "[]", 0).size(), "empty run");
    check(!InputTrace::parse(s, string_view("[]tail", 2), 0).size(), "read past supplied text extent");
    const auto bad = [&](string_view text) {
        reject([&] { (void)InputTrace::parse(s, text, UINT32_MAX); }, "malformed trace accepted");
    };
    for (auto text : {"",
                      "  ",
                      "{}",
                      "true",
                      "[[]]",
                      "[{}]",
                      "[null]",
                      "[] trailing",
                      "[] []",
                      "[/*x*/]",
                      R"([{"tick":0,"action":"Thrust","down":true},])",
                      R"([{"tick":0,"action":"Thrust","down":true,"extra":1}])",
                      R"([{"tick":0,"tick":1,"action":"Thrust","down":true}])",
                      R"([{"tick":0,"action":"Thrust","down":true,"d\u006fwn":true}])",
                      R"([{"tick":0,"action":"Thrust","action":"Thrust","down":true}])",
                      R"([{"tick":0,"action":"Thrust"}])",
                      R"([{"tick":0,"action":"Thrust","down":1}])",
                      R"([{"tick":0,"action":"Thrust","down":"false"}])",
                      R"([{"tick":0,"action":{"name":"Thrust"},"down":true}])",
                      R"([{"tick":0,"action":"thrust","down":true}])",
                      R"([{"tick":0,"action":"\uD800","down":true}])",
                      R"([{"tick":0,"action":"Thrust\u0000","down":true}])",
                      R"([{"tick":1,"action":"Δ","down":true},{"tick":0,"action":"Δ","down":false}])"})
        bad(text);
    for (auto value : {"-0", "-1", "+1", "01", "0.0", "1e0", "true", "null", "\"1\"", "[]", "4294967295",
                       "18446744073709551616", "1e99999"})
        bad(string(R"([{"tick":)") + value + R"(,"action":"Δ","down":true}])");
    bad(string_view("[]\0[]", 5));
    bad(string(50000, '[') + string(50000, ']'));
    constexpr auto first = R"([{"tick":0,"action":"Thrust","down":true}])";
    reject([&] { (void)InputTrace::parse(s, first, 0); }, "event at excluded end");
    auto invalid = s;
    invalid.actions[0].name = invalid.actions[1].name;
    reject([&] { (void)InputTrace::parse(invalid, "[]", 0); }, "ambiguous scene names");
}

void sparse() {
    const string name(64, 'z');
    const auto trace = [&] {
        auto s = fixture();
        s.actions.insert(s.actions.begin(), Action{3, name, {}});
        for (uint32_t i = 3; i < 128; ++i)
            s.actions.push_back({1000 + i, std::to_string(i), {}});
        const auto text = string(R"([{"tick":4294967294,"action":")") + name + R"(","down":true}])";
        return InputTrace::parse(s, text, UINT32_MAX);
    }();
    ActionInput input;
    trace.apply(input, UINT32_MAX);
    check(!input.held(name), "tick overflow");
    trace.apply(input, UINT32_MAX - 1);
    check(input.held(name), "last valid tick or independent name ownership");
}

// Publish each file exclusively, then remove only this fixture's own output.
struct TraceFile {
    fs::path path;
    explicit TraceFile(string_view bytes) {
        static unsigned serial = 0;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto stem = "meridian-trace-Δ-" + std::to_string(stamp) + "-" + std::to_string(++serial);
        path = fs::temp_directory_path() / nativePath(stem + ".json");
        publish(path, bytes.data(), bytes.size());
    }
    ~TraceFile() {
        std::error_code ec;
        fs::remove(path, ec);
    }
    string name() const { return utf8(path.native()); }
};

void files() {
    const auto s = fixture();
    string source = "\xEF\xBB\xBF"
                    R"([{"tick":0,"action":"Δ","down":true}])";
    source.resize(InputTrace::maxBytes, ' ');
    const auto trace = InputTrace::load(s, TraceFile(source).name(), 1);
    ActionInput input;
    trace.apply(input, 0);
    check(trace.size() == 1 && input.held("Δ"), "UTF-8 file or inclusive byte boundary");
    source += ' ';
    reject([&] { (void)InputTrace::parse(s, source, 1); }, "oversized text");
    const auto badFile = [&](string_view text) {
        const TraceFile file(text);
        reject([&] { (void)InputTrace::load(s, file.name(), 1); }, "malformed file accepted");
    };
    badFile(source);
    badFile("");
    badFile(string_view("[]\0[]", 5));
    badFile("[{\"tick\":0,\"action\":\"\xC0\x80\",\"down\":true}]");
}

string script(std::size_t count, uint32_t stride) {
    string text = "[";
    text.reserve(count * 48);
    for (std::size_t i = 0; i < count; ++i) {
        if (i)
            text.push_back(',');
        text += R"({"tick":)";
        text += std::to_string(i * stride);
        text += R"(,"action":"Thrust","down":)";
        text += (i & 1) ? "false}" : "true}";
    }
    text.push_back(']');
    return text;
}

void limits(bool measure) {
    const auto s = fixture();
    const auto excessive = script(InputTrace::maxEvents + 1, 0);
    check(excessive.size() < InputTrace::maxBytes, "event budget fixture exceeded byte limit");
    reject([&] { (void)InputTrace::parse(s, excessive, 1); }, "too many events");
    for (uint32_t stride : {0u, 4u}) {
        const uint32_t ticks = stride ? uint32_t(InputTrace::maxEvents) * stride : 1;
        const auto trace = InputTrace::parse(s, script(InputTrace::maxEvents, stride), ticks);
        check(trace.size() == InputTrace::maxEvents, "event limit excluded");
        ActionInput input;
        for (uint32_t i = 0; i < ticks; ++i) {
            trace.apply(input, i);
            const bool expected = stride && (i / stride) % 2 == 0;
            if (input.held("Thrust") != expected)
                throw std::runtime_error("dense or sparse dispatch missed a transition");
        }
        check(input.pressed("Thrust") && input.released("Thrust"), "transition batch lost edges");
        if (!measure)
            continue;
        std::array<double, 7> ns{};
        for (auto& sample : ns) {
            const auto start = std::chrono::steady_clock::now();
            for (uint32_t i = 0; i < ticks; ++i)
                trace.apply(input, i);
            sample =
                std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
        }
        std::sort(ns.begin(), ns.end());
        std::cout << trace.size() << " events over " << ticks << " ticks, median " << ns[3] / 1e6
                  << " ms per pass, " << ns[3] / ticks << " ns per tick\n";
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        replay();
        malformed();
        sparse();
        files();
        limits(argc == 2 && string_view(argv[1]) == "--bench");
        std::cout << checks << " input trace checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Input trace test failed. " << e.what() << '\n';
        return 1;
    }
}
