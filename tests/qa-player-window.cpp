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
enum class Trial { Simulation, Sequence, Bound };

struct Binding {
    WPARAM key;
    const char* token;
    const char* action;
};
constexpr Binding bindings[] = {
    {VK_SPACE, "Space", "Lift"}, {VK_RIGHT, "Right", "Slide"}, {'M', "M", "Measure"}, {'R', "R", "Rotate"}};
struct ActionState {
    bool held = false, pressed = false, released = false;
    bool operator==(const ActionState&) const = default;
};
bool allMatch(const ActionInput& input, ActionState expected) {
    for (auto& b : bindings) {
        ActionState observed{input.held(b.action), input.pressed(b.action), input.released(b.action)};
        if (observed != expected)
            return false;
    }
    return true;
}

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
    const Trial trial;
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
    void release(WPARAM value) const {
        SendMessageW(window, WM_KEYUP, value, LPARAM(0xc0000001u));
    }
    void tap(WPARAM value) const {
        key(value);
        release(value);
    }
    void pressBindings() const {
        const auto& input = playback.runtime().input;
        const auto ticks = playback.runtime().ticks();
        const bool paused = playback.paused();
        for (auto& b : bindings) {
            require(!input.held(b.action), "action already held before its key was pressed");
            key(b.key);
            require(input.held(b.action) && input.pressed(b.action), b.action);
        }
        require(playback.paused() == paused && playback.runtime().ticks() == ticks &&
                    allMatch(input, {.held = true, .pressed = true}),
                "bound action also triggered a player command");
    }
    void releaseBindings() const {
        for (auto& b : bindings)
            release(b.key);
    }
    void manualTick(ActionState expected) const {
        // A tick consumes its input edges. Observe the frozen snapshot inside the tick.
        auto& runtime = playback.runtime();
        const auto before = runtime.ticks();
        bool matched = false;
        runtime.beforeStep = [&](Scene&, const Tick& tick) { matched = allMatch(tick.input, expected); };
        tap(VK_F7);
        runtime.beforeStep = {};
        require(matched && playback.paused() && runtime.ticks() == before + 1,
                "F7 did not sample the expected action states in exactly one paused tick");
    }
    void boundSimulation(Caption title) {
        const auto& input = playback.runtime().input;
        require(title.find(L"F9 restart") != Caption::npos, "missing restart fallback");
        if (phase == 1) {
            require(title.find(L"F7 one tick") != Caption::npos && title.find(L"F8 unmute") != Caption::npos,
                    "missing paused step or mute fallback");
            for (auto& b : bindings)
                tap(b.key);
            require(allMatch(input, {}), "unfocused action leaked into the simulation");
            SendMessageW(window, WM_SETFOCUS, 0, 0);
            tap(VK_F6);
            require(!playback.paused(), "F6 did not resume");
        } else if (phase == 2) {
            if (title.find(L"F6 pause") == Caption::npos)
                return;
            pressBindings();
            tap(VK_F6);
            require(playback.paused() && allMatch(input, {}), "pause did not silently clear holds");
            for (auto& b : bindings)
                key(b.key, true);
            require(allMatch(input, {}), "stale auto-repeat after pause reactivated an action");
            releaseBindings();
            manualTick({});
        } else if (phase == 3) {
            if (title.find(L"F6 resume") == Caption::npos)
                return;
            require(title.find(L"F8 unmute") != Caption::npos, "bound M changed the mute setting");
            pressBindings();
            manualTick({.held = true, .pressed = true});
            for (auto& b : bindings)
                key(b.key, true);
            manualTick({.held = true});
            releaseBindings();
            manualTick({.released = true});
            manualTick({});
            tap(VK_F8);
        } else if (phase == 4) {
            if (title.find(L"F8 mute") == Caption::npos)
                return;
            tap(VK_F8);
            tap(VK_F6);
            require(!playback.paused(), "resume after paused stepping");
            pressBindings();
            SendMessageW(window, WM_KILLFOCUS, 0, 0);
            require(playback.paused() && allMatch(input, {}), "focus loss leaked held action edges");
            SendMessageW(window, WM_SETFOCUS, 0, 0);
            releaseBindings();
            manualTick({});
            pressBindings();
            tap(VK_F9);
            require(!playback.paused() && !playback.runtime().ticks() && playback.time() == 0 &&
                        allMatch(input, {}), "F9 did not clear input and run from zero");
            releaseBindings();
            require(allMatch(input, {}), "late key-up after restart generated an action");
        } else {
            if (title.find(L"F6 pause") == Caption::npos)
                return;
            require(title.find(L"F8 unmute") != Caption::npos, "restart did not preserve mute");
            closing = true;
            SendMessageW(window, WM_CLOSE, 0, 0);
        }
        ++phase;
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
            if (!title.starts_with(trial == Trial::Sequence ? L"Sequence paused" : L"Simulation paused"))
                return;
            const auto resume = trial == Trial::Bound ? L"F6 resume" : L"Space resume";
            require(playback.paused() && playback.time() == 0 && title.ends_with(L"Window probe") &&
                        title.find(resume) != Caption::npos, "initial paused state and caption");
            ++phase; // Let the host complete its initial presentation before changing state.
        } else if (trial == Trial::Bound) {
            boundSimulation(title);
        } else if (trial == Trial::Sequence) {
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

void exercise(Trial trial) {
    player::Project project;
    project.mode = trial == Trial::Sequence ? PlaybackMode::Sequence : PlaybackMode::Simulation;
    project.scene.name = "Window probe";
    project.scene.physics.hz = 8;
    project.scene.duration = 12.5f;
    if (trial == Trial::Bound) {
        uint32_t id = 1;
        for (auto& b : bindings)
            project.scene.actions.push_back({id++, b.action, {b.token}});
        // Expose the mute command without opening a decoder or an audio device.
        project.scene.audio.push_back({"silent.wav", 0, 0, 1, 0});
    }
    player::Options options;
    options.width = 320;
    options.height = 192;
    options.warp = options.mute = options.paused = true;
    Playback playback(project.scene, project.mode);
    playback.pause(true);
    Probe probe{playback, trial};
    Probe::active = &probe;
    probe.timer = SetTimer(nullptr, 0, 25, Probe::tick);
    require(probe.timer != 0, "thread timer creation");
    const int result = player::show(options, project, playback, SW_HIDE);
    if (probe.failure) {
        const char* label = trial == Trial::Sequence ? "Sequence" :
                            trial == Trial::Bound ? "Bound simulation" : "Simulation";
        std::cerr << label << " phase " << probe.phase << ". ";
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
        exercise(Trial::Simulation);
        exercise(Trial::Sequence);
        exercise(Trial::Bound);
        std::cout << "Hidden WARP player passed unbound simulation, sequence and bound keyboard checks\n";
    } catch (const std::exception& error) {
        std::cerr << "Hidden player failed. " << error.what() << '\n';
        result = 1;
    }
    CoUninitialize();
    return result;
}
