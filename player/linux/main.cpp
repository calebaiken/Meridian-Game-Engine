#include "player/window.hpp"
#include "engine/assets.hpp"
#include "engine/d3d11/platform.hpp"
#include "engine/d3d11/render_device.hpp"
#include "engine/installation.hpp"
#include <SDL.h>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace meridian;

constexpr auto help = R"(MeridianPlayer [scene.meridian] [--mode simulation|sequence]
  [--view free|isometric|topDown] [--ticks N | --time seconds]
  [--width W --height H] [--warp] [--mute] [--input trace.json]
  [--snapshot new.png | --fullscreen --paused]
MeridianPlayer --help

Without a scene, open main.meridian and playback.txt beside the player.
--view overrides the camera and its keys for this run only.
Isometric requires 2.5D or 3D. Top-down requires 3D.
Simulation uses exact fixed ticks. Sequence uses seconds.
Use --input with --ticks and --snapshot to replay simulation input.
A snapshot writes one new PNG without a window or audio.
Rendering uses Vulkan through SDL2. --warp requests Mesa lavapipe.

F6  Pause, resume or replay     F9  Restart     F8  Mute
Sequence  Left or Right seeks five seconds
Paused simulation  F7 advances one tick
Space, R, M and Right also work unless bound by the simulation.
F11  Full screen     Esc  Leave full screen or close
)";

int run(const std::vector<std::string>& args) {
    const auto options = player::parse(args);
    if (options.help) {
        std::cout << help;
        return 0;
    }
    const auto project = player::open(options, installationDirectory());
    Playback playback(project.scene, project.mode);
    player::setStart(playback, options);

    // Resolve the project and replay its trace before opening any device.
    // DXVK's SDL2 backend needs video even for a windowless snapshot.
    d3d::prepareGraphics(options.warp);
    struct Session {
        ~Session() { SDL_Quit(); }
    } session;
    if (SDL_Init(SDL_INIT_VIDEO) != 0)
        throw std::runtime_error(std::string("Cannot initialize SDL2 video: ") + SDL_GetError());
    if (!options.snapshot.empty()) {
        d3d::RenderDevice gpu(options.warp);
        auto& renderer = gpu.renderer;
        renderer.draw(playback.scene(), options.width, options.height, false);
        if (!renderer.warning().empty())
            throw std::runtime_error(renderer.warning());
        savePNG({options.width, options.height, renderer.pixels()}, options.snapshot);
        return 0;
    }
    return player::show(options, project, playback, 0);
}
} // namespace

int main(int argc, char** argv) {
    try {
        std::vector<std::string> args;
        for (int i = 1; i < argc; ++i)
            args.emplace_back(argv[i]);
        return run(args);
    } catch (const std::exception& error) {
        std::cerr << "MeridianPlayer: " << error.what() << '\n';
        return 1;
    }
}
