#include "editor/studio.hpp"
#include "engine/d3d11/device.hpp"
#include "engine/d3d11/platform.hpp"
#include "engine/files.hpp"
#include "engine/linux/presentation.hpp"
#include "imgui_impl_dx11.h"
#include "imgui_impl_sdl2.h"
#include "imgui_internal.h"
#include <SDL.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <vector>

int meridianCommand(int argc, char** argv);

namespace {
using namespace meridian;
constexpr int captureWidth = 1422, captureHeight = 853;

[[noreturn]] void sdlError(const char* action) {
    throw std::runtime_error(std::string(action) + ": " + SDL_GetError());
}

struct Desktop {
    SDL_Window* window = nullptr;
    void init(bool capture) {
        d3d::prepareGraphics();
        SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1");
        // We handle CLOSE ourselves. A synthetic QUIT must not repeat a canceled save prompt.
        SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
        SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
        if (SDL_Init(SDL_INIT_VIDEO) != 0)
            sdlError("Could not start SDL video");
        if (!capture && SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0)
            std::cerr << "Controller input unavailable: " << SDL_GetError() << '\n';
        // The simulation reads digital buttons. Axis noise should never wake an idle editor.
        SDL_EventState(SDL_CONTROLLERAXISMOTION, SDL_IGNORE);
        SDL_EventState(SDL_JOYAXISMOTION, SDL_IGNORE);
        SDL_EventState(SDL_DROPFILE, SDL_ENABLE);
        SDL_Rect area{};
        if (SDL_GetDisplayUsableBounds(0, &area) != 0)
            area = {0, 0, 1440, 900};
        const int width = capture ? captureWidth : std::clamp(area.w - 24, DisplayScale::minWidth, 1560);
        const int height = capture ? captureHeight : std::clamp(area.h - 64, DisplayScale::minHeight, 980);
        Uint32 flags = SDL_WINDOW_HIDDEN;
        if (!capture)
            flags |= SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | d3d::presentationFlags();
        window = SDL_CreateWindow("Meridian   |   Game Engine", SDL_WINDOWPOS_CENTERED,
                                  SDL_WINDOWPOS_CENTERED, width, height, flags);
        if (!window)
            sdlError("Could not create the editor window");
        SDL_SetWindowMinimumSize(window, DisplayScale::minWidth, DisplayScale::minHeight);
    }
    ~Desktop() {
        if (window)
            SDL_DestroyWindow(window);
        SDL_Quit();
    }
};

struct Display {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGISwapChain> swap;
    ComPtr<ID3D11Texture2D> buffer;
    ComPtr<ID3D11RenderTargetView> target;
    d3d::SurfacePresenter surface;
    int width = 0, height = 0;

    void init(SDL_Window* window) {
        SDL_GetWindowSizeInPixels(window, &width, &height);
        D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        if (!(SDL_GetWindowFlags(window) & SDL_WINDOW_VULKAN)) {
            d3d::check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &level, 1,
                                         D3D11_SDK_VERSION, device.GetAddressOf(), nullptr,
                                         ctx.GetAddressOf()),
                       "create the offscreen editor device");
            bindBuffer();
            return;
        }
        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferCount = 2;
        desc.BufferDesc.Width = UINT(width);
        desc.BufferDesc.Height = UINT(height);
        desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        // DXVK Native's SDL2 WSI accepts the SDL window itself as the DXGI handle.
        desc.OutputWindow = reinterpret_cast<HWND>(window);
        desc.Windowed = TRUE;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        d3d::check(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &level, 1,
                                                 D3D11_SDK_VERSION, &desc, swap.GetAddressOf(),
                                                 device.GetAddressOf(), nullptr, ctx.GetAddressOf()),
                   "create the editor device and swap chain");
        bindBuffer();
    }
    void bindBuffer() {
        if (swap) {
            d3d::check(swap->GetBuffer(0, IID_PPV_ARGS(buffer.GetAddressOf())), "get the editor back buffer");
        } else {
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = UINT(width);
            desc.Height = UINT(height);
            desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET;
            d3d::check(device->CreateTexture2D(&desc, nullptr, buffer.GetAddressOf()),
                       "allocate the editor back buffer");
        }
        d3d::check(device->CreateRenderTargetView(buffer.Get(), nullptr, target.GetAddressOf()),
                   "create the editor render target");
    }
    void resize(int w, int h) {
        if (w == width && h == height)
            return;
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        target.Reset();
        buffer.Reset();
        if (swap)
            d3d::check(swap->ResizeBuffers(0, UINT(w), UINT(h), DXGI_FORMAT_UNKNOWN, 0),
                       "resize the editor window");
        width = w;
        height = h;
        bindBuffer();
    }
    void draw() {
        const float clear[] = {.07f, .065f, .08f, 1};
        ctx->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
        ctx->ClearRenderTargetView(target.Get(), clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    }
    void capture(const std::string& name) {
        D3D11_TEXTURE2D_DESC desc{};
        buffer->GetDesc(&desc);
        if (desc.Width != captureWidth || desc.Height != captureHeight ||
            desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM)
            throw std::runtime_error("Unexpected snapshot buffer dimensions or format");

        // Top-down 32-bit BMP, matching the desktop diagnostic on Windows.
        constexpr int stride = 4 * captureWidth;
        std::vector<uint8_t> bmp(54 + stride * captureHeight);
        auto put = [&](int at, uint32_t value, int bytes = 4) {
            for (int i = 0; i < bytes; ++i)
                bmp[at + i] = uint8_t(value >> (8 * i));
        };
        put(0, 0x4d42, 2);
        put(2, uint32_t(bmp.size()));
        put(10, 54);
        put(14, 40);
        put(18, captureWidth);
        put(22, uint32_t(-captureHeight));
        put(26, 1, 2);
        put(28, 32, 2);
        put(34, stride * captureHeight);
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        surface.copy(device.Get(), ctx.Get(), buffer.Get(), captureWidth, captureHeight,
                     SDL_PIXELFORMAT_BGRA32, bmp.data() + 54, stride);
        publish(localFile(name), bmp.data(), bmp.size(), false);
    }
};

struct Interface {
    bool platform = false, renderer = false;
    void init(SDL_Window* window, Display& display) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        auto& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.IniFilename = io.LogFilename = nullptr;
        // The SDL2 D3D platform helper is Win32-only.
        platform = display.swap ? ImGui_ImplSDL2_InitForVulkan(window) : ImGui_ImplSDL2_InitForOther(window);
        if (!platform)
            sdlError("Could not start the editor input backend");
        ImGui_ImplSDL2_SetGamepadMode(ImGui_ImplSDL2_GamepadMode_Manual);
        renderer = ImGui_ImplDX11_Init(display.device.Get(), display.ctx.Get());
        if (!renderer)
            throw std::runtime_error("Could not start the editor rendering backend");
    }
    ~Interface() {
        if (renderer)
            ImGui_ImplDX11_Shutdown();
        if (platform)
            ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
    }
};

bool dispatch(Studio& app, Uint32 id, const SDL_Event& event) {
    try {
        switch (event.type) {
        case SDL_QUIT:
            return app.mayClose();
        case SDL_WINDOWEVENT:
            if (event.window.windowID != id)
                return false;
            if (event.window.event == SDL_WINDOWEVENT_CLOSE)
                return app.mayClose();
            if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST ||
                event.window.event == SDL_WINDOWEVENT_MINIMIZED)
                app.suspendSimulation();
            break;
        case SDL_KEYDOWN:
        case SDL_KEYUP: {
            const auto& key = event.key;
            if (key.windowID != id)
                return false;
            const bool down = event.type == SDL_KEYDOWN;
            if (down && !key.repeat && key.keysym.sym == SDLK_F4 && (key.keysym.mod & KMOD_ALT))
                return app.mayClose();
            // The UI still needs the release of a shortcut held across simulation start.
            if (app.simulationKey(unsigned(key.keysym.sym), ButtonDevices::keyFlags(key), down) && down)
                return false;
            break;
        }
        case SDL_KEYMAPCHANGED:
        case SDL_CONTROLLERDEVICEADDED:
        case SDL_CONTROLLERDEVICEREMOVED:
        case SDL_CONTROLLERDEVICEREMAPPED:
            app.deviceEvent(event);
            break;
        case SDL_MOUSEWHEEL:
            if (event.wheel.windowID == id)
                ImGui::GetIO().AddMousePosEvent(float(event.wheel.mouseX), float(event.wheel.mouseY));
            break;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
            // A click that refocuses the window can arrive before the first motion event.
            if (event.button.windowID == id)
                ImGui::GetIO().AddMousePosEvent(float(event.button.x), float(event.button.y));
            break;
        case SDL_DROPFILE:
        case SDL_DROPTEXT: {
            std::unique_ptr<char, decltype(&SDL_free)> file(event.drop.file, SDL_free);
            if (event.type == SDL_DROPFILE && event.drop.windowID == id && file)
                app.import(file.get());
            return false;
        }
        case SDL_TEXTEDITING_EXT:
            SDL_free(event.editExt.text);
            return false;
        }
        ImGui_ImplSDL2_ProcessEvent(&event);
    } catch (const std::exception& e) {
        app.suspendSimulation();
        app.alert(e.what());
    }
    return false;
}

int run(const std::string& scene, const std::string& snapshot) {
    Desktop desktop;
    const bool capture = !snapshot.empty();
    desktop.init(capture);
    const auto window = desktop.window;
    const Uint32 id = SDL_GetWindowID(window);
    Display display;
    display.init(window);
    Interface gui;
    gui.init(window, display);
    Studio app;
    app.init(window, display.device.Get(), display.ctx.Get());
    if (!scene.empty())
        app.open(scene);
    if (!capture)
        SDL_ShowWindow(window);

    using Clock = std::chrono::steady_clock;
    auto last = Clock::now();
    int settle = 5, frames = 0;
    auto& io = ImGui::GetIO();
    for (;;) {
        SDL_Event event{};
        const bool minimized = (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) != 0;
        const auto& ui = *ImGui::GetCurrentContext();
        const bool idle = !settle && !app.busy() && !io.WantTextInput && !ImGui::IsAnyItemActive() &&
                          ui.InputEventsQueue.empty();
        if (!capture && (minimized || idle)) {
            const int ms = minimized ? -1 : app.idleWaitMs(ui.HoverItemDelayId, ui.HoverItemDelayTimer);
            const int received = ms < 0 ? SDL_WaitEvent(&event) : SDL_WaitEventTimeout(&event, ms);
            last = Clock::now();
            if (!received && ms < 0)
                sdlError("Waiting for editor input failed");
            if (received && dispatch(app, id, event))
                return 0;
            settle = received ? 3 : 1;
        }
        while (SDL_PollEvent(&event)) {
            if (dispatch(app, id, event))
                return 0;
            settle = 3;
        }
        if (!capture && (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED))
            continue;
        int width = 0, height = 0;
        SDL_GetWindowSizeInPixels(window, &width, &height);
        if (width <= 0 || height <= 0) {
            if (capture)
                throw std::runtime_error("No drawable surface for the editor snapshot");
            SDL_Delay(50);
            continue;
        }
        display.resize(width, height);
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        // Keep SDL pointer and layout in window coordinates. Render the swap chain
        // and viewport at the drawable resolution, including after a monitor change.
        if (io.DisplaySize.x > 0 && io.DisplaySize.y > 0)
            io.DisplayFramebufferScale = {width / io.DisplaySize.x, height / io.DisplaySize.y};
        ImGui::NewFrame();
        const auto now = Clock::now();
        const bool busy = app.busy();
        app.frame(std::chrono::duration<double>(now - last).count());
        last = now;
        if (busy && !app.busy())
            settle = 3;
        ImGui::Render();
        display.draw();
        if (capture) {
            if (!app.snapshotError().empty())
                throw std::runtime_error(app.snapshotError());
            if (++frames == 4) {
                display.capture(snapshot);
                return 0;
            }
        } else if (display.swap) {
            d3d::check(display.swap->Present(1, 0), "present the editor window");
        } else {
            display.ctx->OMSetRenderTargets(0, nullptr, nullptr);
            if (!display.surface.present(window, display.device.Get(), display.ctx.Get(),
                                         display.buffer.Get(), width, height))
                settle = 3;
        }
        if (settle)
            --settle;
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc > 1 && std::string_view(argv[1]) == "--cli")
            return meridianCommand(argc - 1, argv + 1);
        std::string scene, snapshot;
        for (int i = 1; i < argc; ++i) {
            if (std::string_view(argv[i]) == "--snapshot") {
                if (!snapshot.empty() || ++i == argc || !*argv[i])
                    throw std::runtime_error("Expected --snapshot followed by a new BMP path");
                snapshot = argv[i];
            } else if (scene.empty() && !std::string_view(argv[i]).starts_with("--")) {
                scene = argv[i];
            } else {
                throw std::runtime_error("Usage: Meridian [--snapshot output.bmp] [scene.meridian]");
            }
        }
        return run(scene, snapshot);
    } catch (const std::exception& e) {
        std::cerr << "Meridian: " << e.what() << '\n';
        return 1;
    }
}
