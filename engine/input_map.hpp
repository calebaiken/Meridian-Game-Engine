#pragma once
#include "engine/actions.hpp"
#include <array>
#include <cstddef>
#include <span>
#include <string_view>

namespace meridian {
class ActionInput;

inline constexpr std::size_t maxActions = 128;
inline constexpr std::size_t maxActionBindings = 8;
inline constexpr std::size_t maxActionNameBytes = 64;
inline constexpr std::size_t supportedBindingCount = 59;

[[nodiscard]] std::span<const std::string_view> supportedBindings() noexcept;
// Throws std::runtime_error on invalid action IDs, names or bindings.
void validateActions(const std::vector<Action>&);

// Pair each map with one ActionInput. Send one logical state per binding.
// Reconfigure between ticks, then reset the paired input before resuming.
class InputMap {
  public:
    // Owns a snapshot. A failed configuration preserves the old layout and holds.
    void configure(const std::vector<Action>&);
    [[nodiscard]] bool bound(std::string_view binding) const noexcept;
    // Repeats and unrecognized or unbound events are ignored.
    void set(ActionInput&, std::string_view binding, bool down);
    // A lost physical device cannot report a release. Cancel only actions
    // that would otherwise stay down on the missing binding alone.
    void cancel(ActionInput&, std::string_view binding) noexcept;
    // Clear all holds and queued edges silently, retaining the warmed layout.
    void reset(ActionInput&) noexcept;

  private:
    struct Target {
        std::string name;
        uint64_t alternatives;
    };
    std::vector<Target> targets_;
    // Each physical button owns the half-open range of target IDs between
    // adjacent offsets. These are compact internal indices, not scene IDs.
    std::array<uint16_t, supportedBindingCount + 1> offsets_{};
    std::vector<uint8_t> routes_;
    uint64_t held_ = 0;
};
} // namespace meridian
