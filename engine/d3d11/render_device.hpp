#pragma once
#include "engine/files.hpp"
#include "engine/renderer.hpp"
#include <d3d11.h>
#include <wrl/client.h>

namespace meridian::d3d {
// The CLI and standalone player use the same adapter selection and render path.
struct RenderDevice {
    using Driver = Microsoft::WRL::ComPtr<ID3D11Device>;
    Driver device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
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
        if (forceWARP || FAILED(init(D3D_DRIVER_TYPE_HARDWARE))) {
            if (FAILED(init(D3D_DRIVER_TYPE_WARP)))
                throw std::runtime_error("D3D11 unavailable");
            software = true;
        }
        Microsoft::WRL::ComPtr<IDXGIDevice> gpu;
        Microsoft::WRL::ComPtr<IDXGIAdapter> a;
        DXGI_ADAPTER_DESC description{};
        if (SUCCEEDED(device.As(&gpu)) && SUCCEEDED(gpu->GetAdapter(&a)) &&
            SUCCEEDED(a->GetDesc(&description)))
            adapter = utf8(description.Description);
        renderer.init(device.Get(), context.Get());
    }
};
} // namespace meridian::d3d
