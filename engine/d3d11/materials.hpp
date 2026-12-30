#pragma once
#include "engine/d3d11/device.hpp"
#include "engine/assets.hpp"
#include "engine/renderer.hpp"
#include <map>

namespace meridian::d3d {
using ImageView = ComPtr<ID3D11ShaderResourceView>;
using UploadPool = std::map<std::pair<const Image*, bool>, ImageView>;
struct MapSize {
    uint32_t width = 0, height = 0;
};
struct GpuMaterial {
    ComPtr<ID3D11Buffer> constants;
    std::array<ImageView, MapCount> image;
    std::array<MapSize, MapCount> sizes{};
    unsigned wrap[MapCount]{};
    bool blend = false;
};

ID3D11ShaderResourceView* displayColor(const DeviceContext&, const ImageView& source, ImageView& preview,
                                       MapSize, int& width, int& height);
GpuMaterial uploadMaterial(const DeviceContext&, const Material&, UploadPool&, uint64_t& bytes);

// Scene materials override geometry without cloning vertex, index or pose buffers.
// A scalar edit replaces the small constant buffer and leaves decoded maps resident.
class MaterialLibrary {
    struct Entry {
        SurfaceMaterial source;
        GpuMaterial binding;
        std::string error;
        const SurfaceMaterial* pending = nullptr;
        bool used = false;
    };
    struct Map {
        ImageView resource, preview;
        MapSize size;
        uint64_t bytes = 0;
        bool used = false;
    };
    std::map<uint32_t, Entry> entries;
    std::map<std::pair<std::string, bool>, Map> textures;
    GpuMaterial build(const DeviceContext&, const SurfaceMaterial&, RenderStats&);
    void keepMaps(const SurfaceMaterial&);

  public:
    void begin(const std::vector<SurfaceMaterial>&);
    const GpuMaterial* resolve(const DeviceContext&, uint32_t, RenderStats&, std::string& warning);
    void finish(RenderStats&);
    ID3D11ShaderResourceView* colorPreview(const DeviceContext&, const std::string&, int& width, int& height);
    void reload(const std::string& path);
    void clear();
};
} // namespace meridian::d3d
