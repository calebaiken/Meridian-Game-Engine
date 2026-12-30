#pragma once
#include <d3d11.h>
#include "engine/com_ptr.hpp"
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

namespace meridian::d3d {
using meridian::ComPtr;
inline void check(HRESULT hr, const char* action) {
    if (SUCCEEDED(hr))
        return;
    char code[32];
    std::snprintf(code, sizeof(code), " (HRESULT 0x%08X)", unsigned(hr));
    throw std::runtime_error(std::string("D3D11: ") + action + code);
}

// All resources and uploads belong to the renderer's immediate D3D11 context.
struct DeviceContext {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    ComPtr<ID3D11Buffer> buffer(UINT bind, size_t bytes, const void* initial = nullptr) const {
        if (!bytes || bytes > UINT32_MAX)
            throw std::runtime_error("Invalid GPU buffer size");
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = UINT(bytes);
        desc.Usage = initial ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DYNAMIC;
        desc.BindFlags = bind;
        desc.CPUAccessFlags = initial ? 0 : D3D11_CPU_ACCESS_WRITE;
        D3D11_SUBRESOURCE_DATA data{initial};
        ComPtr<ID3D11Buffer> result;
        check(device->CreateBuffer(&desc, initial ? &data : nullptr, &result), "create GPU buffer");
        return result;
    }
    template <class T> void upload(ID3D11Buffer* dest, const T& value) const {
        D3D11_MAPPED_SUBRESOURCE map{};
        check(dc->Map(dest, 0, D3D11_MAP_WRITE_DISCARD, 0, &map), "update constants");
        std::memcpy(map.pData, &value, sizeof(value));
        dc->Unmap(dest, 0);
    }
};
} // namespace meridian::d3d
