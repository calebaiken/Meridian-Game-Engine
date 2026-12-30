#include "engine/button_devices.hpp"
#include "engine/runtime.hpp"
#include <windows.h>
#include <Xinput.h>
#include <algorithm>

namespace meridian {
namespace {
struct Button {
    unsigned code;
    std::string_view token;
};
constexpr Button pad[] = {{XINPUT_GAMEPAD_A, "PadA"},
                          {XINPUT_GAMEPAD_B, "PadB"},
                          {XINPUT_GAMEPAD_X, "PadX"},
                          {XINPUT_GAMEPAD_Y, "PadY"},
                          {XINPUT_GAMEPAD_DPAD_UP, "PadUp"},
                          {XINPUT_GAMEPAD_DPAD_DOWN, "PadDown"},
                          {XINPUT_GAMEPAD_DPAD_LEFT, "PadLeft"},
                          {XINPUT_GAMEPAD_DPAD_RIGHT, "PadRight"},
                          {XINPUT_GAMEPAD_LEFT_SHOULDER, "PadLB"},
                          {XINPUT_GAMEPAD_RIGHT_SHOULDER, "PadRB"},
                          {XINPUT_GAMEPAD_START, "PadStart"},
                          {XINPUT_GAMEPAD_BACK, "PadBack"}};
static_assert(XUSER_MAX_COUNT == 4);
} // namespace

void ButtonDevices::configure(ActionInput& input, const std::vector<Action>& actions) {
    map_.configure(actions);
    usesPad_ = std::any_of(std::begin(pad), std::end(pad), [&](Button b) { return bound(b.token); });
    reset(input);
}

void ButtonDevices::reset(ActionInput& input) noexcept {
    map_.reset(input);
    sides_ = {};
    slot_ = XUSER_MAX_COUNT;
    disconnected_ = false;
    padHeld_ = ignoreUntilUp_ = 0;
}

bool ButtonDevices::key(ActionInput& input, unsigned vk, uint32_t flags, bool down) {
    const bool extended = (flags & (1u << 24)) != 0;
    const bool repeat = down && (flags & (1u << 30));
    auto emit = [&](std::string_view token) {
        if (!bound(token))
            return false;
        if (!repeat)
            map_.set(input, token, down);
        return true;
    };
    // Modifier pairs, both Enter keys and keypad navigation each share
    // a logical binding. Only the last physical key up releases it.
    auto pair = [&](int index, std::string_view token, bool right) {
        if (!bound(token))
            return false;
        auto& held = sides_[index];
        const unsigned side = right ? 2 : 1;
        if (!repeat) {
            const auto next = uint8_t(down ? held | side : held & ~side);
            if (bool(next) != bool(held))
                map_.set(input, token, down);
            held = next;
        }
        return true;
    };
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        const char letter = char(vk);
        return emit(std::string_view(&letter, 1));
    }
    switch (vk) {
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
        return pair(0, "Shift", vk == VK_RSHIFT || (vk == VK_SHIFT && ((flags >> 16) & 255) == 0x36));
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
        return pair(1, "Ctrl", vk == VK_RCONTROL || (vk == VK_CONTROL && extended));
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
        return pair(2, "Alt", vk == VK_RMENU || (vk == VK_MENU && extended));
    case VK_RETURN:
        return pair(3, "Enter", extended);
    case VK_LEFT:
        return pair(4, "Left", extended);
    case VK_RIGHT:
        return pair(5, "Right", extended);
    case VK_UP:
        return pair(6, "Up", extended);
    case VK_DOWN:
        return pair(7, "Down", extended);
    case VK_SPACE:
        return emit("Space");
    case VK_TAB:
        return emit("Tab");
    case VK_BACK:
        return emit("Backspace");
    default:
        return false;
    }
}

bool ButtonDevices::readPad(unsigned slot, uint16_t& buttons) {
    XINPUT_STATE state{};
    if (XInputGetState(slot, &state) != ERROR_SUCCESS)
        return false;
    buttons = state.Gamepad.wButtons;
    return true;
}

void ButtonDevices::poll(ActionInput& input, uint64_t millis, PadReader reader) {
    if (!usesPad_ || (disconnected_ && millis - lastProbe_ < 1000))
        return;
    uint16_t buttons{};
    const auto previous = slot_;
    if (slot_ != XUSER_MAX_COUNT && !reader(slot_, buttons)) {
        // A still-held keyboard alternative survives a disconnect. The
        // next pad may already be present, so acquire it on this poll.
        for (const auto& b : pad)
            if (padHeld_ & b.code)
                map_.cancel(input, b.token);
        slot_ = XUSER_MAX_COUNT;
        padHeld_ = ignoreUntilUp_ = 0;
    }
    if (slot_ == XUSER_MAX_COUNT) {
        for (unsigned i = 0; i < XUSER_MAX_COUNT; ++i) {
            if (i == previous || !reader(i, buttons))
                continue;
            slot_ = i;
            disconnected_ = false;
            ignoreUntilUp_ = buttons;
            return;
        }
        lastProbe_ = millis;
        disconnected_ = true;
        return;
    }
    ignoreUntilUp_ &= buttons;
    const auto next = uint16_t(buttons & ~ignoreUntilUp_);
    if (next == padHeld_)
        return;
    // A single controller sample is atomic. Press the new alternatives first
    // so swapping two bindings of the same action cannot fabricate an edge.
    for (const auto& b : pad)
        if (next & ~padHeld_ & b.code)
            map_.set(input, b.token, true);
    for (const auto& b : pad)
        if (padHeld_ & ~next & b.code)
            map_.set(input, b.token, false);
    padHeld_ = next;
}
} // namespace meridian
