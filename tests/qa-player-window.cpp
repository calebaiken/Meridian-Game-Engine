// Exercise the real player message loop. All input is synthetic and confined
// to the hidden player window on this test thread.
#include "player/window.hpp"
#include <objbase.h>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
using namespace meridian;
using Caption = std::wstring_view;

void require(bool condition, const char* reason) {
    if (!condition)
        throw std::runtime_error(reason);
}

bool privatePlayer(HWND window) {
    DWORD process = 0;
    wchar_t name[64]{};
    return GetWindowThreadProcessId(window, &process) == GetCurrentThreadId() &&
           process == GetCurrentProcessId() && GetClassNameW(window, name, 64) &&
           Caption(name) == L"MeridianPlayer";
}

BOOL CALLBACK findPlayer(HWND window, LPARAM result) noexcept {
    if (!privatePlayer(window))
        return TRUE;
    *reinterpret_cast<HWND*>(result) = window;
    return FALSE;
}

struct Probe {
    Playback& playback;
    const bool sequence;
    HWND window = nullptr;
    UINT_PTR timer = 0;
    ULONGLONG deadline = GetTickCount64() + 10000;
    int phase = 0;
    bool closing = false;
    double frozen = 0;
    std::exception_ptr failure;
    inline static thread_local Probe* active = nullptr;

    ~Probe() {
        if (timer)
            KillTimer(nullptr, timer);
        active = nullptr;
    }

    void key(WPARAM value, bool repeat = false) const {
        SendMessageW(window, WM_KEYDOWN, value, 1L | (repeat ? 1L << 30 : 0));
    }
    void resize() const {
        RECT frame{}, before{}, after{};
        require(GetWindowRect(window, &frame) && GetClientRect(window, &before), "measure original window");
        const UINT flags = SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
        require(SetWindowPos(window, nullptr, 0, 0, frame.right - frame.left + 37,
                             frame.bottom - frame.top + 23, flags), "resize hidden window");
        require(GetClientRect(window, &after) && after.right > before.right && after.bottom > before.bottom &&
                    !IsWindowVisible(window), "hidden client did not grow");
    }
    void simulation(Caption title) {
        if (phase == 1) {
            require(title.find(L"one tick") != Caption::npos, "missing paused step hint");
            key(VK_RIGHT);
            require(playback.time() == 0, "unfocused window accepted a step");
            SendMessageW(window, WM_SETFOCUS, 0, 0);
            key(VK_RIGHT);
            key(VK_RIGHT, true);
            require(playback.paused() && playback.time() == .125 && playback.runtime().ticks() == 1,
                    "paused right arrow or repeat suppression");
            key(VK_SPACE);
            key(VK_RIGHT);
            require(!playback.paused() && playback.runtime().ticks() == 1, "resume or running step");
            ++phase;
        } else if (phase == 2) {
            if (title.find(L"Space pause") == Caption::npos)
                return;
            auto& input = playback.runtime().input;
            input.set("held", true);
            input.set("tap", true);
            input.set("tap", false);
            SendMessageW(window, WM_KILLFOCUS, 0, 0);
            require(playback.paused() && !input.held("held") && !input.pressed("tap") &&
                        !input.released("tap"), "focus loss did not pause and clear input");
            frozen = playback.time();
            key(VK_SPACE);
            SendMessageW(window, WM_SETFOCUS, 0, 0);
            require(playback.paused(), "unfocused input or focus return resumed playback");
            resize();
            ++phase;
        } else if (title.starts_with(L"Simulation paused")) {
            require(playback.paused() && playback.time() == frozen, "paused clock moved during resize");
            key('R');
            require(!playback.paused() && playback.time() == 0 && !playback.runtime().ticks(),
                    "restart did not clear the clock");
            closing = true;
            SendMessageW(window, WM_CLOSE, 0, 0);
        }
    }
    void timeline(Caption title) {
        if (phase == 1) {
            require(title.find(L"5 s") != Caption::npos, "missing sequence seek hint");
            SendMessageW(window, WM_SETFOCUS, 0, 0);
            key(VK_RIGHT);
            require(playback.time() == 5 && playback.paused(), "paused forward seek");
            key(VK_LEFT);
            require(playback.time() == 0, "backwards seek");
            for (int i = 0; i < 3; ++i)
                key(VK_RIGHT);
            require(playback.ended() && playback.time() == 12.5, "seek to end");
            ++phase;
        } else if (phase == 2) {
            if (!title.starts_with(L"Sequence finished"))
                return;
            require(title.find(L"Space replay") != Caption::npos, "missing replay hint");
            key(VK_SPACE);
            require(!playback.paused() && !playback.ended() && playback.time() == 0, "space replay");
            ++phase;
        } else if (title.find(L"Space pause") != Caption::npos) {
            require(!playback.paused() && !playback.ended() && !playback.runtime().ticks(),
                    "replaying sequence changed mode");
            closing = true;
            key(VK_ESCAPE);
        }
    }
    void poll() {
        require(GetTickCount64() < deadline, "timed out awaiting a player transition");
        if (closing)
            return; // The graphics driver may dispatch timers during destruction.
        if (!window) {
            EnumThreadWindows(GetCurrentThreadId(), findPlayer, reinterpret_cast<LPARAM>(&window));
            if (!window)
                return;
        }
        require(privatePlayer(window) && !IsWindowVisible(window), "expected a private hidden player");
        wchar_t buffer[512]{};
        GetWindowTextW(window, buffer, 512);
        const Caption title(buffer);
        if (!phase) {
            if (!title.starts_with(sequence ? L"Sequence paused" : L"Simulation paused"))
                return;
            require(playback.paused() && playback.time() == 0 && title.ends_with(L"Window probe") &&
                        title.find(L"Space resume") != Caption::npos, "initial paused state and caption");
            ++phase; // Let the host complete its initial presentation before changing state.
        } else if (sequence) {
            timeline(title);
        } else {
            simulation(title);
        }
    }
    static void CALLBACK tick(HWND, UINT, UINT_PTR id, DWORD) noexcept {
        if (!active || id != active->timer || active->failure)
            return;
        try {
            active->poll();
        } catch (...) {
            active->failure = std::current_exception();
            PostQuitMessage(1); // Only this test thread. Never unwind through a Win32 callback.
        }
    }
};

void exercise(PlaybackMode mode) {
    player::Project project;
    project.mode = mode;
    project.scene.name = "Window probe";
    project.scene.physics.hz = 8;
    project.scene.duration = 12.5f;
    player::Options options;
    options.width = 320;
    options.height = 192;
    options.warp = options.mute = options.paused = true;
    Playback playback(project.scene, mode);
    playback.pause(true);
    Probe probe{playback, mode == PlaybackMode::Sequence};
    Probe::active = &probe;
    probe.timer = SetTimer(nullptr, 0, 25, Probe::tick);
    require(probe.timer != 0, "thread timer creation");
    const int result = player::show(options, project, playback, SW_HIDE);
    if (probe.failure) {
        std::cerr << (probe.sequence ? "Sequence" : "Simulation") << " phase " << probe.phase << ". ";
        std::rethrow_exception(probe.failure);
    }
    require(result == 0 && probe.closing && probe.window && !IsWindow(probe.window),
            "player did not return cleanly and destroy its window");
}
} // namespace

int main() {
    const HRESULT status = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(status))
        return 1;
    int result = 0;
    try {
        exercise(PlaybackMode::Simulation);
        exercise(PlaybackMode::Sequence);
        std::cout << "Hidden WARP player passed simulation and sequence window checks\n";
    } catch (const std::exception& error) {
        std::cerr << "Hidden player failed. " << error.what() << '\n';
        result = 1;
    }
    CoUninitialize();
    return result;
}
