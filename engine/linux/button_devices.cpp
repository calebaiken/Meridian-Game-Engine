#include "engine/button_devices.hpp"
#include <SDL.h>
#include <iterator>

namespace meridian {
namespace {
constexpr uint32_t repeated = 1, numLock = 2;
} // namespace

uint32_t ButtonDevices::keyFlags(const SDL_KeyboardEvent& event) noexcept {
    return (event.repeat ? repeated : 0u) | (event.keysym.mod & KMOD_NUM ? numLock : 0u);
}

bool ButtonDevices::key(ActionInput& input, const SDL_KeyboardEvent& event) {
    if (event.type != SDL_KEYDOWN && event.type != SDL_KEYUP)
        return false;
    return key(input, unsigned(event.keysym.sym), keyFlags(event), event.type == SDL_KEYDOWN);
}

bool ButtonDevices::key(ActionInput& input, unsigned code, uint32_t flags, bool down) {
    auto send = [&](std::string_view token, int pair = -1, bool right = false) {
        return routeKey(input, token, down, down && (flags & repeated), pair, right);
    };
    // Bind the character on the user's layout, not the physical US scancode.
    if ((code >= SDLK_a && code <= SDLK_z) || (code >= SDLK_0 && code <= SDLK_9)) {
        const char letter = char(code >= SDLK_a ? code - SDLK_a + 'A' : code);
        return send(std::string_view(&letter, 1));
    }
    // A Num Lock change during a keypad hold must still allow its release.
    auto arrow = [&](std::string_view token, int pair, bool keypad) {
        if (keypad && down && (flags & numLock) && !(sides_[std::size_t(pair)] & 2))
            return false;
        return send(token, pair, keypad);
    };
    switch (code) {
    case SDLK_LSHIFT:
    case SDLK_RSHIFT:
        return send("Shift", 0, code == SDLK_RSHIFT);
    case SDLK_LCTRL:
    case SDLK_RCTRL:
        return send("Ctrl", 1, code == SDLK_RCTRL);
    case SDLK_LALT:
    case SDLK_RALT:
        return send("Alt", 2, code == SDLK_RALT);
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
        return send("Enter", 3, code == SDLK_KP_ENTER);
    case SDLK_LEFT:
    case SDLK_KP_4:
        return arrow("Left", 4, code == SDLK_KP_4);
    case SDLK_RIGHT:
    case SDLK_KP_6:
        return arrow("Right", 5, code == SDLK_KP_6);
    case SDLK_UP:
    case SDLK_KP_8:
        return arrow("Up", 6, code == SDLK_KP_8);
    case SDLK_DOWN:
    case SDLK_KP_2:
        return arrow("Down", 7, code == SDLK_KP_2);
    case SDLK_SPACE:
        return send("Space");
    case SDLK_TAB:
        return send("Tab");
    case SDLK_BACKSPACE:
        return send("Backspace");
    default:
        return false;
    }
}

void ButtonDevices::CloseController::operator()(SDL_GameController* device) const noexcept {
    SDL_GameControllerClose(device);
}

void ButtonDevices::deviceEvent(ActionInput& input, const SDL_Event& event) noexcept {
    if (event.type == SDL_KEYMAPCHANGED) {
        // The matching key-up can carry a different symbol in the new layout.
        // Cancel keyboard holds silently, preserving any controller alternatives.
        for (auto token : supportedBindings())
            if (!token.starts_with("Pad"))
                map_.cancel(input, token);
        sides_ = {};
    } else if (event.type == SDL_CONTROLLERDEVICEREMAPPED) {
        if (controller_ &&
            SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(controller_.get())) == event.cdevice.which) {
            // Keep this handle. The next poll reads its new mapping as the
            // baseline, so physically held buttons must go neutral to rearm.
            cancelPad(input);
        }
        devicesChanged();
    } else if (event.type == SDL_CONTROLLERDEVICEADDED || event.type == SDL_CONTROLLERDEVICEREMOVED) {
        devicesChanged();
    }
}

bool ButtonDevices::readPad(unsigned, uint16_t& buttons) {
    // SDL joystick indices can change during hotplug. Retain the open handle
    // until it detaches, then let poll cancel the old holds before reacquiring.
    if (!controller_) {
        if (!SDL_WasInit(SDL_INIT_GAMECONTROLLER))
            return false;
        const int count = SDL_NumJoysticks();
        for (int i = 0; i < count && !controller_; ++i)
            if (SDL_IsGameController(i))
                controller_.reset(SDL_GameControllerOpen(i));
        if (!controller_)
            return false;
    }
    // Keep the same digital masks as the common pad reader and deterministic tests.
    constexpr SDL_GameControllerButton mapping[] = {
        SDL_CONTROLLER_BUTTON_A,            SDL_CONTROLLER_BUTTON_B,
        SDL_CONTROLLER_BUTTON_X,            SDL_CONTROLLER_BUTTON_Y,
        SDL_CONTROLLER_BUTTON_DPAD_UP,      SDL_CONTROLLER_BUTTON_DPAD_DOWN,
        SDL_CONTROLLER_BUTTON_DPAD_LEFT,    SDL_CONTROLLER_BUTTON_DPAD_RIGHT,
        SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
        SDL_CONTROLLER_BUTTON_START,        SDL_CONTROLLER_BUTTON_BACK};
    static_assert(std::size(mapping) == std::size(pad));
    buttons = 0;
    for (std::size_t i = 0; i < std::size(mapping); ++i)
        if (SDL_GameControllerGetButton(controller_.get(), mapping[i]))
            buttons |= pad[i].code;
    // Check after taking the sample. A removal during a read must cancel
    // the action instead of reporting an apparent release of every button.
    if (!SDL_GameControllerGetAttached(controller_.get())) {
        controller_.reset();
        return false;
    }
    return true;
}
} // namespace meridian
