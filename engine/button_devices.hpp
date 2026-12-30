#pragma once
#include "engine/input_map.hpp"
#ifndef _WIN32
#include <memory>
struct SDL_KeyboardEvent;
struct _SDL_GameController;
union SDL_Event;
#endif

namespace meridian {
// One foreground window. Only that window's messages and the first available
// controller can feed its simulation. No global keyboard state is sampled.
class ButtonDevices {
  public:
    using PadReader = bool (*)(unsigned slot, uint16_t& buttons);
    void configure(ActionInput&, const std::vector<Action>&);
    void reset(ActionInput&) noexcept;
    void devicesChanged() noexcept { disconnected_ = false; }
    [[nodiscard]] bool bound(std::string_view token) const noexcept { return map_.bound(token); }
    [[nodiscard]] bool usesPad() const noexcept { return usesPad_; }
    // Native key parameters. Key repeats are consumed but never re-arm
    // an input that was held across a loss of focus.
    [[nodiscard]] bool key(ActionInput&, unsigned virtualKey, uint32_t flags, bool down);
#ifndef _WIN32
    [[nodiscard]] static uint32_t keyFlags(const SDL_KeyboardEvent&) noexcept;
    [[nodiscard]] bool key(ActionInput&, const SDL_KeyboardEvent&);
    void deviceEvent(ActionInput&, const SDL_Event&) noexcept;
#endif
    // Supply monotonic milliseconds. A test host can supply a deterministic
    // pad reader without sending any input to the operating system.
    void poll(ActionInput&, uint64_t millis, PadReader reader = nullptr);

  private:
    // The reader format follows the XInput bit assignments on both platforms.
    struct Button {
        uint16_t code;
        std::string_view token;
    };
    static constexpr Button pad[] = {
        {0x1000, "PadA"},    {0x2000, "PadB"},     {0x4000, "PadX"},     {0x8000, "PadY"},
        {0x0001, "PadUp"},   {0x0002, "PadDown"},  {0x0004, "PadLeft"},  {0x0008, "PadRight"},
        {0x0100, "PadLB"},   {0x0200, "PadRB"},    {0x0010, "PadStart"}, {0x0020, "PadBack"}};
    static constexpr unsigned noPad = 4;
    bool routeKey(ActionInput&, std::string_view token, bool down, bool repeat, int pair, bool right);
    bool readPad(unsigned slot, uint16_t& buttons);
    void cancelPad(ActionInput&) noexcept;
#ifndef _WIN32
    struct CloseController {
        void operator()(_SDL_GameController*) const noexcept;
    };
    std::unique_ptr<_SDL_GameController, CloseController> controller_;
#endif
    InputMap map_;
    std::array<uint8_t, 8> sides_{};
    bool usesPad_ = false;
    unsigned slot_ = noPad;
    uint64_t lastProbe_ = 0;
    bool disconnected_ = false;
    uint16_t padHeld_ = 0, ignoreUntilUp_ = 0;
};
} // namespace meridian
