#include "player/window.hpp"
#include "engine/assets.hpp"
#include "engine/d3d11/render_device.hpp"
#include "engine/installation.hpp"
#include <shellapi.h>
#include <objbase.h>
#include <algorithm>

namespace {
using namespace meridian;
constexpr auto help = "MeridianPlayer.exe [scene.meridian] [--mode simulation|sequence]\n"
                      "  [--view free|isometric|topDown] [--ticks N | --time seconds]\n"
                      "  [--width W --height H] [--warp] [--mute] [--input trace.json]\n"
                      "  [--snapshot new.png | --fullscreen --paused]\n\n"
                      "Without a scene, open main.meridian and playback.txt beside the player.\n"
                      "--view overrides the camera and all its keys for this run only.\n"
                      "Isometric requires 2.5D or 3D. Top-down requires 3D.\n"
                      "Simulation uses exact fixed ticks. Sequence uses seconds.\n"
                      "Use --input with --ticks and --snapshot to replay simulation input.\n"
                      "A snapshot writes one PNG without a window or audio.\n\n"
                      "F6  Pause, resume or replay     F9  Restart     F8  Mute\n"
                      "Sequence  Left or Right seeks five seconds\n"
                      "Paused simulation  F7 advances one tick\n"
                      "Space, R, M and Right also work unless bound by the simulation.\n"
                      "F11  Full screen     Esc  Leave full screen or close\n";

bool output(DWORD stream, std::string_view message) {
    auto file = GetStdHandle(stream);
    DWORD written = 0;
    return file && file != INVALID_HANDLE_VALUE &&
           WriteFile(file, message.data(), DWORD(message.size()), &written, nullptr) &&
           written == message.size();
}

int run(int showCommand, bool& silent) {
    int count = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!argv)
        throw std::runtime_error("Cannot read player arguments.");
    std::unique_ptr<wchar_t*, decltype(&LocalFree)> freeArgs(argv, &LocalFree);
    std::vector<std::string> args;
    for (int i = 1; i < count; ++i) {
        if (!wcscmp(argv[i], L"--snapshot"))
            silent = true;
        args.push_back(utf8(argv[i]));
    }
    auto options = player::parse(args);
    if (options.help) {
        if (!output(STD_OUTPUT_HANDLE, help) && !silent)
            MessageBoxW(nullptr, wide(help).c_str(), L"Meridian Player", MB_OK);
        return 0;
    }
    const auto project = player::open(options, installationDirectory());
    Playback playback(project.scene, project.mode);
    player::setStart(playback, options);
    if (!options.snapshot.empty()) {
        d3d::RenderDevice gpu(options.warp);
        auto& r = gpu.renderer;
        r.draw(playback.scene(), options.width, options.height, false);
        if (!r.warning().empty())
            throw std::runtime_error(r.warning());
        savePNG({options.width, options.height, r.pixels()}, options.snapshot);
        return 0;
    }
    return player::show(options, project, playback, showCommand);
}
} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int showCommand) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool silent = false;
    int status = 1;
    try {
        if (FAILED(com))
            throw std::runtime_error("Cannot initialize Windows media services.");
        status = run(showCommand, silent);
    } catch (const std::exception& e) {
        const auto line = std::string(e.what()) + "\n";
        if (!output(STD_ERROR_HANDLE, line) && !silent) {
            std::wstring message;
            try {
                message = meridian::wide(line);
            } catch (...) {
                message = L"Unable to open this scene.\n";
            }
            message +=
                L"\nFor a portable project, keep the player, scene, playback settings and assets together.";
            MessageBoxW(nullptr, message.c_str(), L"Meridian Player", MB_OK | MB_ICONERROR);
        }
    }
    if (SUCCEEDED(com))
        CoUninitialize();
    return status;
}
