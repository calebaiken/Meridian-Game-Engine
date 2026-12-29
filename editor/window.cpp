#include "editor/studio.hpp"
#include "engine/files.hpp"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include <d3d11.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <wrl/client.h>
#include <chrono>
#include <iostream>
#include <algorithm>
using Microsoft::WRL::ComPtr;
using namespace meridian;

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);
int meridianCommand(int argc, wchar_t** argv);
namespace {
Studio* app = nullptr;
int pendingW = 0, pendingH = 0;
bool minimized = false, quit = false;
void ok(HRESULT r) {
    if (FAILED(r))
        throw std::runtime_error("Direct3D 11 failed (" + std::to_string(r) + ")");
}
LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, w, l))
        return 1;
    switch (msg) {
    case WM_SIZE:
        minimized = w == SIZE_MINIMIZED;
        if (!minimized) {
            pendingW = LOWORD(l);
            pendingH = HIWORD(l);
        }
        return 0;
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = {920, 610};
        return 0;
    case WM_DPICHANGED: {
        auto r = reinterpret_cast<RECT*>(l);
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_DROPFILES: {
        auto drop = reinterpret_cast<HDROP>(w);
        try {
            wchar_t name[32768];
            UINT count = DragQueryFileW(drop, 0xffffffff, nullptr, 0);
            for (UINT i = 0; app && i < count; i++)
                if (DragQueryFileW(drop, i, name, 32768))
                    app->import(utf8(name));
        } catch (const std::exception& e) {
            if (app)
                app->alert(e.what());
        }
        DragFinish(drop);
        return 0;
    }
    case WM_SYSCOMMAND:
        if ((w & 0xfff0) == SC_KEYMENU)
            return 0;
        break;
    case WM_CLOSE:
        if (!app || app->mayClose())
            quit = true;
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}
struct Display {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGISwapChain> swap;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11Texture2D> buffer;
    void init(HWND win) {
        DXGI_SWAP_CHAIN_DESC d{};
        d.BufferCount = 2;
        d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.OutputWindow = win;
        d.Windowed = TRUE;
        d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        auto create = [&](D3D_DRIVER_TYPE type) {
            return D3D11CreateDeviceAndSwapChain(nullptr, type, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &d,
                                                 &swap, &device, nullptr, &ctx);
        };
        if (FAILED(create(D3D_DRIVER_TYPE_HARDWARE)))
            ok(create(D3D_DRIVER_TYPE_WARP));
        resize();
    }
    void resize() {
        if (target && pendingW && pendingH) {
            ctx->OMSetRenderTargets(0, nullptr, nullptr);
            buffer.Reset();
            target.Reset();
            ok(swap->ResizeBuffers(0, pendingW, pendingH, DXGI_FORMAT_UNKNOWN, 0));
        }
        pendingW = pendingH = 0;
        if (!target) {
            ok(swap->GetBuffer(0, IID_PPV_ARGS(&buffer)));
            ok(device->CreateRenderTargetView(buffer.Get(), nullptr, &target));
        }
    }
    // Regression capture reads the actual editor back buffer before Present.
    void capture(const std::wstring& dest) {
        D3D11_TEXTURE2D_DESC d{};
        buffer->GetDesc(&d);
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        d.BindFlags = d.MiscFlags = 0;
        ComPtr<ID3D11Texture2D> copy;
        ok(device->CreateTexture2D(&d, nullptr, &copy));
        ctx->CopyResource(copy.Get(), buffer.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        ok(ctx->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &m));
        if (fs::exists(dest))
            throw std::runtime_error("Capture path exists");
        std::ofstream out(fs::path(dest), std::ios::binary);
        BITMAPFILEHEADER file{0x4d42, 54 + 4 * d.Width * d.Height, 0, 0, 54};
        BITMAPINFOHEADER info{40, LONG(d.Width), -LONG(d.Height), 1, 32, BI_RGB};
        out.write((char*)&file, sizeof(file));
        out.write((char*)&info, sizeof(info));
        std::vector<unsigned char> line(4 * d.Width);
        for (UINT y = 0; y < d.Height; y++) {
            memcpy(line.data(), (BYTE*)m.pData + y * m.RowPitch, line.size());
            for (UINT x = 0; x < d.Width; x++)
                std::swap(line[4 * x], line[4 * x + 2]);
            out.write((char*)line.data(), line.size());
        }
        ctx->Unmap(copy.Get(), 0);
        out.close();
        if (!out)
            throw std::runtime_error("Could not save capture");
    }
};
int run(HINSTANCE module, int show) {
    int n = 0;
    auto args = CommandLineToArgvW(GetCommandLineW(), &n);
    if (!args)
        return 1;
    if (n > 1 && (!wcscmp(args[1], L"--bridge") || !wcscmp(args[1], L"--cli"))) {
        int skip = wcscmp(args[1], L"--bridge") == 0 ? 2 : 1;
        int status = meridianCommand(n - skip, args + skip);
        LocalFree(args);
        return status;
    }
    std::wstring capture, file;
    for (int i = 1; i < n; i++) {
        if (std::wstring(args[i]) == L"--snapshot" && i + 1 < n)
            capture = args[++i];
        else
            file = args[i];
    }
    LocalFree(args);
    ImGui_ImplWin32_EnableDpiAwareness();
    WNDCLASSEXW wc{sizeof(wc), CS_CLASSDC, wndProc,           0,
                   0,          module,     nullptr,           LoadCursor(nullptr, IDC_ARROW),
                   nullptr,    nullptr,    L"MeridianStudio", nullptr};
    wc.hIcon = LoadIconW(module, MAKEINTRESOURCEW(101));
    wc.hIconSm = static_cast<HICON>(LoadImageW(module, MAKEINTRESOURCEW(101), IMAGE_ICON, 16, 16, LR_SHARED));
    RegisterClassExW(&wc);
    RECT area{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    int w = capture.empty() ? std::min(1560L, area.right - area.left - 24) : 1440;
    int h = capture.empty() ? std::min(980L, area.bottom - area.top - 24) : 900;
    auto win = CreateWindowW(wc.lpszClassName, L"Meridian   |   Game Engine", WS_OVERLAPPEDWINDOW,
                             (area.right + area.left - w) / 2, (area.bottom + area.top - h) / 2, w, h,
                             nullptr, nullptr, module, nullptr);
    if (!win)
        throw std::runtime_error("Window creation failed");
    BOOL dark = TRUE;
    DwmSetWindowAttribute(win, 20, &dark, sizeof(dark));
    DragAcceptFiles(win, TRUE);
    Display display;
    display.init(win);
    ImGui::CreateContext();
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().LogFilename = nullptr;
    ImGui_ImplWin32_Init(win);
    ImGui_ImplDX11_Init(display.device.Get(), display.ctx.Get());
    {
        Studio studio;
        app = &studio;
        studio.init(win, display.device.Get(), display.ctx.Get());
        if (!file.empty())
            studio.open(utf8(file));
        if (capture.empty()) {
            ShowWindow(win, show);
            UpdateWindow(win);
        }
        using clock = std::chrono::steady_clock;
        auto last = clock::now();
        int settle = 5, frames = 0;
        while (!quit) {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT)
                    quit = true;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                settle = 3;
            }
            if (quit)
                break;
            if (minimized || (capture.empty() && settle == 0 && !studio.busy() &&
                              !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive())) {
                MsgWaitForMultipleObjectsEx(0, nullptr, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                last = clock::now();
                continue;
            }
            if (pendingW && pendingH)
                display.resize();
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGui::NewFrame();
            const auto now = clock::now();
            const double dt = std::chrono::duration<double>(now - last).count();
            last = now;
            studio.frame(dt);
            ImGui::Render();
            const float clear[] = {.07f, .065f, .08f, 1};
            display.ctx->OMSetRenderTargets(1, display.target.GetAddressOf(), nullptr);
            display.ctx->ClearRenderTargetView(display.target.Get(), clear);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            if (!capture.empty() && ++frames >= 4) {
                display.capture(capture);
                break;
            }
            ok(display.swap->Present(1, 0));
            if (settle > 0)
                settle--;
        }
        app = nullptr;
    }
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    DestroyWindow(win);
    UnregisterClassW(wc.lpszClassName, module);
    return 0;
}
} // namespace
int WINAPI wWinMain(HINSTANCE h, HINSTANCE, PWSTR, int show) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int code = 0;
    try {
        code = run(h, show);
    } catch (const std::exception& e) {
        if (wcsstr(GetCommandLineW(), L"--snapshot")) {
            std::cerr << e.what();
            OutputDebugStringA(e.what());
        } else
            MessageBoxW(nullptr, wide(e.what()).c_str(), L"Meridian", MB_OK | MB_ICONERROR);
        code = 1;
    }
    CoUninitialize();
    return code;
}
