#include "engine/button_devices.hpp"
#include "engine/runtime.hpp"
#ifdef _WIN32
#include <windows.h>
#include <Xinput.h>
#endif
#include <algorithm>
#include <iterator>

namespace meridian {
void ButtonDevices::configure(ActionInput& input, const std::vector<Action>& actions) {
    map_.configure(actions);
    usesPad_ = std::any_of(std::begin(pad), std::end(pad), [&](Button b) { return bound(b.token); });
    reset(input);
}

void ButtonDevices::reset(ActionInput& input) noexcept {
    map_.reset(input);
    sides_ = {};
    slot_ = noPad;
#ifndef _WIN32
    controller_.reset();
#endif
    disconnected_ = false;
    padHeld_ = ignoreUntilUp_ = 0;
}

bool ButtonDevices::routeKey(ActionInput& input, std::string_view token, bool down, bool repeat,
                             int pair, bool right) {
    if (!bound(token))
        return false;
    if (repeat)
        return true;
    if (pair < 0) {
        map_.set(input, token, down);
        return true;
    }
    // Modifier pairs, both Enter keys and keypad navigation each share
    // a logical binding. Only the last physical key up releases it.
    auto& held = sides_[std::size_t(pair)];
    const unsigned side = right ? 2 : 1;
    const auto next = uint8_t(down ? held | side : held & ~side);
    if (bool(next) != bool(held))
        map_.set(input, token, down);
    held = next;
    return true;
}

#ifdef _WIN32
bool ButtonDevices::key(ActionInput& input, unsigned vk, uint32_t flags, bool down) {
    const bool extended = (flags & (1u << 24)) != 0;
    const bool repeat = down && (flags & (1u << 30));
    auto emit = [&](std::string_view token) {
        return routeKey(input, token, down, repeat, -1, false);
    };
    auto pair = [&](int index, std::string_view token, bool right) {
        return routeKey(input, token, down, repeat, index, right);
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
#endif

void ButtonDevices::cancelPad(ActionInput& input) noexcept {
    for (const auto& b : pad)
        if (padHeld_ & b.code)
            map_.cancel(input, b.token);
    slot_ = noPad;
    padHeld_ = ignoreUntilUp_ = 0;
}

void ButtonDevices::poll(ActionInput& input, uint64_t millis, PadReader reader) {
    if (!usesPad_ || (disconnected_ && millis - lastProbe_ < 1000))
        return;
    uint16_t buttons{};
    const auto read = [&](unsigned slot) {
        return reader ? reader(slot, buttons) : readPad(slot, buttons);
    };
#ifdef _WIN32
    static_assert(noPad == XUSER_MAX_COUNT);
    constexpr unsigned slots = noPad;
#else
    // SDL discovers all controllers in one read. An injected reader still
    // exposes four test slots with identical behavior on either platform.
    const unsigned slots = reader ? noPad : 1;
#endif
    const auto previous = slot_;
    if (slot_ != noPad && !read(slot_)) {
        // A still-held keyboard alternative survives a disconnect. The
        // next pad may already be present, so acquire it on this poll.
        cancelPad(input);
    }
    if (slot_ == noPad) {
        for (unsigned i = 0; i < slots; ++i) {
            if ((slots > 1 && i == previous) || !read(i))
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
