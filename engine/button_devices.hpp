#pragma once
#include "engine/input_map.hpp"

namespace meridian {
// One foreground window. Only that window's messages and the first available
// XInput pad can feed its simulation. No global keyboard state is sampled.
class ButtonDevices {
  public:
    using PadReader = bool (*)(unsigned slot, uint16_t& buttons);
    void configure(ActionInput&, const std::vector<Action>&);
    void reset(ActionInput&) noexcept;
    void devicesChanged() noexcept { disconnected_ = false; }
    [[nodiscard]] bool bound(std::string_view token) const noexcept { return map_.bound(token); }
    [[nodiscard]] bool usesPad() const noexcept { return usesPad_; }
    // Native Win32 key parameters. Key repeats are consumed but never re-arm
    // an input that was held across a loss of focus.
    [[nodiscard]] bool key(ActionInput&, unsigned virtualKey, uint32_t flags, bool down);
    // Supply monotonic milliseconds. A test host can supply a deterministic
    // pad reader without sending any input to the operating system.
    void poll(ActionInput&, uint64_t millis, PadReader reader = readPad);

  private:
    InputMap map_;
    std::array<uint8_t, 8> sides_{};
    bool usesPad_ = false;
    unsigned slot_ = 4;
    uint64_t lastProbe_ = 0;
    bool disconnected_ = false;
    uint16_t padHeld_ = 0, ignoreUntilUp_ = 0;
    static bool readPad(unsigned slot, uint16_t& buttons);
};
} // namespace meridian
