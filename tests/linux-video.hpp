#pragma once
#include "engine/d3d11/platform.hpp"
#include <SDL.h>
#include <stdexcept>
#include <string>

namespace meridian::qa {
// DXVK uses SDL2 to discover display modes even for offscreen devices.
// Construct before the device so the Vulkan resources are released first.
struct VideoSession {
    explicit VideoSession(bool software) {
        d3d::prepareGraphics(software);
        if (SDL_Init(SDL_INIT_VIDEO) != 0) {
            const std::string reason = SDL_GetError();
            SDL_Quit();
            throw std::runtime_error("Cannot initialize SDL video: " + reason);
        }
    }
    ~VideoSession() { SDL_Quit(); }
    VideoSession(const VideoSession&) = delete;
    VideoSession& operator=(const VideoSession&) = delete;
};
} // namespace meridian::qa
