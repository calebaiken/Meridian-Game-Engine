#include "engine/renderer.hpp"
#include "engine/assets.hpp"
#include "engine/rig.hpp"
#include "engine/shaders.hpp"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <DirectXMath.h>
#include <DirectXPackedVector.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>
#include <tuple>

namespace meridian {
namespace {
using Microsoft::WRL::ComPtr;
using namespace DirectX;

void check(HRESULT hr, const char* action) {
    if (SUCCEEDED(hr))
        return;
    char code[32];
    std::snprintf(code, sizeof(code), " (HRESULT 0x%08X)", unsigned(hr));
    throw std::runtime_error(std::string("D3D11: ") + action + code);
}

ComPtr<ID3DBlob> shader(const char* name, const char* profile) {
    ComPtr<ID3DBlob> code, diagnostic;
    HRESULT hr =
        D3DCompile(rendererShaders, sizeof(rendererShaders) - 1, "Meridian", nullptr, nullptr, name, profile,
                   D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &diagnostic);
    if (FAILED(hr) && diagnostic) {
        throw std::runtime_error(std::string("HLSL ") + name + ": " +
                                 static_cast<const char*>(diagnostic->GetBufferPointer()));
    }
    check(hr, name);
    return code;
}

struct Frame {
    XMFLOAT4X4 vp, invVP, lightVP;
    XMFLOAT4 eyeExposure, sunIntensity, backgroundAmbient, resolution, projection;
    uint32_t dimension, style, selected, flags;
};
// Per-instance stream. The last column of an affine row-vector transform is
// implicit. For S * R the normal matrix is diag(1/S^2) * S * R.
struct Instance {
    XMFLOAT3X4 world;
    XMFLOAT3 invSizeSq;
    uint32_t id;
    XMFLOAT4 tintRoughness;
    XMFLOAT2 metalEmission;
    uint32_t flags, padding;
};
struct GpuVertex {
    Vec3 position;
    uint32_t color;
    PackedVector::XMSHORTN4 normal, tangent;
    float u, v, u1, v1;
};
struct MaterialData {
    XMFLOAT4 colorOpacity, glowNormal, params;
    uint32_t maps, alpha, twoSided, unlit;
    XMFLOAT4 uvU[MapCount], uvV[MapCount];
};
static_assert(sizeof(Frame) == 288 && sizeof(Instance) == 96 && sizeof(GpuVertex) == 48);
static_assert(sizeof(MaterialData) == 224);

static_assert(offsetof(Instance, id) == 60 && offsetof(Instance, flags) == 88);

XMVECTOR point3(Vec3 p) {
    return XMVectorSet(p.x, p.y, p.z, 1);
}
XMVECTOR direction(XMVECTOR v) {
    return XMVectorGetX(XMVector3LengthSq(v)) < 1e-10f ? XMVectorSet(0, 0, 1, 0) : XMVector3Normalize(v);
}
XMVECTOR upFor(XMVECTOR axis) {
    return std::abs(XMVectorGetY(axis)) > .999f ? XMVectorSet(0, 0, 1, 0) : XMVectorSet(0, 1, 0, 0);
}
float linear(float c) {
    return c <= .04045f ? c / 12.92f : std::pow((c + .055f) / 1.055f, 2.4f);
}

struct Target {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11DepthStencilView> dsv;
    ComPtr<ID3D11ShaderResourceView> srv;
    int width = 0, height = 0;
};
using ImageView = ComPtr<ID3D11ShaderResourceView>;
using UploadPool = std::map<std::pair<const Image*, bool>, ImageView>;
struct GpuMaterial {
    ComPtr<ID3D11Buffer> constants;
    std::array<ImageView, MapCount> image;
    unsigned wrap[MapCount]{};
    bool blend = false;
};
struct Part {
    ComPtr<ID3D11Buffer> vertices, indices;
    GpuMaterial material;
    uint32_t count = 0;
    DXGI_FORMAT indexFormat = DXGI_FORMAT_R32_UINT;
    uint32_t opaque = UINT32_MAX, shadow = UINT32_MAX;
};
// Topology, textures and material buffers are shared with the bind pose.
// Different phases in a single draw must have different vertex streams.
struct Animated {
    std::vector<Part> parts;
    uint64_t bytes = 0;
    Vec3 min{}, max{};
    int clip = -1;
    double time = 0;
    bool uploaded = false;
};
struct Asset {
    Model model;
    using Phase = std::pair<int, double>;
    std::map<Phase, size_t> phases;
    std::vector<std::unique_ptr<Animated>> animation;
    std::vector<Part> parts;
    std::string error;
    bool used = false;
    uint64_t bytes = 0;
    uint64_t lastDraw = 0;
};
struct Batch {
    const Part* part;
    uint32_t count = 0, begin = 0, cursor = 0;
};
struct Packet {
    Instance data;
    uint32_t surface = UINT32_MAX, caster = UINT32_MAX;
};
struct Ordered {
    const Part* part;
    float depth;
    uint32_t packet;
    uint32_t surface = 0;
};

// Primitive geometry and normalized imported meshes fit [-.5,.5]^3. Transform
// each clip half-space to local coordinates, then test its maximum over this
// box. Keep intersections, including objects crossing the near plane. D3D's
// z interval is [0,w], unlike its x/y interval [-w,w].
bool intersects(FXMMATRIX localToClip) {
    const auto p = XMMatrixTranspose(localToClip);
    auto keep = [](FXMVECTOR plane) {
        const auto radius = XMVector3Dot(XMVectorAbs(plane), XMVectorReplicate(.50001f));
        return XMVectorGetW(plane) + XMVectorGetX(radius) >= -.00001f;
    };
    return keep(p.r[3] + p.r[0]) && keep(p.r[3] - p.r[0]) && keep(p.r[3] + p.r[1]) && keep(p.r[3] - p.r[1]) &&
           keep(p.r[2]) && keep(p.r[3] - p.r[2]);
}
using AssetKey = std::tuple<Shape, int, std::string>;
constexpr DXGI_FORMAT colorFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr DXGI_FORMAT depthFormat = DXGI_FORMAT_R32_TYPELESS;
} // namespace

struct Renderer::State {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    ComPtr<ID3D11VertexShader> meshVS, shadowVS, fullscreenVS;
    ComPtr<ID3D11PixelShader> surfacePS, shadowPS, backdropPS, finishPS;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> frameBuffer, instanceBuffer;
    size_t instanceCapacity = 0;
    ComPtr<ID3D11SamplerState> compare, screen;
    ComPtr<ID3D11SamplerState> samplers[2][9];
    uint64_t frameIndex = 0;
    bool retroPass = false;
    ComPtr<ID3D11RasterizerState> doubleSided, shadowRaster;
    ComPtr<ID3D11DepthStencilState> depthTest;
    ComPtr<ID3D11BlendState> blend;
    Target color, ids, depth, shadow, output;
    ComPtr<ID3D11Texture2D> idRead, colorRead;
    std::map<AssetKey, Asset> assets;
    std::vector<Packet> packets;
    std::vector<uint32_t> groupIds;
    Pose scratchPose;
    std::vector<GpuVertex> packed;
    std::vector<Batch> surfaces, casters;
    std::vector<Ordered> transparent;
    std::string warning;
    RenderStats stats;

    ComPtr<ID3D11Buffer> buffer(UINT bind, size_t bytes, const void* initial = nullptr) {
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
    template <class T> void upload(ID3D11Buffer* dest, const T& value) {
        D3D11_MAPPED_SUBRESOURCE map{};
        check(dc->Map(dest, 0, D3D11_MAP_WRITE_DISCARD, 0, &map), "update constants");
        std::memcpy(map.pData, &value, sizeof(value));
        dc->Unmap(dest, 0);
    }
    void createPipeline() {
        auto vertex = [&](auto& dest, const char* name) {
            auto code = shader(name, "vs_5_0");
            check(device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &dest),
                  name);
            return code;
        };
        auto pixel = [&](auto& dest, const char* name) {
            auto code = shader(name, "ps_5_0");
            check(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &dest),
                  name);
        };
        auto signature = vertex(meshVS, "meshVS");
        vertex(shadowVS, "shadowVS");
        vertex(fullscreenVS, "fullscreenVS");
        pixel(surfacePS, "surfacePS");
        pixel(shadowPS, "shadowPS");
        pixel(backdropPS, "backdropPS");
        pixel(finishPS, "finishPS");
        const D3D11_INPUT_ELEMENT_DESC elements[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R16G16B16A16_SNORM, 0, UINT(offsetof(GpuVertex, normal)),
             D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TANGENT", 0, DXGI_FORMAT_R16G16B16A16_SNORM, 0, UINT(offsetof(GpuVertex, tangent)),
             D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, UINT(offsetof(GpuVertex, u)),
             D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, UINT(offsetof(GpuVertex, color)),
             D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"WORLD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"WORLD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"WORLD", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"INV_SQ", 0, DXGI_FORMAT_R32G32B32_FLOAT, 1, 48, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"OBJECT_ID", 0, DXGI_FORMAT_R32_UINT, 1, 60, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"TINT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 64, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"MATERIAL", 0, DXGI_FORMAT_R32G32_FLOAT, 1, 80, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"FLAGS", 0, DXGI_FORMAT_R32_UINT, 1, 88, D3D11_INPUT_PER_INSTANCE_DATA, 1}};
        check(device->CreateInputLayout(elements, UINT(std::size(elements)), signature->GetBufferPointer(),
                                        signature->GetBufferSize(), &layout),
              "vertex layout");
        frameBuffer = buffer(D3D11_BIND_CONSTANT_BUFFER, sizeof(Frame));
        D3D11_SAMPLER_DESC sample{};
        sample.AddressU = sample.AddressV = sample.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sample.MaxLOD = D3D11_FLOAT32_MAX;
        sample.MaxAnisotropy = 4;
        sample.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
        constexpr D3D11_TEXTURE_ADDRESS_MODE modes[] = {
            D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_MIRROR};
        for (int i = 0; i < 9; ++i) {
            sample.AddressU = modes[i % 3];
            sample.AddressV = modes[i / 3];
            sample.Filter = D3D11_FILTER_ANISOTROPIC;
            check(device->CreateSamplerState(&sample, &samplers[0][i]), "texture filtering");
            sample.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
            check(device->CreateSamplerState(&sample, &samplers[1][i]), "pixel filtering");
        }
        sample.AddressU = sample.AddressV = sample.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sample.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        check(device->CreateSamplerState(&sample, &screen), "screen filtering");
        sample.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        sample.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
        check(device->CreateSamplerState(&sample, &compare), "shadow filtering");
        D3D11_RASTERIZER_DESC raster{};
        raster.FillMode = D3D11_FILL_SOLID;
        raster.CullMode = D3D11_CULL_NONE;
        raster.DepthClipEnable = TRUE;
        check(device->CreateRasterizerState(&raster, &doubleSided), "raster state");
        raster.SlopeScaledDepthBias = 1.1f;
        raster.DepthBias = 32;
        raster.DepthBiasClamp = .001f;
        check(device->CreateRasterizerState(&raster, &shadowRaster), "shadow bias");
        D3D11_DEPTH_STENCIL_DESC ds{};
        ds.DepthEnable = TRUE;
        ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        ds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        check(device->CreateDepthStencilState(&ds, &depthTest), "depth state");
        D3D11_BLEND_DESC blendDesc{};
        blendDesc.IndependentBlendEnable = TRUE;
        auto& rt = blendDesc.RenderTarget[0];
        rt.BlendEnable = TRUE;
        rt.SrcBlend = D3D11_BLEND_SRC_ALPHA;
        rt.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        rt.BlendOp = D3D11_BLEND_OP_ADD;
        rt.SrcBlendAlpha = D3D11_BLEND_ONE;
        rt.DestBlendAlpha = D3D11_BLEND_ZERO;
        rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        blendDesc.RenderTarget[1].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED;
        check(device->CreateBlendState(&blendDesc, &blend), "sprite blending");
        idRead = staging(1, 1, DXGI_FORMAT_R32_UINT);
    }

    ComPtr<ID3D11Texture2D> staging(int w, int h, DXGI_FORMAT format) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w;
        desc.Height = h;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = format;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> t;
        check(device->CreateTexture2D(&desc, nullptr, &t), "readback allocation");
        return t;
    }
    void resize(Target& dest, int w, int h, DXGI_FORMAT format) {
        if (dest.width == w && dest.height == h)
            return;
        Target next;
        bool z = format == depthFormat;
        D3D11_TEXTURE2D_DESC d{};
        d.Width = w;
        d.Height = h;
        d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
        d.Format = format;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | (z ? D3D11_BIND_DEPTH_STENCIL : D3D11_BIND_RENDER_TARGET);
        check(device->CreateTexture2D(&d, nullptr, &next.texture), "viewport allocation");
        if (z) {
            D3D11_DEPTH_STENCIL_VIEW_DESC v{};
            v.Format = DXGI_FORMAT_D32_FLOAT;
            v.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
            check(device->CreateDepthStencilView(next.texture.Get(), &v, &next.dsv), "depth target");
        } else
            check(device->CreateRenderTargetView(next.texture.Get(), nullptr, &next.rtv), "color target");
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = z ? DXGI_FORMAT_R32_FLOAT : format;
        srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MipLevels = 1;
        check(device->CreateShaderResourceView(next.texture.Get(), &srv, &next.srv), "viewport texture");
        next.width = w;
        next.height = h;
        dest = std::move(next);
    }

    ImageView uploadImage(const Image& image, bool srgb, uint64_t& bytes) {
        if (image.width <= 0 || image.height <= 0 ||
            size_t(image.width) * image.height * 4 != image.rgba.size())
            throw std::runtime_error("Invalid image dimensions");
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = image.width;
        desc.Height = image.height;
        desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ComPtr<ID3D11Texture2D> texture;
        check(device->CreateTexture2D(&desc, nullptr, &texture), "image texture");
        dc->UpdateSubresource(texture.Get(), 0, nullptr, image.rgba.data(), image.width * 4, 0);
        ImageView view;
        check(device->CreateShaderResourceView(texture.Get(), nullptr, &view), "texture view");
        dc->GenerateMips(view.Get());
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
    GpuMaterial uploadMaterial(const Material& src, UploadPool& pool, uint64_t& bytes) {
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
                image = uploadImage(*map.image, srgb, bytes);
            material.image[i] = image;
            material.wrap[i] = unsigned(map.addressU) + 3 * unsigned(map.addressV);
        }
        material.constants = buffer(D3D11_BIND_CONSTANT_BUFFER, sizeof(m), &m);
        bytes += sizeof(m);
        return material;
    }
    void packVertices(const std::vector<Vertex>& vertices) {
        packed.clear();
        packed.reserve(vertices.size());
        for (auto& v : vertices) {
            GpuVertex p{};
            p.position = v.position;
            PackedVector::XMStoreShortN4(&p.normal, XMVectorSetW(point3(v.normal), 0));
            PackedVector::XMStoreShortN4(&p.tangent, XMVectorSetW(point3(v.tangent), v.handedness));
            p.u = v.u;
            p.v = v.v;
            p.u1 = v.u1;
            p.v1 = v.v1;
            p.color = v.color;
            packed.push_back(p);
        }
    }
    Part uploadMesh(const Mesh& mesh, UploadPool& pool, uint64_t& bytes) {
        Part part;
        packVertices(mesh.vertices);
        part.vertices = buffer(D3D11_BIND_VERTEX_BUFFER, packed.size() * sizeof(GpuVertex), packed.data());
        bytes += packed.size() * sizeof(GpuVertex);
        part.count = uint32_t(mesh.indices.size());
        if (mesh.vertices.size() <= 65536) {
            std::vector<uint16_t> compact(mesh.indices.begin(), mesh.indices.end());
            part.indices = buffer(D3D11_BIND_INDEX_BUFFER, compact.size() * 2, compact.data());
            part.indexFormat = DXGI_FORMAT_R16_UINT;
            bytes += compact.size() * 2;
        } else {
            part.indices = buffer(D3D11_BIND_INDEX_BUFFER, mesh.indices.size() * 4, mesh.indices.data());
            bytes += mesh.indices.size() * 4;
        }
        part.material = uploadMaterial(mesh.material, pool, bytes);
        return part;
    }
    Asset& geometry(const Entity& e) {
        bool curved = e.shape == Shape::Sphere || e.shape == Shape::Cylinder;
        bool file = e.shape == Shape::Model || e.shape == Shape::Sprite;
        int detail = curved ? std::clamp(e.segments, 6, 128) : 0;
        AssetKey key{e.shape, detail, file ? e.path : ""};
        auto it = assets.find(key);
        if (it == assets.end()) {
            Asset created;
            UploadPool uploaded;
            ++stats.assetLoads;
            try {
                if (e.shape == Shape::Model) {
                    auto model = loadModel(e.path);
                    for (const auto& mesh : model.meshes)
                        created.parts.push_back(uploadMesh(mesh, uploaded, created.bytes));
                    created.model.rig = std::move(model.rig);
                    created.model.size = model.size;
                    if (created.parts.empty())
                        throw std::runtime_error("Empty model");
                } else {
                    auto mesh = primitive(e.shape, detail);
                    if (e.shape == Shape::Sprite) {
                        mesh.material.maps[Base].image = std::make_shared<Image>(loadImage(e.path));
                        mesh.material.maps[Base].addressU = mesh.material.maps[Base].addressV = Wrap::Clamp;
                        mesh.material.alpha = Alpha::Blend;
                        mesh.material.unlit = true;
                    }
                    created.parts.push_back(uploadMesh(mesh, uploaded, created.bytes));
                }
            } catch (const std::exception& err) {
                if (!file)
                    throw;
                created.error = e.path + " - " + err.what();
                created.parts.clear();
                created.bytes = 0;
                created.parts.push_back(uploadMesh(primitive(Shape::Box, 0), uploaded, created.bytes));
            }
            it = assets.emplace(std::move(key), std::move(created)).first;
        }
        if (!it->second.used) {
            it->second.used = true;
            it->second.lastDraw = frameIndex;
            it->second.phases.clear();
            for (auto& part : it->second.parts)
                part.opaque = part.shadow = UINT32_MAX;
        }
        return it->second;
    }
    Animated& evaluate(Asset& asset, const Animation& a, double seconds, bool& fresh) {
        auto phase = Asset::Phase{a.clip, clipTime(asset.model, a, seconds)};
        auto [it, added] = asset.phases.try_emplace(phase, asset.phases.size());
        size_t i = it->second;
        if (i == asset.animation.size())
            asset.animation.push_back(std::make_unique<Animated>());
        auto& slot = *asset.animation[i];
        if (added) {
            for (auto& part : slot.parts)
                part.opaque = part.shadow = UINT32_MAX;
            if (slot.clip != phase.first || slot.time != phase.second) {
                try {
                    if (!samplePose(asset.model, a, seconds, scratchPose))
                        throw std::runtime_error("Missing animation");
                } catch (...) {
                    asset.phases.erase(it);
                    throw;
                }
                ++stats.posesEvaluated;
                fresh = true;
                slot.clip = phase.first;
                slot.time = phase.second;
                slot.min = scratchPose.min;
                slot.max = scratchPose.max;
                slot.uploaded = false;
            }
        }
        return slot;
    }
    void updatePose(Asset& asset, Animated& slot, const Animation& a, double seconds, bool fresh) {
        if (slot.uploaded)
            return;
        if (!fresh) {
            // The same phase may have first been requested outside the frustum.
            samplePose(asset.model, a, seconds, scratchPose);
            ++stats.posesEvaluated;
        }
        if (scratchPose.vertices.size() != asset.parts.size())
            throw std::runtime_error("Pose topology differs from bind pose");
        if (slot.parts.empty()) {
            slot.parts = asset.parts;
            for (auto& part : slot.parts) {
                part.vertices.Reset();
                part.opaque = part.shadow = UINT32_MAX;
            }
        }
        for (size_t i = 0; i < slot.parts.size(); ++i) {
            auto& part = slot.parts[i];
            packVertices(scratchPose.vertices[i]);
            size_t bytes = packed.size() * sizeof(GpuVertex);
            if (!part.vertices) {
                part.vertices = buffer(D3D11_BIND_VERTEX_BUFFER, bytes);
                slot.bytes += bytes;
            }
            D3D11_MAPPED_SUBRESOURCE mapped{};
            check(dc->Map(part.vertices.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped), "animation stream");
            std::memcpy(mapped.pData, packed.data(), bytes);
            dc->Unmap(part.vertices.Get(), 0);
            stats.animatedBytes += bytes;
        }
        slot.uploaded = true;
    }
    // One prefix sum allocates the exact camera / light ranges in one
    // dynamic vertex buffer. No per-object driver calls or GPU readback.
    void uploadInstances() {
        uint32_t count = 0;
        for (auto* pass : {&surfaces, &casters})
            for (auto& batch : *pass) {
                batch.cursor = batch.begin = count;
                count += batch.count;
            }
        if (!count)
            return;
        stats.uploadBytes = size_t(count) * sizeof(Instance);
        if (instanceCapacity < count || (instanceCapacity > 16384 && count < instanceCapacity / 8)) {
            size_t capacity = 256;
            while (capacity < count)
                capacity *= 2;
            instanceBuffer = buffer(D3D11_BIND_VERTEX_BUFFER, capacity * sizeof(Instance));
            instanceCapacity = capacity;
        }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(dc->Map(instanceBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped), "instance upload");
        auto* output = static_cast<Instance*>(mapped.pData);
        for (const auto& p : packets) {
            if (p.surface != UINT32_MAX)
                output[surfaces[p.surface].cursor++] = p.data;
            if (p.caster != UINT32_MAX)
                output[casters[p.caster].cursor++] = p.data;
        }
        for (const auto& item : transparent)
            output[surfaces[item.surface].cursor++] = packets[item.packet].data;
        dc->Unmap(instanceBuffer.Get(), 0);
    }
    void prepare(const Scene& scene, Frame& frame, const std::unordered_set<uint32_t>* group) {
        packets.clear();
        groupIds.clear();
        const uint32_t primary = frame.selected;
        if (primary && group && !group->empty()) {
            // Host applications may use the entire 32-bit ID range. Only a
            // selection frame uses local indices with an outline bit.
            groupIds = {0, primary};
            frame.selected = 1;
            frame.flags |= 4u;
        }
        surfaces.clear();
        casters.clear();
        transparent.clear();
        warning.clear();
        stats = {};
        ++frameIndex;
        stats.width = color.width;
        stats.height = color.height;
        const auto cameraVP = XMLoadFloat4x4(&frame.vp), lightVP = XMLoadFloat4x4(&frame.lightVP);
        for (auto& [key, asset] : assets)
            asset.used = false;
        const XMVECTOR eye = point3(scene.camera.position);
        const XMVECTOR look = direction(point3(scene.camera.target) - eye);
        const bool flat = scene.dimension == Dimension::Flat;
        auto grouped = [](std::vector<Batch>& groups, Part& part, uint32_t& slot) {
            if (slot == UINT32_MAX) {
                slot = uint32_t(groups.size());
                groups.push_back({&part});
            }
            ++groups[slot].count;
            return slot;
        };
        auto ordered = [&](const Part* part) {
            if (surfaces.empty() || surfaces.back().part != part)
                surfaces.push_back({part});
            ++surfaces.back().count;
            return uint32_t(surfaces.size() - 1);
        };
        for (const auto& e : scene.entities) {
            if (!e.enabled || (e.light.kind != LightKind::Off && e.light.hideMesh))
                continue;
            auto p = e.position, r = e.rotation, s = e.size;
            if (s.x == 0 || s.y == 0 || s.z == 0)
                continue;
            XMMATRIX world = XMMatrixScaling(s.x, s.y, s.z) *
                             XMMatrixRotationRollPitchYaw(XMConvertToRadians(r.x), XMConvertToRadians(r.y),
                                                          XMConvertToRadians(r.z)) *
                             XMMatrixTranslation(p.x, p.y, p.z);
            XMMATRIX bounds = world;
            Asset* source = nullptr;
            Animated* pose = nullptr;
            bool fresh = false;
            if (e.shape == Shape::Model && e.animation.clip >= 0) {
                source = &geometry(e);
                if (!source->error.empty()) {
                    if (warning.empty())
                        warning = source->error;
                } else {
                    try {
                        pose = &evaluate(*source, e.animation, scene.sampleTime, fresh);
                        auto lo = point3(pose->min), hi = point3(pose->max);
                        bounds = XMMatrixScalingFromVector(hi - lo) *
                                 XMMatrixTranslationFromVector((lo + hi) * .5f) * world;
                    } catch (const std::exception& err) {
                        if (warning.empty())
                            warning = e.name + " - " + err.what();
                    }
                }
            }
            const bool visible = intersects(bounds * cameraVP);
            const bool caster = e.castShadow && (frame.flags & 2) && intersects(bounds * lightVP);
            if (visible)
                ++stats.visible;
            else
                ++stats.culled;
            // Static meshes are culled before import. Animated geometry can
            // leave its bind bounds, so cull it after evaluation and before upload.
            if (!visible && !caster)
                continue;
            auto& asset = source ? *source : geometry(e);
            if (pose)
                updatePose(asset, *pose, e.animation, scene.sampleTime, fresh);
            if (warning.empty())
                warning = asset.error;
            Instance object{};
            object.id = e.id;
            if (visible && !groupIds.empty()) {
                object.id = 1;
                if (e.id != primary) {
                    object.id = uint32_t(groupIds.size()) | (group->contains(e.id) ? 0x80000000u : 0u);
                    groupIds.push_back(e.id);
                }
            }
            object.invSizeSq = {1 / (s.x * s.x), 1 / (s.y * s.y), 1 / (s.z * s.z)};
            XMStoreFloat3x4(&object.world, world);
            // An animated mesh can travel far from its bind-space origin.
            float z = XMVectorGetX(XMVector3Dot(bounds.r[3] - eye, look));
            for (auto& part : pose ? pose->parts : asset.parts) {
                object.tintRoughness = {linear(e.color.x), linear(e.color.y), linear(e.color.z), e.roughness};
                object.metalEmission = {e.metallic, e.emission};
                if (!asset.error.empty())
                    object.tintRoughness = {1, .008f, .45f, 1};
                if (packets.size() >= 1'000'000)
                    throw std::runtime_error("More than one million mesh instances in one frame");
                auto& packet = packets.emplace_back();
                packet.data = object;
                if (caster) {
                    ++stats.shadowInstances;
                    packet.caster = grouped(casters, part, part.shadow);
                }
                if (visible) {
                    ++stats.instances;
                    stats.triangles += part.count / 3;
                    if (flat)
                        packet.surface = ordered(&part);
                    else if (part.material.blend)
                        transparent.push_back({&part, z, uint32_t(packets.size() - 1)});
                    else
                        packet.surface = grouped(surfaces, part, part.opaque);
                }
            }
        }
        // A short, bounded grace period prevents repeated imports when an object
        // crosses the frustum. Failed imports never linger once out of view.
        uint64_t idle = 0;
        for (auto& [key, asset] : assets) {
            // Reuse vertex streams at matching occupancy without letting
            // previous peak character counts pin unused animated geometry.
            if (!asset.used)
                asset.phases.clear();
            asset.animation.resize(asset.phases.size());
        }
        std::erase_if(assets, [&](const auto& item) {
            const auto& a = item.second;
            if (!a.used) {
                auto payload = a.bytes + meridian::rigBytes(a.model);
                if (!a.error.empty() || frameIndex - a.lastDraw > 120 || idle + payload > 64ull * 1024 * 1024)
                    return true;
                idle += payload;
            }
            for (const auto& slot : a.animation)
                stats.assetBytes += slot->bytes;
            stats.rigBytes += meridian::rigBytes(a.model);
            stats.assetBytes += a.bytes;
            return false;
        });
        // Sorted cards have to be packed in actual back-to-front order.
        std::stable_sort(transparent.begin(), transparent.end(),
                         [](auto& a, auto& b) { return a.depth > b.depth; });
        for (auto& item : transparent)
            item.surface = ordered(item.part);
        stats.draws = uint32_t(surfaces.size());
        stats.shadowDraws = uint32_t(casters.size());
        uploadInstances();
    }
    Frame constants(const Scene& scene, bool grid, uint32_t selected, bool shadows) const {
        Frame f{};
        const auto& cam = scene.camera;
        const auto& env = scene.environment;
        const float aspect = float(output.width) / output.height;
        const auto eye = point3(cam.position), target = point3(cam.target);
        const auto forward = direction(target - eye), sun = direction(XMVectorSetW(point3(env.sun), 0));
        const float fov = XMConvertToRadians(std::clamp(cam.fov, 1.f, 175.f));
        const float nearZ = .025f, farZ = 4000;
        const float span = std::max(.001f, cam.span);
        const XMMATRIX projection = scene.dimension == Dimension::Flat
                                        ? XMMatrixOrthographicLH(span * aspect, span, nearZ, farZ)
                                        : XMMatrixPerspectiveFovLH(fov, aspect, nearZ, farZ);
        XMFLOAT4X4 proj;
        XMStoreFloat4x4(&proj, projection);
        f.projection = {proj._11, proj._22, proj._33, proj._43};
        const XMMATRIX vp = XMMatrixLookToLH(eye, forward, upFor(forward)) * projection;
        XMStoreFloat4x4(&f.vp, vp);
        XMStoreFloat4x4(&f.invVP, XMMatrixInverse(nullptr, vp));
        const float distance = XMVectorGetX(XMVector3Length(target - eye));
        const float radius =
            std::clamp(1.5f * std::max(aspect, 1.f) * distance * std::tan(fov * .5f), 4.f, 1024.f);
        auto light = XMMatrixLookToLH(target + sun * (3.f * radius), -sun, upFor(sun)) *
                     XMMatrixOrthographicLH(2 * radius, 2 * radius, .02f, 6 * radius);
        XMStoreFloat4x4(&f.lightVP, light);
        f.eyeExposure = {cam.position.x, cam.position.y, cam.position.z, env.exposure};
        XMStoreFloat4(&f.sunIntensity, sun);
        f.sunIntensity.w = env.intensity;
        f.backgroundAmbient = {env.background.x, env.background.y, env.background.z, env.ambient};
        f.resolution = {float(color.width), float(color.height), float(output.width), float(output.height)};
        f.dimension = uint32_t(scene.dimension);
        f.style = uint32_t(scene.style);
        f.selected = selected;
        f.flags = (grid ? 1 : 0) | (shadows ? 2 : 0);
        return f;
    }
    void viewport(const Target& t) {
        D3D11_VIEWPORT vp{0, 0, float(t.width), float(t.height), 0, 1};
        dc->RSSetViewports(1, &vp);
    }
    void fullscreen(ID3D11PixelShader* shader) {
        dc->IASetInputLayout(nullptr);
        dc->VSSetShader(fullscreenVS.Get(), nullptr, 0);
        dc->PSSetShader(shader, nullptr, 0);
        dc->Draw(3, 0);
    }
    void drawMeshes(bool casting) {
        dc->IASetInputLayout(layout.Get());
        dc->VSSetShader(casting ? shadowVS.Get() : meshVS.Get(), nullptr, 0);
        dc->PSSetShader(casting ? shadowPS.Get() : surfacePS.Get(), nullptr, 0);
        const UINT stride = sizeof(GpuVertex), perInstance = sizeof(Instance), offset = 0;
        dc->IASetVertexBuffers(1, 1, instanceBuffer.GetAddressOf(), &perInstance, &offset);
        for (const auto& batch : casting ? casters : surfaces) {
            auto* part = batch.part;
            dc->IASetVertexBuffers(0, 1, part->vertices.GetAddressOf(), &stride, &offset);
            dc->IASetIndexBuffer(part->indices.Get(), part->indexFormat, 0);
            auto& mat = part->material;
            dc->PSSetConstantBuffers(1, 1, mat.constants.GetAddressOf());
            ID3D11ShaderResourceView* resources[MapCount]{};
            ID3D11SamplerState* filtering[MapCount]{};
            for (unsigned i = 0; i < MapCount; ++i) {
                resources[i] = mat.image[i].Get();
                filtering[i] = samplers[retroPass][mat.wrap[i]].Get();
            }
            dc->PSSetShaderResources(5, MapCount, resources);
            dc->PSSetSamplers(3, MapCount, filtering);
            dc->DrawIndexedInstanced(part->count, batch.count, 0, 0, batch.begin);
        }
    }
    void draw(const Scene& scene, int width, int height, bool grid, uint32_t selected,
              const std::unordered_set<uint32_t>* group) {
        if (width < 1 || height < 1 || width > 16384 || height > 16384)
            throw std::runtime_error("Viewport dimensions outside 1..16384");
        const bool retro = scene.style <= Style::Pixel32;
        const bool cinema = scene.style == Style::Cinematic;
        const bool wantShadows =
            scene.environment.shadows && scene.dimension != Dimension::Flat && !scene.entities.empty();
        // 12 bytes per internal pixel (color, IDs, depth). Limit working
        // targets to 96 MiB apart from the light map and final output.
        float scale = std::clamp(scene.renderScale, .25f, 2.f) * (cinema ? 1.5f : 1.f);
        if (retro)
            scale *= std::min(1.f, (scene.style == Style::Pixel16 ? 180.f : 360.f) / height);
        scale = std::min(
            {scale, 8192.f / std::max(width, height), std::sqrt(8388608.f / (float(width) * height))});
        int w = std::max(1, int(std::lround(width * scale))),
            h = std::max(1, int(std::lround(height * scale)));
        ID3D11ShaderResourceView* empty[5 + MapCount]{};
        dc->PSSetShaderResources(0, UINT(std::size(empty)), empty);
        if (output.width != width || output.height != height)
            colorRead.Reset();
        resize(output, width, height, colorFormat);
        resize(color, w, h, colorFormat);
        resize(ids, w, h, DXGI_FORMAT_R32_UINT);
        resize(depth, w, h, depthFormat);
        Frame frame = constants(scene, grid, selected, wantShadows);
        prepare(scene, frame, group);
        const bool shadows = stats.shadowDraws != 0;
        if (shadows) {
            const int n = cinema ? 3072 : (scene.style == Style::Realistic ? 2048 : 1024);
            resize(shadow, n, n, depthFormat);
        } else {
            shadow = {};
            frame.flags &= ~2u;
        }
        stats.shadowSize = shadow.width;
        upload(frameBuffer.Get(), frame);
        dc->VSSetConstantBuffers(0, 1, frameBuffer.GetAddressOf());
        dc->PSSetConstantBuffers(0, 1, frameBuffer.GetAddressOf());
        retroPass = retro;
        ID3D11SamplerState* filtering[] = {compare.Get(), screen.Get()};
        dc->PSSetSamplers(1, 2, filtering);
        dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        dc->GSSetShader(nullptr, nullptr, 0);
        dc->HSSetShader(nullptr, nullptr, 0);
        dc->DSSetShader(nullptr, nullptr, 0);
        dc->OMSetDepthStencilState(depthTest.Get(), 0);
        dc->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        if (shadows) {
            viewport(shadow);
            dc->RSSetState(shadowRaster.Get());
            dc->OMSetRenderTargets(0, nullptr, shadow.dsv.Get());
            dc->ClearDepthStencilView(shadow.dsv.Get(), D3D11_CLEAR_DEPTH, 1, 0);
            drawMeshes(true);
        }
        viewport(color);
        dc->RSSetState(doubleSided.Get());
        dc->OMSetRenderTargets(1, color.rtv.GetAddressOf(), nullptr);
        if (shadows)
            dc->PSSetShaderResources(1, 1, shadow.srv.GetAddressOf());
        fullscreen(backdropPS.Get());
        ID3D11RenderTargetView* targets[] = {color.rtv.Get(), ids.rtv.Get()};
        dc->OMSetRenderTargets(2, targets, depth.dsv.Get());
        constexpr float zero[4]{};
        dc->ClearRenderTargetView(ids.rtv.Get(), zero);
        dc->ClearDepthStencilView(depth.dsv.Get(), D3D11_CLEAR_DEPTH, 1, 0);
        dc->OMSetBlendState(blend.Get(), nullptr, 0xffffffff);
        drawMeshes(false);
        viewport(output);
        dc->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        dc->OMSetRenderTargets(1, output.rtv.GetAddressOf(), nullptr);
        ID3D11ShaderResourceView* inputs[] = {color.srv.Get(), ids.srv.Get(), depth.srv.Get()};
        dc->PSSetShaderResources(2, 3, inputs);
        fullscreen(finishPS.Get());
        dc->OMSetRenderTargets(0, nullptr, nullptr);
        dc->PSSetShaderResources(0, UINT(std::size(empty)), empty);
    }
};

Renderer::Renderer() = default;
Renderer::~Renderer() = default;

void Renderer::init(ID3D11Device* device, ID3D11DeviceContext* context) {
    if (!device || !context || device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0)
        throw std::runtime_error("Meridian requires D3D feature level 11.0 or higher.");
    auto fresh = std::make_unique<State>();
    fresh->device = device;
    fresh->dc = context;
    fresh->createPipeline();
    state = std::move(fresh);
}
void Renderer::clearAssets() {
    if (state)
        state->assets.clear();
}
void Renderer::draw(const Scene& scene, int width, int height, bool grid, uint32_t selected,
                    const std::unordered_set<uint32_t>* group) {
    if (!state)
        throw std::runtime_error("Renderer::init must be called before drawing");
    state->draw(scene, width, height, grid, selected, group);
}
ID3D11ShaderResourceView* Renderer::view() const {
    return state ? state->output.srv.Get() : nullptr;
}
const std::string& Renderer::warning() const {
    static const std::string none;
    return state ? state->warning : none;
}
RenderStats Renderer::stats() const {
    return state ? state->stats : RenderStats{};
}
uint32_t Renderer::pick(const Scene& scene, float nx, float ny) const {
    if (!view() || !(nx >= 0 && nx < 1 && ny >= 0 && ny < 1))
        return 0;
    auto& r = *state;
    UINT x = UINT(nx * r.ids.width), y = UINT(ny * r.ids.height);
    D3D11_BOX texel{x, y, 0, x + 1, y + 1, 1};
    r.dc->CopySubresourceRegion(r.idRead.Get(), 0, 0, 0, 0, r.ids.texture.Get(), 0, &texel);
    D3D11_MAPPED_SUBRESOURCE map{};
    check(r.dc->Map(r.idRead.Get(), 0, D3D11_MAP_READ, 0, &map), "read object ID");
    auto id = *static_cast<const uint32_t*>(map.pData);
    r.dc->Unmap(r.idRead.Get(), 0);
    if (!r.groupIds.empty()) {
        const auto index = id & 0x7fffffffu;
        id = index < r.groupIds.size() ? r.groupIds[index] : 0;
    }
    if (id)
        for (const auto& e : scene.entities)
            if (e.enabled && e.id == id)
                return id;
    return 0;
}
std::vector<uint8_t> Renderer::pixels() const {
    if (!view())
        return {};
    auto& r = *state;
    const size_t pitch = size_t(r.output.width) * 4;
    std::vector<uint8_t> bytes(pitch * r.output.height);
    if (!r.colorRead)
        r.colorRead = r.staging(r.output.width, r.output.height, colorFormat);
    r.dc->CopyResource(r.colorRead.Get(), r.output.texture.Get());
    D3D11_MAPPED_SUBRESOURCE map{};
    check(r.dc->Map(r.colorRead.Get(), 0, D3D11_MAP_READ, 0, &map), "read viewport");
    for (int y = 0; y < r.output.height; y++) {
        auto* row = static_cast<const uint8_t*>(map.pData) + size_t(y) * map.RowPitch;
        std::memcpy(bytes.data() + size_t(y) * pitch, row, pitch);
    }
    r.dc->Unmap(r.colorRead.Get(), 0);
    return bytes;
}
} // namespace meridian
