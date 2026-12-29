#pragma once
#include "engine/d3d11/device.hpp"
#include "engine/renderer.hpp"
#include <array>

namespace meridian::d3d {
// One cached environment per renderer. The caller supplies the linear clamp
// sampler in s2. A failed load is retried on explicit reload or path change.
class Sky {
    struct Data {
        float cosine, sine, gain, maxLod;
        std::array<std::array<float, 4>, 9> sh;
    } data{};
    static_assert(sizeof(Data) == 160);

    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11ShaderResourceView> panorama, reflections, dfg;
    std::string source, error;
    uint64_t bytes = 0;
    float yaw = 0;
    void load(const DeviceContext&, const Environment&);
    void update(const DeviceContext&, const Environment&);

  public:
    Sky() = default;
    Sky(const Sky&) = delete;
    Sky& operator=(const Sky&) = delete;
    ~Sky() { clear(); }
    // Binds PS b3, t12..14 and s8. Directional lookups apply inverse yaw.
    bool bind(const DeviceContext&, const Environment&, RenderStats&, std::string& warning);
    void clear();
    void reload(const std::string& path);
};
} // namespace meridian::d3d
