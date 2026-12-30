#pragma once
#include "engine/files.hpp"
#include "engine/renderer.hpp"
#include <d3d11.h>
#include "engine/com_ptr.hpp"
#include "engine/d3d11/platform.hpp"

namespace meridian::d3d {
// The CLI and standalone player use the same adapter selection and render path.
struct RenderDevice {
    using Driver = ComPtr<ID3D11Device>;
    Driver device;
    ComPtr<ID3D11DeviceContext> context;
    Renderer renderer;
    std::string adapter;
    bool software = false;
    explicit RenderDevice(bool forceWARP) {
        auto init = [&](D3D_DRIVER_TYPE type) {
            D3D_FEATURE_LEVEL feature = D3D_FEATURE_LEVEL_11_0;
            return D3D11CreateDevice(nullptr, type, nullptr, 0, &feature, 1, D3D11_SDK_VERSION,
                                     device.ReleaseAndGetAddressOf(), nullptr,
                                     context.ReleaseAndGetAddressOf());
        };
#ifdef __linux__
        prepareGraphics(forceWARP);
        if (FAILED(init(D3D_DRIVER_TYPE_HARDWARE)))
            throw std::runtime_error("Vulkan device unavailable. Check your Vulkan driver and display.");
#else
        if (forceWARP || FAILED(init(D3D_DRIVER_TYPE_HARDWARE))) {
            if (FAILED(init(D3D_DRIVER_TYPE_WARP)))
                throw std::runtime_error("D3D11 unavailable");
            software = true;
        }
#endif
        ComPtr<IDXGIDevice> gpu;
        ComPtr<IDXGIAdapter> a;
        DXGI_ADAPTER_DESC description{};
        if (SUCCEEDED(device.As(&gpu)) && SUCCEEDED(gpu->GetAdapter(&a)) &&
            SUCCEEDED(a->GetDesc(&description))) {
#ifdef __linux__
            adapter = adapterName(description.Description);
            software = isSoftwareAdapter(adapter);
#else
            adapter = utf8(description.Description);
#endif
        }
#ifdef __linux__
        if (forceWARP && !software)
            throw std::runtime_error("Unable to verify the software Vulkan adapter");
#endif
        renderer.init(device.Get(), context.Get());
    }
};
} // namespace meridian::d3d
