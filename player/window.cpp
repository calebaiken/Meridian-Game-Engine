#include "player/window.hpp"
#include "player/transport.hpp"
#include "engine/button_devices.hpp"
#include "engine/d3d11/device.hpp"
#include "engine/d3d11/render_device.hpp"
#include "engine/media.hpp"
#include <dxgi1_2.h>
#include <windowsx.h>
#include <algorithm>
#include <chrono>
#include <exception>

namespace meridian::player {
namespace {
using d3d::check;
using d3d::ComPtr;
using Clock = std::chrono::steady_clock;

struct Screen {
    d3d::RenderDevice gpu;
    ComPtr<IDXGISwapChain1> chain;
    ComPtr<ID3D11Texture2D> back;
    int width = 0, height = 0;

    Screen(HWND window, bool warp) : gpu(warp) {
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        check(gpu.device.As(&dxgi), "query device");
        check(dxgi->GetAdapter(&adapter), "query adapter");
        check(adapter->GetParent(IID_PPV_ARGS(&factory)), "query swap chain factory");
        DXGI_SWAP_CHAIN_DESC1 d{};
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.BufferCount = 2;
        d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        check(factory->CreateSwapChainForHwnd(gpu.device.Get(), window, &d, nullptr, nullptr, &chain),
              "create player swap chain");
        check(factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER), "set window mode");
    }
    bool present(const Scene& scene, int w, int h) {
        if (w != width || h != height) {
            back.Reset();
            check(chain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0), "resize player");
            check(chain->GetBuffer(0, IID_PPV_ARGS(&back)), "access player buffer");
            width = w;
            height = h;
        }
        gpu.renderer.draw(scene, w, h, false);
        if (!gpu.renderer.warning().empty())
            throw std::runtime_error(gpu.renderer.warning());
        ComPtr<ID3D11Resource> output;
        gpu.renderer.view()->GetResource(&output);
        gpu.context->CopyResource(back.Get(), output.Get());
        const HRESULT status = chain->Present(1, 0);
        check(status, "present player frame");
        return status != DXGI_STATUS_OCCLUDED;
    }
};
class Audio {
    std::unique_ptr<Media> device_;
    bool started_ = false;
    bool failed_ = false;

  public:
    bool failed() const { return failed_; }
    void stop() {
        if (!std::exchange(started_, false))
            return;
        try {
            device_->stop();
        } catch (const std::exception&) {
            failed_ = true;
        }
    }
    void start(const Playback& p) {
        const auto& tracks = p.scene().audio;
        const double start = p.mediaTime();
        if (failed_ || start > 86400 || std::none_of(tracks.begin(), tracks.end(), [&](const AudioClip& c) {
                return c.gain > 0 && double(c.start) + c.duration > start;
            }))
            return;
        try {
            if (!device_)
                device_ = std::make_unique<Media>();
            device_->play(tracks, float(start));
            started_ = true;
        } catch (const std::exception&) {
            device_.reset();
            failed_ = true;
        }
    }
};

struct Window {
    Playback& playback;
    Transport controls;
    ButtonDevices devices;
    Audio audio;
    AudioRecovery recovery;
    HWND handle = nullptr;
    WINDOWPLACEMENT saved{sizeof(WINDOWPLACEMENT)};
    bool fullscreen = false, minimized = false, dirty = true, closing = false, reset = true;
    bool focused = false;
    std::exception_ptr failure;
    std::wstring caption;

    Window(Playback& p, PlaybackMode mode, bool mute) : playback(p), controls(p, mode, mute) {
        if (!controls.sequence())
            devices.configure(p.runtime().input, p.scene().actions);
    }
    ~Window() {
        if (handle)
            DestroyWindow(handle);
    }
    void title() {
        const bool sequence = controls.sequence();
        std::wstring text = sequence ? L"Sequence" : L"Simulation";
        if (playback.ended())
            text += L" finished  |  Space replay";
        else {
            text += playback.paused() ? L" paused  |  " : L"  |  ";
            text += devices.bound("Space") ? L"F6" : L"Space";
            text += playback.paused() ? L" resume" : L" pause";
        }
        if (sequence)
            text += L"    ← → 5 s";
        else if (playback.paused())
            text += devices.bound("Right") ? L"    F7 one tick" : L"    → one tick";
        if (!playback.scene().audio.empty()) {
            if (audio.failed())
                text += L"    Audio unavailable";
            else if (!controls.muted() && recovery.suspended())
                text += L"    Audio waiting for simulation";
            else {
                text += devices.bound("M") ? L"    F8" : L"    M";
                text += controls.muted() ? L" unmute" : L" mute";
            }
        }
        text += devices.bound("R") ? L"    F9 restart" : L"    R restart";
        text += L"    F11 full screen    Esc close    |    ";
        auto name = wide(playback.scene().name);
        for (auto& ch : name)
            if (ch < L' ')
                ch = L' ';
        text += name;
        if (text != caption) {
            caption = std::move(text);
            SetWindowTextW(handle, caption.c_str());
        }
    }
    void toggleFull() {
        if (!fullscreen) {
            MONITORINFO monitor{sizeof(monitor)};
            if (!GetWindowPlacement(handle, &saved) ||
                !GetMonitorInfoW(MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST), &monitor))
                return;
            fullscreen = true;
            const auto& area = monitor.rcMonitor;
            SetWindowLongPtrW(handle, GWL_STYLE, WS_POPUP | WS_VISIBLE);
            SetWindowPos(handle, HWND_TOP, area.left, area.top, area.right - area.left,
                         area.bottom - area.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
        } else {
            fullscreen = false;
            SetWindowLongPtrW(handle, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
            SetWindowPlacement(handle, &saved);
            SetWindowPos(handle, nullptr, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        }
        dirty = true;
    }
    void key(WPARAM value) {
        if (value == VK_ESCAPE) {
            if (fullscreen)
                toggleFull();
            else
                closing = true;
        } else if (value == VK_F11)
            toggleFull();
        else if (value == VK_SPACE || value == VK_F6) {
            controls.apply(Command::Toggle);
            if (playback.paused())
                devices.reset(playback.runtime().input);
        } else if (value == 'R' || value == VK_F9) {
            controls.apply(Command::Restart);
            devices.reset(playback.runtime().input);
        } else if (value == 'M' || value == VK_F8)
            controls.apply(Command::Mute);
        else if (value == VK_LEFT)
            controls.apply(Command::Back);
        else if (value == VK_RIGHT || (value == VK_F7 && !controls.sequence() && playback.paused())) {
            if (!controls.sequence() && playback.paused() && devices.usesPad())
                devices.poll(playback.runtime().input, GetTickCount64());
            controls.apply(Command::Forward);
        }
    }
    void suspend() {
        focused = false;
        devices.reset(playback.runtime().input);
        controls.loseFocus();
        audio.stop();
    }
    LRESULT message(UINT m, WPARAM w, LPARAM l) {
        switch (m) {
        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = {240, 150};
            return 0;
        case WM_CLOSE:
            closing = true;
            return 0;
        case WM_SIZE:
            minimized = w == SIZE_MINIMIZED || !LOWORD(l) || !HIWORD(l);
            if (minimized)
                suspend();
            dirty = true;
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(handle, &ps);
            EndPaint(handle, &ps);
            dirty = true;
            return 0;
        }
        case WM_DPICHANGED:
            if (!fullscreen) {
                const auto& rect = *reinterpret_cast<RECT*>(l);
                SetWindowPos(handle, nullptr, rect.left, rect.top, rect.right - rect.left,
                             rect.bottom - rect.top, SWP_NOZORDER | SWP_NOACTIVATE);
            }
            return 0;
        case WM_ENTERSIZEMOVE:
        case WM_ENTERMENULOOP:
            // Native move and menu loops can hold the UI thread for seconds.
            audio.stop();
            devices.reset(playback.runtime().input);
            reset = true;
            break;
        case WM_KILLFOCUS:
            suspend();
            return 0;
        case WM_SETFOCUS:
            focused = true;
            return 0;
        case WM_DEVICECHANGE:
            devices.devicesChanged();
            break;
        case WM_SYSKEYDOWN:
        case WM_SYSKEYUP:
        case WM_KEYDOWN:
        case WM_KEYUP: {
            const bool down = m == WM_KEYDOWN || m == WM_SYSKEYDOWN;
            if (focused && !minimized) {
                if (!controls.sequence() &&
                    devices.key(playback.runtime().input, unsigned(w), uint32_t(l), down))
                    return 0;
                if (m == WM_KEYDOWN && !(l & (1L << 30)))
                    key(w);
            }
            if (m == WM_KEYDOWN || m == WM_KEYUP)
                return 0;
            break; // Let Windows handle system combinations such as Alt+F4.
        }
        }
        return DefWindowProcW(handle, m, w, l);
    }

    static LRESULT CALLBACK procedure(HWND hwnd, UINT m, WPARAM w, LPARAM l) noexcept {
        auto* self = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (m == WM_NCCREATE) {
            self = static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            self->handle = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self)
            return DefWindowProcW(hwnd, m, w, l);
        if (m == WM_NCDESTROY) {
            self->handle = nullptr;
            self->closing = true;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return DefWindowProcW(hwnd, m, w, l);
        }
        try {
            return self->message(m, w, l);
        } catch (...) {
            self->failure = std::current_exception();
            self->closing = true;
            return 0;
        }
    }
    void create(int w, int h) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = procedure;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(101));
        wc.lpszClassName = L"MeridianPlayer";
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            throw std::runtime_error("Cannot register the player window.");
        RECT rect{0, 0, w, h}, work{};
        AdjustWindowRectExForDpi(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForSystem());
        long width = rect.right - rect.left, height = rect.bottom - rect.top;
        if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
            width = std::min(width, work.right - work.left);
            height = std::min(height, work.bottom - work.top);
        }
        if (!CreateWindowExW(0, wc.lpszClassName, L"Meridian Player", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                             CW_USEDEFAULT, width, height, nullptr, nullptr, wc.hInstance, this))
            throw std::runtime_error("Cannot create the player window.");
    }
    void run(Screen& screen) {
        auto last = Clock::now();
        bool occluded = false;
        while (!closing) {
            MSG msg;
            while (!closing && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    closing = true;
                    break;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (closing)
                break;
            // A minimized or occluded window still exposes its transport
            // state through the taskbar. Leave the rendering reset pending.
            if ((minimized || occluded) && controls.consumeReset()) {
                reset = true;
                recovery.reset();
                title();
            }
            if (minimized) {
                MsgWaitForMultipleObjectsEx(0, nullptr, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                continue;
            }
            if (occluded) {
                const auto test = screen.chain->Present(0, DXGI_PRESENT_TEST);
                check(test, "test player visibility");
                if (test == DXGI_STATUS_OCCLUDED) {
                    MsgWaitForMultipleObjectsEx(0, nullptr, 120, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                    continue;
                }
                occluded = false;
                reset = true;
            }
            if (controls.consumeReset() || reset) {
                recovery.reset();
                reset = true;
            }
            const auto now = Clock::now();
            if (focused && devices.usesPad())
                devices.poll(playback.runtime().input, GetTickCount64());
            if (!reset && controls.running()) {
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
                RECT client{};
                if (!GetClientRect(handle, &client))
                    throw std::runtime_error("Cannot measure player window.");
                if (client.right > 0 && client.bottom > 0) {
                    occluded = !screen.present(playback.scene(), client.right, client.bottom);
                    dirty = occluded;
                }
            }
            if (occluded) {
                audio.stop();
                if (reset)
                    title();
            } else if (reset) {
                if (focused && controls.running() && !controls.muted() && !recovery.suspended())
                    audio.start(playback);
                title();
                // Initialization, media priming and resizing are outside the time step.
                last = Clock::now();
                reset = false;
            }
            if (!drawn || occluded || !controls.running()) {
                const DWORD delay = occluded ? 120 : controls.running() ? 2 : INFINITE;
                MsgWaitForMultipleObjectsEx(0, nullptr, delay, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            }
        }
        audio.stop();
        if (failure)
            std::rethrow_exception(failure);
    }
};
} // namespace

int show(const Options& options, const Project& project, Playback& playback, int showCommand) {
    Window window(playback, project.mode, options.mute);
    window.create(options.width, options.height);
    Screen screen(window.handle, options.warp);
    window.title();
    if (showCommand != SW_HIDE)
        ShowWindow(window.handle, showCommand);
    if (options.fullscreen)
        window.toggleFull();
    if (GetFocus() != window.handle)
        window.suspend();
    window.run(screen);
    return 0;
}
} // namespace meridian::player
