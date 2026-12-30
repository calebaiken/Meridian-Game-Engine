// No window or GPU. Route SDL keyboard events and a real virtual joystick
// through the same device map as the Linux editor and player.
#include "engine/button_devices.hpp"
#include "engine/runtime.hpp"
#include <SDL.h>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace meridian;
unsigned checks = 0;
void check(bool condition, const std::string& label) {
    if (!condition)
        throw std::runtime_error(label);
    ++checks;
}
void sdl(bool result, const char* action) {
    if (!result)
        throw std::runtime_error(std::string(action) + ": " + SDL_GetError());
}

struct Host {
    Runtime runtime;
    Scene scene;
    ButtonDevices devices;
    ActionInput& input = runtime.input;
    uint64_t time = 0;
    Host() {
        std::vector<Action> actions;
        for (auto name : supportedBindings())
            actions.push_back({uint32_t(actions.size() + 1), std::string(name), {std::string(name)}});
        actions.push_back({100, "Either", {"A", "PadA"}});
        devices.configure(input, actions);
    }
    bool key(SDL_Keycode code, bool down, bool repeat = false, Uint16 mods = 0) {
        SDL_KeyboardEvent event{};
        event.type = down ? SDL_KEYDOWN : SDL_KEYUP;
        event.state = down ? SDL_PRESSED : SDL_RELEASED;
        event.repeat = repeat;
        event.keysym.sym = code;
        event.keysym.mod = mods;
        return devices.key(input, event);
    }
    void tick() { runtime.step(scene); }
    void poll() {
        SDL_GameControllerUpdate();
        devices.poll(input, ++time);
    }
    bool quiet(std::string_view name) const {
        return !input.held(name) && !input.pressed(name) && !input.released(name);
    }
    bool held(std::string_view name) const {
        return input.held(name) && !input.pressed(name) && !input.released(name);
    }
    void isolated(std::string_view name, bool down) const {
        for (auto token : supportedBindings())
            if (token != name && !quiet(token))
                throw std::runtime_error("Unexpected active binding " + std::string(token));
        check(input.held(name) == down && input.pressed(name) == down && input.released(name) != down,
              std::string(name) + (down ? " press" : " release"));
    }
};

void keyboard(Host& h) {
    auto probe = [&](SDL_Keycode code, const std::string& token, SDL_Keycode other = SDLK_UNKNOWN) {
        check(h.key(code, true), token + " consumed");
        h.isolated(token, true);
        h.tick();
        check(h.key(code, true, true) && h.held(token), token + " repeat ignored");
        if (other != SDLK_UNKNOWN) {
            check(h.key(other, true) && h.key(code, false) && h.held(token),
                  token + " stays held on the second physical key");
            code = other;
        }
        check(h.key(code, false), token + " release consumed");
        h.isolated(token, false);
        h.tick();
    };
    for (int i = 0; i < 26; ++i)
        probe(SDLK_a + i, std::string(1, char('A' + i)));
    for (int i = 0; i < 10; ++i)
        probe(SDLK_0 + i, std::to_string(i));
    probe(SDLK_SPACE, "Space");
    probe(SDLK_TAB, "Tab");
    probe(SDLK_BACKSPACE, "Backspace");
    probe(SDLK_LSHIFT, "Shift", SDLK_RSHIFT);
    probe(SDLK_LCTRL, "Ctrl", SDLK_RCTRL);
    probe(SDLK_LALT, "Alt", SDLK_RALT);
    probe(SDLK_RETURN, "Enter", SDLK_KP_ENTER);
    probe(SDLK_LEFT, "Left", SDLK_KP_4);
    probe(SDLK_RIGHT, "Right", SDLK_KP_6);
    probe(SDLK_UP, "Up", SDLK_KP_8);
    probe(SDLK_DOWN, "Down", SDLK_KP_2);
    check(!h.key(SDLK_ESCAPE, true) && !h.key(SDLK_F6, true) && !h.key(SDLK_F7, true),
          "Transport keys stay available to the host");
    check(!h.key(SDLK_KP_4, true, false, KMOD_NUM) && h.quiet("Left"),
          "Num Lock excludes keypad navigation");
    check(h.key(SDLK_KP_4, true) && h.key(SDLK_KP_4, false, false, KMOD_NUM) && h.input.released("Left"),
          "Changing Num Lock during a hold still permits release");
    h.tick();
    SDL_Event layout{};
    layout.type = SDL_KEYMAPCHANGED;
    h.key(SDLK_a, true);
    h.devices.deviceEvent(h.input, layout);
    check(h.quiet("A") && h.quiet("Either"), "A layout change before the tick cancels a pending press");
}

void controller(Host& h) {
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        if (SDL_IsGameController(i))
            throw std::runtime_error("Run this diagnostic without physical controllers attached");
    h.poll(); // Establish the disconnected-device cooldown.
    const int index = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, 0, 12, 0);
    sdl(index >= 0, "Attach virtual controller");
    std::unique_ptr<SDL_Joystick, decltype(&SDL_JoystickClose)> stick(SDL_JoystickOpen(index),
                                                                     SDL_JoystickClose);
    sdl(bool(stick), "Open virtual joystick");
    const auto instance = SDL_JoystickInstanceID(stick.get());
    char guid[33]{};
    SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(stick.get()), guid, sizeof(guid));
    auto mapping = [&](const char* face) {
        const auto spec = std::string(guid) + ",Meridian input probe," + face +
                          "x:b2,y:b3,dpup:b4,dpdown:b5,dpleft:b6,dpright:b7,"
                          "leftshoulder:b8,rightshoulder:b9,start:b10,back:b11,platform:Linux,";
        sdl(SDL_GameControllerAddMapping(spec.c_str()) >= 0, "Install virtual controller mapping");
    };
    mapping("a:b0,b:b1,");
    SDL_Event event{};
    event.cdevice.type = SDL_CONTROLLERDEVICEADDED;
    event.cdevice.which = index;
    h.devices.deviceEvent(h.input, event);
    h.poll();
    check(SDL_GameControllerFromInstanceID(instance) != nullptr, "Hotplug bypasses the cooldown");
    auto set = [&](int button, bool down) {
        sdl(SDL_JoystickSetVirtualButton(stick.get(), button, down ? SDL_PRESSED : SDL_RELEASED) == 0,
            "Set virtual button");
        h.poll();
    };
    int indexOfButton = 0;
    for (auto token : {"PadA", "PadB", "PadX", "PadY", "PadUp", "PadDown", "PadLeft", "PadRight",
                       "PadLB", "PadRB", "PadStart", "PadBack"}) {
        set(indexOfButton, true);
        h.isolated(token, true);
        h.tick();
        set(indexOfButton++, false);
        h.isolated(token, false);
        h.tick();
    }

    set(0, true);
    h.key(SDLK_a, true);
    h.tick();
    event.cdevice.type = SDL_CONTROLLERDEVICEREMAPPED;
    event.cdevice.which = instance + 1;
    h.devices.deviceEvent(h.input, event);
    h.poll();
    check(h.held("PadA") && h.held("A") && h.held("Either"), "Unrelated remap preserves active holds");
    SDL_FlushEvent(SDL_CONTROLLERDEVICEREMAPPED);
    mapping("a:b1,b:b0,");
    check(SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_CONTROLLERDEVICEREMAPPED,
                         SDL_CONTROLLERDEVICEREMAPPED) == 1 &&
              event.cdevice.which == instance,
          "SDL emits a remap for the open controller");
    h.devices.deviceEvent(h.input, event);
    h.poll();
    check(h.quiet("PadA") && h.quiet("PadB") && h.held("A") && h.held("Either"),
          "Changing A to B mid-hold produces neither an A release nor a B press");
    set(0, false);
    check(h.quiet("PadB"), "A blocked remapped button goes neutral silently");
    set(0, true);
    check(h.input.pressed("PadB") && h.held("Either"), "The next fresh press uses the new mapping");
    set(0, false);
    set(1, true);
    h.key(SDLK_LSHIFT, true);
    h.tick();
    event.type = SDL_KEYMAPCHANGED;
    h.devices.deviceEvent(h.input, event);
    h.key(SDLK_q, true, true);
    h.key(SDLK_q, false);
    check(h.quiet("A") && h.quiet("Q") && h.quiet("Shift") && h.held("PadA") && h.held("Either"),
          "A layout change cancels old symbols and preserves the controller alternative");
    h.key(SDLK_RSHIFT, true);
    h.key(SDLK_RSHIFT, false);
    check(h.input.released("Shift"), "Layout invalidation clears both modifier sides");
    h.devices.reset(h.input);
    h.poll();
    check(h.quiet("PadA") && h.quiet("Either"), "Held buttons cannot rearm across focus loss");
    set(1, false);
    set(1, true);
    check(h.input.pressed("PadA"), "A fresh press rearms the acquired controller");
    h.tick();
    sdl(SDL_JoystickDetachVirtual(index) == 0, "Detach virtual controller");
    h.poll();
    check(h.quiet("PadA") && h.quiet("Either"), "Disconnect cancels held actions silently");
}
} // namespace

int main() {
    try {
        sdl(SDL_setenv("SDL_VIDEODRIVER", "dummy", 1) == 0, "Select dummy video");
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
        struct Session {
            ~Session() { SDL_Quit(); }
        } session;
        sdl(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) == 0, "Initialize SDL input");
        Host host;
        keyboard(host);
        controller(host);
        std::cout << checks << " Linux input checks passed across 47 keys, 12 buttons and live remapping.\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
