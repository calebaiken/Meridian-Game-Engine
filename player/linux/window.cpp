#include "player/window.hpp"
#include "player/audio.hpp"
#include "player/transport.hpp"
#include "engine/button_devices.hpp"
#include "engine/d3d11/device.hpp"
#include "engine/d3d11/render_device.hpp"
#include "engine/linux/presentation.hpp"
#include <SDL.h>
#include <dxgi1_2.h>
#include <algorithm>
#include <chrono>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace meridian::player {
namespace {
using d3d::check;
using d3d::ComPtr;
using Clock = std::chrono::steady_clock;

[[noreturn]] void failSDL(const char* action) {
    throw std::runtime_error(std::string(action) + ": " + SDL_GetError());
}
struct Screen {
    d3d::RenderDevice gpu;
    ComPtr<IDXGISwapChain1> chain;
    ComPtr<ID3D11Texture2D> back;
    d3d::SurfacePresenter surface;
    int width = 0, height = 0;

    explicit Screen(bool software) : gpu(software) {}
    void create(SDL_Window* window, int w, int h) {
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        check(gpu.device->QueryInterface(IID_PPV_ARGS(dxgi.GetAddressOf())), "query device");
        check(dxgi->GetAdapter(adapter.GetAddressOf()), "query adapter");
        check(adapter->GetParent(IID_PPV_ARGS(factory.GetAddressOf())), "query swap chain factory");
        DXGI_SWAP_CHAIN_DESC1 d{};
        d.Width = w;
        d.Height = h;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.BufferCount = 2;
        d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        // DXVK Native's SDL2 WSI represents HWND with the SDL_Window itself.
        check(factory->CreateSwapChainForHwnd(gpu.device.Get(), reinterpret_cast<HWND>(window), &d, nullptr,
                                              nullptr, chain.GetAddressOf()),
              "create player swap chain");
    }
    bool present(SDL_Window* window, const Scene& scene) {
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window, &w, &h);
        if (w <= 0 || h <= 0)
            return false;
        if ((SDL_GetWindowFlags(window) & SDL_WINDOW_VULKAN) && (w != width || h != height)) {
            back.Reset();
            if (chain.Get())
                check(chain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0), "resize player");
            else
                create(window, w, h);
            check(chain->GetBuffer(0, IID_PPV_ARGS(back.GetAddressOf())), "access player buffer");
            width = w;
            height = h;
        }
        gpu.renderer.draw(scene, w, h, false);
        if (!gpu.renderer.warning().empty())
            throw std::runtime_error(gpu.renderer.warning());
        ComPtr<ID3D11Resource> output;
        gpu.renderer.view()->GetResource(output.GetAddressOf());
        if (!chain)
            return surface.present(window, gpu.device.Get(), gpu.context.Get(), output.Get(), w, h);
        gpu.context->CopyResource(back.Get(), output.Get());
        const auto status = chain->Present(1, 0);
        check(status, "present player frame");
        return status != DXGI_STATUS_OCCLUDED;
    }
};

struct Window {
    SDL_Window* handle;
    const Uint32 id;
    Playback& playback;
    Transport controls;
    ButtonDevices devices;
    Audio audio;
    AudioRecovery recovery;
    bool pad = false, focused = false, hidden = false, closing = false, dirty = true, reset = true;

    Window(SDL_Window* window, Playback& p, PlaybackMode mode, bool mute)
        : handle(window), id(SDL_GetWindowID(window)), playback(p), controls(p, mode, mute) {
        focused = SDL_GetKeyboardFocus() == handle;
        if (!controls.sequence()) {
            devices.configure(p.runtime().input, p.scene().actions);
            if (devices.usesPad()) {
                pad = SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) == 0;
                if (!pad)
                    std::cerr << "Controller input unavailable: " << SDL_GetError() << '\n';
                // Only digital actions are supported. Stick drift should never
                // keep a paused or minimized player busy.
                SDL_EventState(SDL_CONTROLLERAXISMOTION, SDL_IGNORE);
                SDL_EventState(SDL_JOYAXISMOTION, SDL_IGNORE);
            }
        }
    }
    void title() const {
        std::string text = controls.sequence() ? "Sequence" : "Simulation";
        if (playback.ended())
            text += " finished  |  Space replay";
        else {
            text += playback.paused() ? " paused  |  " : "  |  ";
            text += devices.bound("Space") ? "F6" : "Space";
            text += playback.paused() ? " resume" : " pause";
        }
        if (controls.sequence())
            text += "    ← → 5 s";
        else if (playback.paused())
            text += devices.bound("Right") ? "    F7 one tick" : "    → one tick";
        if (!playback.scene().audio.empty()) {
            if (audio.failed())
                text += "    Audio unavailable";
            else if (!controls.muted() && recovery.suspended())
                text += "    Audio waiting for simulation";
            else {
                text += devices.bound("M") ? "    F8" : "    M";
                text += controls.muted() ? " unmute" : " mute";
            }
        }
        text += devices.bound("R") ? "    F9 restart" : "    R restart";
        text += "    F11 full screen    Esc close    |    ";
        for (unsigned char c : playback.scene().name)
            text += c < ' ' ? ' ' : char(c);
        SDL_SetWindowTitle(handle, text.c_str());
    }
    bool fullscreen() const { return SDL_GetWindowFlags(handle) & SDL_WINDOW_FULLSCREEN; }
    void toggleFull() {
        const Uint32 flags = fullscreen() ? 0u : Uint32(SDL_WINDOW_FULLSCREEN_DESKTOP);
        if (SDL_SetWindowFullscreen(handle, flags) != 0)
            failSDL("Cannot change player window mode");
        reset = true;
    }
    void pollPad() {
        if (pad && focused && !hidden) {
            const auto elapsed = Clock::now().time_since_epoch();
            devices.poll(playback.runtime().input,
                         uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count()));
        }
    }
    void key(const SDL_KeyboardEvent& e) {
        if (!focused || hidden || e.windowID != id)
            return;
        auto& input = playback.runtime().input;
        if (!controls.sequence() && devices.key(input, e))
            return;
        if (e.type != SDL_KEYDOWN || e.repeat || (e.keysym.mod & (KMOD_ALT | KMOD_GUI)))
            return;
        const auto value = e.keysym.sym;
        const bool navigation = !(e.keysym.mod & KMOD_NUM);
        if (value == SDLK_ESCAPE) {
            if (fullscreen())
                toggleFull();
            else
                closing = true;
        } else if (value == SDLK_F11)
            toggleFull();
        else if (value == SDLK_SPACE || value == SDLK_F6) {
            controls.apply(Command::Toggle);
            if (playback.paused())
                devices.reset(input);
        } else if (value == SDLK_r || value == SDLK_F9) {
            controls.apply(Command::Restart);
            devices.reset(input);
        } else if (value == SDLK_m || value == SDLK_F8)
            controls.apply(Command::Mute);
        else if (value == SDLK_LEFT || (navigation && value == SDLK_KP_4))
            controls.apply(Command::Back);
        else if (value == SDLK_RIGHT || (navigation && value == SDLK_KP_6) ||
                 (value == SDLK_F7 && !controls.sequence() && playback.paused())) {
            if (!controls.sequence() && playback.paused())
                pollPad();
            controls.apply(Command::Forward);
        }
    }
    void suspend() {
        focused = false;
        devices.reset(playback.runtime().input);
        controls.loseFocus();
        audio.stop();
    }
    void event(const SDL_Event& e) {
        switch (e.type) {
        case SDL_QUIT:
            closing = true;
            break;
        case SDL_KEYMAPCHANGED:
        case SDL_CONTROLLERDEVICEADDED:
        case SDL_CONTROLLERDEVICEREMOVED:
        case SDL_CONTROLLERDEVICEREMAPPED:
            if (!controls.sequence())
                devices.deviceEvent(playback.runtime().input, e);
            break;
        case SDL_KEYDOWN:
        case SDL_KEYUP:
            key(e.key);
            break;
        case SDL_DROPFILE:
        case SDL_DROPTEXT:
            SDL_free(e.drop.file);
            break;
        case SDL_WINDOWEVENT:
            if (e.window.windowID != id)
                return;
            switch (e.window.event) {
            case SDL_WINDOWEVENT_CLOSE:
                closing = true;
                break;
            case SDL_WINDOWEVENT_MINIMIZED:
            case SDL_WINDOWEVENT_HIDDEN:
                hidden = true;
                suspend();
                break;
            case SDL_WINDOWEVENT_FOCUS_LOST:
                suspend();
                break;
            case SDL_WINDOWEVENT_FOCUS_GAINED:
                focused = true;
                reset = true;
                break;
            case SDL_WINDOWEVENT_SHOWN:
            case SDL_WINDOWEVENT_RESTORED:
            case SDL_WINDOWEVENT_MAXIMIZED:
                hidden = false;
                focused = SDL_GetKeyboardFocus() == handle;
                reset = true;
                break;
            case SDL_WINDOWEVENT_SIZE_CHANGED:
            case SDL_WINDOWEVENT_RESIZED:
            case SDL_WINDOWEVENT_MOVED:
            case SDL_WINDOWEVENT_EXPOSED:
                // Rebuild the swap chain without seeking the audio mix on each resize.
                dirty = true;
                break;
            }
            break;
        }
    }
    // Consume the event that wakes a paused player exactly once. A stalled
    // drawable is retried periodically even when no new input arrives.
    void wait(int timeout = 0) {
        SDL_Event e;
        if (timeout ? SDL_WaitEventTimeout(&e, timeout) : SDL_WaitEvent(&e))
            event(e);
        else if (!timeout)
            failSDL("Cannot wait for player events");
    }
    void run(Screen& screen) {
        auto last = Clock::now();
        while (!closing) {
            SDL_Event e;
            while (!closing && SDL_PollEvent(&e))
                event(e);
            if (closing)
                break;
            if (controls.consumeReset() || reset) {
                reset = true;
                recovery.reset();
            }
            if (hidden) {
                if (reset)
                    title();
                wait();
                continue;
            }
            const auto now = Clock::now();
            pollPad();
            if (!reset && focused && controls.running()) {
                const auto elapsed = std::chrono::duration<double>(now - last).count();
                if (controls.advance(elapsed))
                    dirty = true;
                const bool sync = controls.consumeReset();
                const bool recovered = recovery.update(elapsed, sync && !playback.ended());
                reset = sync || recovered;
            }
            last = now;
            if (reset) {
                audio.stop();
                dirty = true;
            }
            const bool drawn = dirty;
            if (drawn) {
                if (!screen.present(handle, playback.scene())) {
                    audio.stop();
                    reset = true;
                    wait(120);
                    continue;
                }
                dirty = false;
            }
            if (reset) {
                if (focused && controls.running() && !controls.muted() && !recovery.suspended())
                    audio.start(playback, controls.sequence());
                title();
                // Loading, reconfiguring the window and priming audio are outside the time step.
                last = Clock::now();
                reset = false;
            }
            if (!focused || !controls.running())
                wait();
            else if (!drawn)
                wait(2);
        }
        audio.stop();
    }
};
} // namespace

int show(const Options& options, const Project& project, Playback& playback, int) {
    int w = options.width, h = options.height;
    SDL_Rect work{};
    if (SDL_GetDisplayUsableBounds(0, &work) == 0 && work.w > 0 && work.h > 0) {
        w = std::min(w, work.w);
        h = std::min(h, work.h);
    }
    const Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | d3d::presentationFlags();
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> handle(
        SDL_CreateWindow("Meridian Player", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h, flags),
        SDL_DestroyWindow);
    if (!handle)
        failSDL("Cannot create the player window");
    SDL_SetWindowMinimumSize(handle.get(), 240, 150);
    Window window(handle.get(), playback, project.mode, options.mute);
    if (options.fullscreen)
        window.toggleFull();
    Screen screen(options.warp);
    window.run(screen);
    return 0;
}
} // namespace meridian::player
