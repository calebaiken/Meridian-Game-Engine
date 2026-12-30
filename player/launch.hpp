#pragma once
#include "engine/files.hpp"
#include "engine/playback.hpp"
#include <optional>

namespace meridian::player {
struct Options {
    std::string input, snapshot, traceFile;
    std::optional<PlaybackMode> mode;
    std::optional<CameraView> view;
    std::optional<unsigned> ticks;
    std::optional<double> seconds;
    int width = 1280, height = 720;
    bool warp = false, fullscreen = false, mute = false, paused = false, help = false;
};
struct Project {
    Scene scene;
    PlaybackMode mode = PlaybackMode::Simulation;
};
Options parse(const std::vector<std::string>& args);
Project open(const Options& options, const fs::path& home);
void setStart(Playback&, const Options&);
} // namespace meridian::player
