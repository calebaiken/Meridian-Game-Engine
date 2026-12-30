#pragma once
#include "engine/d3d11/device.hpp"
#include <SDL.h>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <thread>

namespace meridian::d3d {
// In DXVK Native 2.6.2 even a non-vsynced Present updates monitor statistics
// using an integer refresh period. SDL can report 0 Hz for virtual or remote
// displays. Avoid creating that swap chain if any reachable screen has an
// unknown mode. Selecting a software Vulkan device alone would not fix it.
inline Uint32 presentationFlags() {
    const int displays = SDL_GetNumVideoDisplays();
    int hz = 0;
    for (int i = 0; i < displays; ++i) {
        SDL_DisplayMode mode{};
        if (SDL_GetCurrentDisplayMode(i, &mode) != 0 || mode.refresh_rate <= 0) {
            std::fprintf(stderr, "Meridian: SDL surface presentation, display %d refresh %d Hz\n", i,
                         mode.refresh_rate);
            SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0");
            return 0;
        }
        if (!i)
            hz = mode.refresh_rate;
    }
    if (displays < 1)
        throw std::runtime_error("No display available for presentation");
    std::fprintf(stderr, "Meridian: DXVK swap chain, primary display refresh %d Hz\n", hz);
    return SDL_WINDOW_VULKAN;
}

// The scene and editor still render through the same Vulkan shaders. Only the
// final display transfer changes. One staging texture is reused across frames.
class SurfacePresenter {
    using Clock = std::chrono::steady_clock;
    Clock::time_point next{};
    ComPtr<ID3D11Texture2D> staging;
    int width = 0, height = 0;
    [[noreturn]] static void error(const char* action) {
        throw std::runtime_error(std::string(action) + ": " + SDL_GetError());
    }

  public:
    void copy(ID3D11Device* device, ID3D11DeviceContext* ctx, ID3D11Resource* frame, int w, int h,
              Uint32 format, void* pixels, int pitch) {
        if (!staging || width != w || height != h) {
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = UINT(w);
            desc.Height = UINT(h);
            desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.Usage = D3D11_USAGE_STAGING;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            check(device->CreateTexture2D(&desc, nullptr, staging.ReleaseAndGetAddressOf()),
                  "allocate display readback");
            width = w;
            height = h;
        }
        ctx->CopyResource(staging.Get(), frame);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "read the display buffer");
        const int status = SDL_ConvertPixels(w, h, SDL_PIXELFORMAT_RGBA32, mapped.pData, int(mapped.RowPitch),
                                             format, pixels, pitch);
        ctx->Unmap(staging.Get(), 0);
        if (status != 0)
            error("Could not convert display pixels");
    }

    bool present(SDL_Window* window, ID3D11Device* device, ID3D11DeviceContext* ctx, ID3D11Resource* frame,
                 int w, int h) {
        // SDL invalidates its surface on resize, so never retain the pointer.
        SDL_Surface* surface = SDL_GetWindowSurface(window);
        if (!surface)
            error("Cannot obtain the display surface");
        if (surface->w != w || surface->h != h)
            return false;
        const bool lock = SDL_MUSTLOCK(surface);
        if (lock && SDL_LockSurface(surface) != 0)
            error("Cannot lock the display surface");
        try {
            copy(device, ctx, frame, w, h, surface->format->format, surface->pixels, surface->pitch);
        } catch (...) {
            if (lock)
                SDL_UnlockSurface(surface);
            throw;
        }
        if (lock)
            SDL_UnlockSurface(surface);
        // Vsync is unavailable. Keep the normal idle waits and cap active
        // presentation without spinning or accumulating a backlog of frames.
        if (next > Clock::now())
            std::this_thread::sleep_until(next);
        next = Clock::now() + std::chrono::microseconds(16667);
        if (SDL_UpdateWindowSurface(window) != 0)
            error("Cannot present the display surface");
        return true;
    }
};
} // namespace meridian::d3d
