#include "engine/d3d11/materials.hpp"
#include <DirectXMath.h>
#include <algorithm>
#include <cmath>

namespace meridian::d3d {
namespace {
using namespace DirectX;
struct MaterialData {
    XMFLOAT4 colorOpacity, glowNormal, params;
    uint32_t maps, alpha, twoSided, unlit;
    XMFLOAT4 uvU[MapCount], uvV[MapCount];
};

static_assert(sizeof(MaterialData) == 224);
ImageView uploadImage(const DeviceContext& ctx, const Image& image, bool srgb, uint64_t& bytes) {
    if (image.width <= 0 || image.height <= 0 || size_t(image.width) * image.height * 4 != image.rgba.size())
        throw std::runtime_error("Invalid image dimensions");
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = image.width;
    desc.Height = image.height;
    desc.ArraySize = desc.SampleDesc.Count = 1;
    // A color texture may also be displayed directly in the editor. Two
    // typed views share the same storage and generated mip chain.
    desc.Format = srgb ? DXGI_FORMAT_R8G8B8A8_TYPELESS : DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    ComPtr<ID3D11Texture2D> texture;
    check(ctx.device->CreateTexture2D(&desc, nullptr, &texture), "image texture");
    ctx.dc->UpdateSubresource(texture.Get(), 0, nullptr, image.rgba.data(), image.width * 4, 0);
    ImageView view;
    D3D11_SHADER_RESOURCE_VIEW_DESC sampling{};
    sampling.Format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
    sampling.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sampling.Texture2D.MipLevels = UINT(-1);
    check(ctx.device->CreateShaderResourceView(texture.Get(), &sampling, &view), "texture view");
    ctx.dc->GenerateMips(view.Get());
    unsigned w = image.width, h = image.height;
    for (;;) {
        bytes += size_t(w) * h * 4;
        if (w == 1 && h == 1)
            break;
        w = std::max(1u, w / 2);
        h = std::max(1u, h / 2);
    }
    return view;
}

float sRGB(float x) {
    return x <= .04045f ? x / 12.92f : std::pow((x + .055f) / 1.055f, 2.4f);
}
using Paths = std::array<const std::string*, MapCount>;
Paths paths(const SurfaceMaterial& m) {
    return {&m.albedo, &m.normal, &m.orm, &m.orm, &m.emissive};
}
bool colorMap(unsigned slot) {
    return slot == Base || slot == Emissive;
}
} // namespace
// The editor uses an uncorrected UNORM target, so expose the original
// encoded bytes without copying the texture or applying sRGB transfer twice.
ID3D11ShaderResourceView* displayColor(const DeviceContext& ctx, const ImageView& source, ImageView& preview,
                                       MapSize size, int& width, int& height) {
    if (!source)
        return nullptr;
    if (!preview) {
        ComPtr<ID3D11Resource> texture;
        source->GetResource(&texture);
        D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        desc.Texture2D.MipLevels = 1;
        if (FAILED(ctx.device->CreateShaderResourceView(texture.Get(), &desc, &preview)))
            return nullptr;
    }
    width = int(size.width);
    height = int(size.height);
    return preview.Get();
}

ID3D11ShaderResourceView* MaterialLibrary::colorPreview(const DeviceContext& ctx, const std::string& path,
                                                        int& width, int& height) {
    const auto it = textures.find({path, true});
    if (it == textures.end())
        return nullptr;
    auto& map = it->second;
    return displayColor(ctx, map.resource, map.preview, map.size, width, height);
}

GpuMaterial uploadMaterial(const DeviceContext& ctx, const Material& src, UploadPool& pool, uint64_t& bytes) {
    GpuMaterial material;
    MaterialData m{};
    m.colorOpacity = {src.color.x, src.color.y, src.color.z, src.opacity};
    m.glowNormal = {src.emissive.x, src.emissive.y, src.emissive.z, src.normalScale};
    m.params = {src.metallic, src.roughness, src.occlusionStrength, src.cutoff};
    m.alpha = uint32_t(src.alpha);
    m.twoSided = src.doubleSided;
    m.unlit = src.unlit;
    material.blend = src.alpha == Alpha::Blend;
    for (unsigned i = 0; i < MapCount; ++i) {
        const auto& map = src.maps[i];
        if (!map.image)
            continue;
        m.maps |= 1u << i;
        m.uvU[i] = {map.u.x, map.u.y, map.u.z, float(map.channel)};
        m.uvV[i] = {map.v.x, map.v.y, map.v.z, 0};
        bool srgb = i == Base || i == Emissive;
        auto& image = pool[{map.image.get(), srgb}];
        if (!image)
            image = uploadImage(ctx, *map.image, srgb, bytes);
        material.image[i] = image;
        material.sizes[i] = {uint32_t(map.image->width), uint32_t(map.image->height)};
        material.wrap[i] = unsigned(map.addressU) + 3 * unsigned(map.addressV);
    }
    material.constants = ctx.buffer(D3D11_BIND_CONSTANT_BUFFER, sizeof(m), &m);
    bytes += sizeof(m);
    return material;
}

GpuMaterial MaterialLibrary::build(const DeviceContext& ctx, const SurfaceMaterial& s, RenderStats& stats) {
    MaterialData data{};
    data.colorOpacity = {1, 1, 1, s.opacity};
    const float glow = s.emissive.empty() ? 0 : s.glow;
    data.glowNormal = {sRGB(s.glowColor.x) * glow, sRGB(s.glowColor.y) * glow, sRGB(s.glowColor.z) * glow,
                       s.normalScale};
    data.params = {s.orm.empty() ? 0.f : 1.f, 1, s.occlusion, s.cutoff};
    data.alpha = uint32_t(s.alpha);
    data.twoSided = 1;
    data.unlit = s.unlit;
    GpuMaterial mat;
    mat.blend = s.alpha == Alpha::Blend;
    const auto files = paths(s);
    for (unsigned i = 0; i < MapCount; ++i) {
        if (files[i]->empty())
            continue;
        data.maps |= 1u << i;
        data.uvU[i] = {s.uScale, 0, 0, 0};
        data.uvV[i] = {0, s.vScale, 0, 0};
        auto& map = textures[{*files[i], colorMap(i)}];
        if (!map.resource) {
            uint64_t bytes = 0;
            const auto image = loadImage(*files[i]);
            map.resource = uploadImage(ctx, image, colorMap(i), bytes);
            map.size = {uint32_t(image.width), uint32_t(image.height)};
            map.bytes = bytes;
            ++stats.mapLoads;
        }
        map.used = true;
        mat.image[i] = map.resource;
        mat.sizes[i] = map.size;
    }
    mat.constants = ctx.buffer(D3D11_BIND_CONSTANT_BUFFER, sizeof(data), &data);
    ++stats.materialUpdates;
    return mat;
}
void MaterialLibrary::begin(const std::vector<SurfaceMaterial>& defs) {
    for (auto& [id, entry] : entries) {
        entry.pending = nullptr;
        entry.used = false;
    }
    for (auto& [key, map] : textures)
        map.used = false;
    for (const auto& def : defs)
        entries[def.id].pending = &def;
}
void MaterialLibrary::keepMaps(const SurfaceMaterial& s) {
    const auto files = paths(s);
    for (unsigned i = 0; i < MapCount; ++i)
        if (!files[i]->empty()) {
            auto it = textures.find({*files[i], colorMap(i)});
            if (it != textures.end())
                it->second.used = true;
        }
}
const GpuMaterial* MaterialLibrary::resolve(const DeviceContext& ctx, uint32_t id, RenderStats& stats,
                                            std::string& warning) {
    auto it = entries.find(id);
    if (it == entries.end() || !it->second.pending) {
        if (warning.empty())
            warning = "Unknown material " + std::to_string(id);
        return nullptr;
    }
    auto& entry = it->second;
    if (!entry.used) {
        entry.used = true;
        const auto& s = *entry.pending;
        if (entry.source != s) {
            entry.source = s;
            entry.error.clear();
            try {
                entry.binding = build(ctx, s, stats);
            } catch (const std::exception& ex) {
                entry.binding = {};
                entry.error = "Material " + s.name + " - " + ex.what();
            }
        } else
            keepMaps(s);
    }
    if (!entry.error.empty() && warning.empty())
        warning = entry.error;
    return entry.binding.constants ? &entry.binding : nullptr;
}
void MaterialLibrary::finish(RenderStats& stats) {
    std::erase_if(entries, [](const auto& item) { return !item.second.used; });
    std::erase_if(textures, [](const auto& item) { return !item.second.used; });
    for (auto& [id, s] : entries) {
        s.pending = nullptr;
        if (s.binding.constants)
            stats.assetBytes += sizeof(MaterialData);
    }
    for (const auto& [key, map] : textures)
        stats.assetBytes += map.bytes;
}
void MaterialLibrary::reload(const std::string& path) {
    textures.erase({path, true});
    textures.erase({path, false});
    std::erase_if(entries, [&](const auto& item) {
        for (auto* p : paths(item.second.source))
            if (*p == path)
                return true;
        return false;
    });
}
void MaterialLibrary::clear() {
    entries.clear();
    textures.clear();
}
} // namespace meridian::d3d
