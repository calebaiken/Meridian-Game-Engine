#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace meridian {
class ActionInput;
struct Scene;

// An immutable sequence of named digital changes. The trace owns its names
// and keeps no references to the original scene, input text or live device.
class InputTrace {
  public:
    static constexpr std::size_t maxBytes = 1u << 20;
    static constexpr std::size_t maxEvents = 16384;

    [[nodiscard]] static InputTrace load(const Scene&, const std::string& path, uint32_t ticks);
    [[nodiscard]] static InputTrace parse(const Scene&, std::string_view jsonText, uint32_t ticks);
    [[nodiscard]] std::size_t size() const noexcept { return events_.size(); }

    // Send only this tick's changes, in file order, before Runtime::step.
    // The caller owns held state. Skipping ticks does not reconstruct it.
    void apply(ActionInput&, uint32_t tick) const;

  private:
    struct Event {
        uint32_t tick;
        uint8_t action;
        bool down;
    };
    struct Reader;
    std::vector<std::string> names_;
    std::vector<Event> events_;
};
} // namespace meridian
