#include "engine/input_trace.hpp"
#include "engine/files.hpp"
#include "engine/input_map.hpp"
#include "engine/runtime.hpp"
#include "vendor/json.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace meridian {
static_assert(maxActions - 1 <= std::numeric_limits<uint8_t>::max());

// SAX preserves duplicate keys, including differently escaped spellings.
// Refuse nesting as it arrives and keep only the current event under construction.
struct InputTrace::Reader final : nlohmann::json::json_sax_t {
    enum Field : unsigned { none = 0, tick = 1, action = 2, down = 4 };
    InputTrace& trace;
    uint32_t ticks;
    bool array = false, object = false;
    Field field = none;
    unsigned seen = 0;
    Event event{};

    Reader(InputTrace& output, uint32_t duration) : trace(output), ticks(duration) {}

    [[noreturn]] void reject(const char* why) const {
        throw std::runtime_error("Input trace event " + std::to_string(trace.size() + 1) + " " + why);
    }
    [[noreturn]] void wrongType() const {
        reject("requires an unsigned integer tick, an action name and a boolean down");
    }
    bool start_array(std::size_t) override {
        if (array)
            reject("cannot contain a nested array");
        array = true;
        return true;
    }
    bool end_array() override { return true; }
    bool start_object(std::size_t) override {
        if (!array || object)
            reject("must be a flat object in the root array");
        if (trace.size() >= maxEvents)
            reject("exceeds the limit of 16384 events");
        object = true;
        seen = 0;
        return true;
    }
    bool key(string_t& name) override {
        if (name == "tick")
            field = tick;
        else if (name == "action")
            field = action;
        else if (name == "down")
            field = down;
        else
            reject("has an unknown key");
        if (seen & field)
            reject("has a duplicate key");
        seen |= field;
        return true;
    }
    void expect(Field expected) {
        if (field != expected)
            wrongType();
        field = none;
    }
    bool number_unsigned(number_unsigned_t value) override {
        expect(tick);
        if (value >= ticks)
            reject("has a tick outside the requested run");
        if (!trace.events_.empty() && value < trace.events_.back().tick)
            reject("precedes the previous event");
        event.tick = uint32_t(value);
        return true;
    }
    bool string(string_t& name) override {
        expect(action);
        const auto& names = trace.names_;
        const auto it = std::lower_bound(names.begin(), names.end(), name);
        if (it == names.end() || *it != name)
            reject("references an unknown action");
        event.action = uint8_t(it - names.begin());
        return true;
    }
    bool boolean(bool value) override {
        expect(down);
        event.down = value;
        return true;
    }
    bool end_object() override {
        if (seen != (tick | action | down))
            reject("is missing tick, action or down");
        trace.events_.push_back(event);
        object = false;
        return true;
    }
    bool null() override { wrongType(); }
    bool binary(binary_t&) override { wrongType(); }
    bool number_integer(number_integer_t) override { wrongType(); }
    bool number_float(number_float_t, const string_t&) override { wrongType(); }
    bool parse_error(std::size_t byte, const std::string&, const nlohmann::json::exception&) override {
        throw std::runtime_error("Invalid input trace JSON at byte " + std::to_string(byte));
    }
};

InputTrace InputTrace::load(const Scene& scene, const std::string& path, uint32_t ticks) {
    const auto bytes = readBytes(path, maxBytes);
    return parse(scene, {reinterpret_cast<const char*>(bytes.data()), bytes.size()}, ticks);
}

InputTrace InputTrace::parse(const Scene& scene, std::string_view jsonText, uint32_t ticks) {
    if (jsonText.empty() || jsonText.size() > maxBytes)
        throw std::runtime_error("Input trace must contain 1 to 1048576 bytes");
    // The JSON lexer treats a raw zero byte as end of input, even with an
    // explicit end iterator. Reject hidden trailing bytes before parsing.
    if (jsonText.find('\0') != jsonText.npos)
        throw std::runtime_error("Input trace contains a raw NUL byte");
    validateActions(scene.actions);
    InputTrace trace;
    trace.names_.reserve(scene.actions.size());
    for (const auto& a : scene.actions)
        trace.names_.push_back(a.name);
    std::sort(trace.names_.begin(), trace.names_.end());
    Reader reader(trace, ticks);
    if (!nlohmann::json::sax_parse(jsonText.begin(), jsonText.end(), &reader))
        throw std::runtime_error("Invalid input trace");
    return trace;
}

void InputTrace::apply(ActionInput& input, uint32_t tick) const {
    if (events_.empty() || tick < events_.front().tick || tick > events_.back().tick)
        return;
    auto it = std::lower_bound(events_.begin(), events_.end(), tick,
                               [](const Event& event, uint32_t t) { return event.tick < t; });
    for (; it != events_.end() && it->tick == tick; ++it)
        input.set(names_[it->action], it->down);
}
} // namespace meridian
