#include "engine/renderer.hpp"
#include "engine/subpixel.hpp"
#include "engine/assets.hpp"
#include "engine/bevel.hpp"
#include "engine/box.hpp"
#include "engine/camera.hpp"
#include "engine/curve_detail.hpp"
#include "engine/d3d11/materials.hpp"
#include "engine/d3d11/lights.hpp"
#include "engine/d3d11/profile.hpp"
#include "engine/d3d11/sky.hpp"
#include "engine/pose_lookup.hpp"
#include "engine/rig.hpp"
#include "engine/shutter.hpp"
#include "engine/sprites.hpp"
#include "meridian/shaders.hpp"
#include <d3d11.h>
#include <DirectXMath.h>
#include <DirectXPackedVector.h>
#include "engine/com_ptr.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <tuple>

namespace meridian {
namespace {
using namespace DirectX;

using namespace d3d;

struct Frame {
    XMFLOAT4X4 vp, invVP, lightVP;
    XMFLOAT4 eyeExposure, sunIntensity, backgroundAmbient, resolution, projection;
    XMFLOAT4 sunlight, fog, post, cameraAxis, pupil, eyeOffset, sunBounds;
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
    uint32_t flags, tile; // Sprite cell (bit 2) or animated model alpha (bit 3).
};
struct GpuVertex {
    Vec3 position;
    uint32_t color;
    PackedVector::XMSHORTN4 normal, tangent;
    float u, v, u1, v1;
};
static_assert(sizeof(Frame) == 400 && sizeof(Instance) == 96 && sizeof(GpuVertex) == 48);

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
int sunMapSize(Style style) {
    return style == Style::Cinematic ? 3072 : (style == Style::Realistic ? 2048 : 1024);
}
int localMapSize(Style style) {
    return style == Style::Cinematic ? 768 : (style == Style::Realistic ? 512 : 256);
}

struct Target {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11DepthStencilView> dsv, readOnly;
    ComPtr<ID3D11ShaderResourceView> srv;
    int width = 0, height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
};
struct Part {
    ComPtr<ID3D11Buffer> vertices, indices;
    GpuMaterial material;
    uint32_t count = 0;
    DXGI_FORMAT indexFormat = DXGI_FORMAT_R32_UINT;
    uint32_t opaque = UINT32_MAX, shadow = UINT32_MAX;
};
// Topology, textures and material buffers are shared with the bind pose.
// Only phases that deform geometry need their own vertex streams.
struct Animated {
    std::vector<Part> parts;
    std::vector<std::array<float, 4>> baseColors;
    uint64_t bytes = 0, lastDraw = 0;
    Vec3 min{}, max{};
    detail::PosePhase phase{-1, 0};
    bool uploaded = false, usesBindGeometry = false;
    void releaseStream() {
        std::vector<Part>().swap(parts);
        bytes = 0;
        uploaded = false;
    }
};
struct Asset {
    Model model;
    ImageView spriteDisplay;
    using Phase = detail::PosePhase;
    std::map<Phase, size_t> phases;
    std::vector<std::unique_ptr<Animated>> animation;
    std::vector<Part> parts;
    std::string error;
    bool used = false;
    uint64_t bytes = 0;
    uint64_t lastDraw = 0;
};
// A flat layer is drawn in authored order. Closed primitives have one
// exterior silhouette. An imported mesh can be concave or have many parts,
// so only its own parts share depth, never a previous layer's depth.
enum class Coverage { Card, Convex, BeginModel, ContinueModel };
struct Batch {
    const Part* part;
    const GpuMaterial* material;
    uint32_t count = 0, begin = 0, cursor = 0;
    uint32_t faces = 0;
    Coverage coverage = Coverage::Card;
};
struct Packet {
    Instance data;
    uint32_t surface = UINT32_MAX, caster = UINT32_MAX, local = UINT32_MAX;
};
struct Ordered {
    const Part* part;
    const GpuMaterial* material;
    float depth;
    uint32_t packet;
    uint32_t surface = 0;
};

// Primitive geometry and normalized imported meshes fit [-.5,.5]^3. Transform
// each clip half-space to local coordinates, then test its maximum over this
// box. Keep intersections, including objects crossing the near plane. D3D's
// z interval is [0,w], unlike its x/y interval [-w,w].
bool intersects(FXMMATRIX localToClip, float depthTolerance = .00001f) {
    const auto p = XMMatrixTranspose(localToClip);
    auto keep = [](FXMVECTOR plane, float tolerance = .00001f) {
        const auto radius = XMVector3Dot(XMVectorAbs(plane), XMVectorReplicate(.50001f));
        return XMVectorGetW(plane) + XMVectorGetX(radius) >= -tolerance;
    };
    return keep(p.r[3] + p.r[0]) && keep(p.r[3] - p.r[0]) && keep(p.r[3] + p.r[1]) && keep(p.r[3] - p.r[1]) &&
           keep(p.r[2], depthTolerance) && keep(p.r[3] - p.r[2], depthTolerance);
}
XMMATRIX meshTransform(const Entity& e) {
    const auto p = e.position, r = e.rotation, s = e.size;
    return XMMatrixScaling(s.x, s.y, s.z) *
           XMMatrixRotationRollPitchYaw(XMConvertToRadians(r.x), XMConvertToRadians(r.y),
                                        XMConvertToRadians(r.z)) *
           XMMatrixTranslation(p.x, p.y, p.z);
}
XMMATRIX meshBounds(Vec3 minimum, Vec3 maximum, FXMMATRIX world) {
    auto lo = point3(minimum), hi = point3(maximum);
    return XMMatrixScalingFromVector(hi - lo) * XMMatrixTranslationFromVector((lo + hi) * .5f) * world;
}
struct Visibility {
    bool visible, caster;
    uint32_t faces;
    bool needed() const { return visible || caster || faces; }
};
struct AssetKey {
    Shape shape;
    int detail;
    std::string path;
    BoxTaper taper{};
    auto operator<=>(const AssetKey&) const = default;
};
constexpr DXGI_FORMAT colorFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr DXGI_FORMAT depthFormat = DXGI_FORMAT_R32_TYPELESS;
constexpr DXGI_FORMAT accumulationFormat = DXGI_FORMAT_R32G32B32A32_FLOAT;
constexpr int accumulationStride = 16;
void checkViewport(int width, int height) {
    if (width < 1 || height < 1 || width > 16384 || height > 16384)
        throw std::runtime_error("Viewport width and height must each be 1 to 16,384 pixels.");
}
} // namespace

struct Renderer::State : d3d::DeviceContext {
    std::unique_ptr<d3d::FrameProfiler> profiler;
    d3d::MaterialLibrary library;
    SpriteLibrary spriteLibrary;
    d3d::Sky sky;
    d3d::LightGrid lights;
    ComPtr<ID3D11VertexShader> meshVS, shadowVS, fullscreenVS;
    ComPtr<ID3D11PixelShader> surfacePS, shadowPS, backdropPS, finishPS, accumulatePS, contactPS;
    ComPtr<ID3D11PixelShader> bloomExtractPS, bloomReducePS, bloomExpandPS;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> frameBuffer, instanceBuffer;
    size_t instanceCapacity = 0;
    ComPtr<ID3D11SamplerState> compare, screen;
    ComPtr<ID3D11SamplerState> samplers[2][9];
    uint64_t frameIndex = 0;
    bool retroPass = false, ready = false;
    ComPtr<ID3D11RasterizerState> doubleSided, frontOnly, shadowRaster;
    ComPtr<ID3D11DepthStencilState> depthTest, covered;
    ComPtr<ID3D11BlendState> blend, additive, subtract;
    Target color, ids, depth, shadow, localShadow, output, accumulation, indirect;
    static constexpr unsigned maxBloomLevels = 6;
    Target bloom[maxBloomLevels];
    ComPtr<ID3D11Texture2D> idRead, colorRead;
    std::map<AssetKey, Asset> assets;
    std::vector<Packet> packets;
    std::vector<uint32_t> groupIds;
    // Alternating pure color and deformed models should keep vertex capacity.
    Pose scratchPose, scratchColors;
    PoseWorkspace poseWorkspace;
    detail::PoseLookup poseLookup;
    std::vector<GpuVertex> packed;
    std::vector<Batch> surfaces, casters, localCasters;
    size_t opaqueEnd = 0;
    std::vector<Ordered> transparent;
    std::string warning;
    RenderStats stats;

    void createPipeline() {
        auto vertex = [&](auto& dest, const auto& data, const char* name) {
            check(device->CreateVertexShader(data, sizeof(data), nullptr, &dest), name);
        };
        auto pixel = [&](auto& dest, const auto& data, const char* name) {
            check(device->CreatePixelShader(data, sizeof(data), nullptr, &dest), name);
        };
        vertex(meshVS, shaders::meshVS, "meshVS");
        vertex(shadowVS, shaders::shadowVS, "shadowVS");
        vertex(fullscreenVS, shaders::fullscreenVS, "fullscreenVS");
        pixel(surfacePS, shaders::surfacePS, "surfacePS");
        pixel(shadowPS, shaders::shadowPS, "shadowPS");
        pixel(backdropPS, shaders::backdropPS, "backdropPS");
        pixel(finishPS, shaders::finishPS, "finishPS");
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
            {"FLAGS", 0, DXGI_FORMAT_R32G32_UINT, 1, 88, D3D11_INPUT_PER_INSTANCE_DATA, 1}};
        check(device->CreateInputLayout(elements, UINT(std::size(elements)), shaders::meshVS,
                                        sizeof(shaders::meshVS), &layout),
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
        raster.CullMode = D3D11_CULL_BACK;
        check(device->CreateRasterizerState(&raster, &frontOnly), "flat solid raster state");
        raster.CullMode = D3D11_CULL_NONE;
        raster.SlopeScaledDepthBias = 1.1f;
        raster.DepthBias = 32;
        raster.DepthBiasClamp = .001f;
        check(device->CreateRasterizerState(&raster, &shadowRaster), "shadow bias");
        D3D11_DEPTH_STENCIL_DESC ds{};
        ds.DepthEnable = TRUE;
        ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        ds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        check(device->CreateDepthStencilState(&ds, &depthTest), "depth state");
        ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        ds.DepthFunc = D3D11_COMPARISON_GREATER;
        check(device->CreateDepthStencilState(&ds, &covered), "coverage test");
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
        blendDesc.RenderTarget[2].RenderTargetWriteMask =
            D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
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
        if (dest.width == w && dest.height == h && dest.format == format)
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
        next.format = format;
        dest = std::move(next);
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
            std::vector<uint16_t> compact;
            compact.reserve(mesh.indices.size());
            for (uint32_t index : mesh.indices) {
                if (index >= mesh.vertices.size())
                    throw std::runtime_error("Mesh index outside vertex buffer");
                compact.push_back(static_cast<uint16_t>(index));
            }
            part.indices = buffer(D3D11_BIND_INDEX_BUFFER, compact.size() * 2, compact.data());
            part.indexFormat = DXGI_FORMAT_R16_UINT;
            bytes += compact.size() * 2;
        } else {
            part.indices = buffer(D3D11_BIND_INDEX_BUFFER, mesh.indices.size() * 4, mesh.indices.data());
            bytes += mesh.indices.size() * 4;
        }
        part.material = uploadMaterial(*this, mesh.material, pool, bytes);
        return part;
    }
    Asset uploadModel(const Model& decoded) {
        if (decoded.meshes.empty())
            throw std::runtime_error("Empty model");
        UploadPool uploaded;
        Asset created;
        created.parts.reserve(decoded.meshes.size());
        for (const auto& mesh : decoded.meshes)
            created.parts.push_back(uploadMesh(mesh, uploaded, created.bytes));
        created.model.rig = decoded.rig;
        created.model.size = decoded.size;
        created.lastDraw = frameIndex;
        return created;
    }
    Asset uploadSprite(const std::string& path) {
        auto mesh = primitive(Shape::Sprite, 0);
        auto& map = mesh.material.maps[Base];
        map.image = std::make_shared<Image>(loadImage(path));
        map.addressU = map.addressV = Wrap::Clamp;
        mesh.material.alpha = Alpha::Blend;
        mesh.material.unlit = true;
        UploadPool uploaded;
        Asset created;
        created.parts.push_back(uploadMesh(mesh, uploaded, created.bytes));
        created.lastDraw = frameIndex;
        return created;
    }
    Asset& geometry(const Entity& e, const BoxTaper* preview = nullptr, int adaptive = 0) {
        bool curved = e.shape == Shape::Sphere || e.shape == Shape::Cylinder;
        bool file = e.shape == Shape::Model || e.shape == Shape::Sprite;
        const int detail = adaptive ? adaptive : (curved ? std::clamp(e.segments, 6, 128) : 0);
        AssetKey key{e.shape, detail, file ? e.path : ""};
        if (e.shape == Shape::Box) {
            const auto taper = preview ? *preview : e.taper;
            // NaNs must never enter a sorted cache. All full-size faces reuse
            // the original box, even when the artist has chosen a different face.
            if (!validBoxTaper(taper))
                throw std::invalid_argument("Invalid box taper");
            if (!validBoxBevel(e.bevel))
                throw std::invalid_argument("Invalid box bevel");
            // Radii and animated dimensions live in the existing instance record.
            // A chart template only depends on tessellation and taper scale.
            if (e.bevel.radius > 0)
                key.detail = e.bevel.segments;
            if (taper.scale < 1)
                key.taper = taper;
            if (key.detail)
                key.taper.face = BoxFace::PositiveY;
        }
        auto it = assets.find(key);
        if (it == assets.end()) {
            Asset created;
            UploadPool uploaded;
            ++stats.assetLoads;
            try {
                if (e.shape == Shape::Model) {
                    created = uploadModel(loadModel(e.path));
                } else if (e.shape == Shape::Sprite) {
                    created = uploadSprite(e.path);
                } else if (key.shape == Shape::Box && key.detail) {
                    created.parts.push_back(
                        uploadMesh(bevelTemplate(key.taper, key.detail), uploaded, created.bytes));
                } else if (key.taper.scale < 1) {
                    created.parts.push_back(uploadMesh(taperedBox(key.taper), uploaded, created.bytes));
                } else {
                    created.parts.push_back(uploadMesh(primitive(e.shape, detail), uploaded, created.bytes));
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
    Animated& evaluate(Asset& asset, const Asset::Phase& phase, const Animation& a, double seconds,
                       bool colorOnly, bool& fresh) {
        auto [it, added] = asset.phases.try_emplace(phase, asset.phases.size());
        size_t i = it->second;
        if (i == asset.animation.size())
            asset.animation.push_back(std::make_unique<Animated>());
        auto& slot = *asset.animation[i];
        if (added) {
            for (auto& part : slot.parts)
                part.opaque = part.shadow = UINT32_MAX;
            if (slot.phase != phase) {
                auto& sampled = colorOnly ? scratchColors : scratchPose;
                try {
                    if (!detail::sampleRenderPose(asset.model, a, seconds, sampled, poseWorkspace))
                        throw std::runtime_error("Missing animation");
                    if (!sampled.baseColors.empty() && sampled.baseColors.size() != asset.parts.size())
                        throw std::runtime_error("Pose materials differ from bind pose");
                } catch (...) {
                    asset.phases.erase(it);
                    throw;
                }
                ++stats.posesEvaluated;
                fresh = true;
                slot.phase = phase;
                slot.min = sampled.min;
                slot.max = sampled.max;
                slot.usesBindGeometry = colorOnly;
                slot.uploaded = false;
                if (colorOnly) {
                    // Retire a previous deforming clip's GPU stream and its
                    // material references when switching to the bind mesh.
                    if (!slot.parts.empty())
                        slot.releaseStream();
                    slot.baseColors.swap(sampled.baseColors);
                    slot.uploaded = true;
                }
            }
        }
        return slot;
    }
    void updatePose(Asset& asset, Animated& slot, const Animation& a, double seconds, bool fresh) {
        slot.lastDraw = frameIndex;
        if (slot.uploaded)
            return;
        if (!fresh) {
            // The same phase may have first been requested outside the frustum.
            detail::sampleRenderPose(asset.model, a, seconds, scratchPose, poseWorkspace);
            ++stats.posesEvaluated;
        }
        if (scratchPose.vertices.size() != asset.parts.size())
            throw std::runtime_error("Pose topology differs from bind pose");
        // A hidden mixed-motion phase only needs its bounds. Retain the
        // per-part factors when an actual draw first consumes that phase.
        slot.baseColors.swap(scratchPose.baseColors);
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
        for (auto* pass : {&surfaces, &casters, &localCasters})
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
        auto* instances = static_cast<Instance*>(mapped.pData);
        for (const auto& p : packets) {
            if (p.surface != UINT32_MAX)
                instances[surfaces[p.surface].cursor++] = p.data;
            if (p.caster != UINT32_MAX)
                instances[casters[p.caster].cursor++] = p.data;
            if (p.local != UINT32_MAX)
                instances[localCasters[p.local].cursor++] = p.data;
        }
        for (const auto& item : transparent)
            instances[surfaces[item.surface].cursor++] = packets[item.packet].data;
        dc->Unmap(instanceBuffer.Get(), 0);
    }
    int chooseSegments(const Entity& entity, FXMMATRIX world, const Frame& frame, bool visible, bool caster,
                       uint32_t faces, uint32_t primary, const LensProjection& lens) {
        // One mesh across all participating views keeps shading, IDs and
        // shadow silhouettes on the same triangles. The ladder has a
        // nonincreasing bound for both shapes, so its largest request wins.
        const auto style = Style(frame.style);
        int segments = 0;
        bool clipped = false, saturated = false;
        auto include = [&](FXMMATRIX localClip, int width, int height) {
            XMFLOAT4X4 matrix;
            XMStoreFloat4x4(&matrix, localClip);
            const auto choice = curveDetail(entity.shape, matrix, width, height, entity.detailPixels);
            segments = std::max(segments, choice.segments);
            clipped |= choice.clipped;
            saturated |= choice.saturated;
        };
        if (visible) {
            const auto clip = world * XMLoadFloat4x4(&frame.vp);
            const int width = int(frame.resolution.z), height = int(frame.resolution.w);
            if (lens.samples.empty())
                include(clip, width, height);
            else
                for (const auto& sample : lens.samples)
                    include(lens.project(clip, sample), width, height);
        }
        if (caster)
            include(world * XMLoadFloat4x4(&frame.lightVP), sunMapSize(style), sunMapSize(style));
        while (faces) {
            const unsigned face = std::countr_zero(faces);
            include(world * XMLoadFloat4x4(&lights.projection(face)), localMapSize(style),
                    localMapSize(style));
            faces &= faces - 1;
        }
        auto& summary = stats.curves;
        summary.minSegments = summary.meshes ? std::min(summary.minSegments, segments) : segments;
        summary.maxSegments = std::max(summary.maxSegments, segments);
        ++summary.meshes;
        summary.clipped += clipped;
        summary.saturated += saturated && !clipped;
        if (primary && primary == entity.id) {
            summary.selectedId = primary;
            summary.selectedSegments = segments;
            summary.selectedClipped = clipped;
            summary.selectedSaturated = saturated && !clipped;
        }
        return segments;
    }
    void prepare(const Scene& scene, Frame& frame, const std::unordered_set<uint32_t>* group,
                 const BoxTaper* selectedTaper, const LensProjection& lens) {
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
        localCasters.clear();
        transparent.clear();
        warning.clear();
        stats = {};
        ++frameIndex;
        stats.width = color.width;
        stats.height = color.height;
        lights.prepare(*this, scene, frame.vp, stats, lens);
        if (stats.localLights)
            frame.flags |= 8u;
        if (scene.dimension != Dimension::Flat && Style(frame.style) >= Style::Realistic) {
            if (sky.bind(*this, scene.environment, stats, warning))
                frame.flags |= 32u | (scene.environment.showSky ? 64u : 0u);
        } else {
            sky.clear();
        }
        const auto cameraVP = XMLoadFloat4x4(&frame.vp), lightVP = XMLoadFloat4x4(&frame.lightVP);
        for (auto& [key, asset] : assets)
            asset.used = false;
        // Sort translucent surfaces in the same frame used for rasterization.
        // XMVector3Dot ignores the fourth components of these uniforms.
        const XMVECTOR eye = XMLoadFloat4(&frame.eyeExposure);
        const XMVECTOR look = XMLoadFloat4(&frame.cameraAxis);
        // At 4,000 units of linear depth, a 1e-5 clip-space tolerance
        // admits 0.04 extra world units, more than the entire near gap.
        const float depthTolerance = frame.cameraAxis.w > 0 ? 1e-7f : 1e-5f;
        const bool flat = scene.dimension == Dimension::Flat;
        library.begin(scene.materials);
        spriteLibrary.sync(scene.spriteClips);
        // Imported and default surfaces cache their batch slots in Part. Only
        // overrides need a lookup keyed by both geometry and material.
        struct Slots {
            uint32_t solid = UINT32_MAX, shadow = UINT32_MAX;
        };
        std::map<std::pair<const Part*, uint32_t>, Slots> sharedSlots;
        // One stream per face mask. An object in six point-light faces is
        // uploaded once, while each shadow view draws only intersecting batches.
        std::map<std::tuple<const Part*, const GpuMaterial*, uint32_t>, uint32_t> faceGroups;
        auto grouped = [](std::vector<Batch>& groups, Part& part, const GpuMaterial* material,
                          uint32_t& slot) {
            if (slot == UINT32_MAX) {
                slot = uint32_t(groups.size());
                groups.push_back({&part, material});
            }
            ++groups[slot].count;
            return slot;
        };
        auto ordered = [&](const Part* part, const GpuMaterial* material,
                           Coverage coverage = Coverage::Card) {
            if (coverage == Coverage::BeginModel || surfaces.empty() || surfaces.back().part != part ||
                surfaces.back().material != material || surfaces.back().coverage != coverage) {
                auto& batch = surfaces.emplace_back();
                batch.part = part;
                batch.material = material;
                batch.coverage = coverage;
            }
            ++surfaces.back().count;
            return uint32_t(surfaces.size() - 1);
        };
        auto nearest = XMVectorReplicate(1.f), farthest = XMVectorReplicate(-1.f);
        const auto visibility = [&](const Entity& e, FXMMATRIX bounds) {
            const auto clip = bounds * cameraVP;
            const bool visible =
                lens.samples.empty()
                    ? intersects(clip, depthTolerance)
                    : std::any_of(lens.samples.begin(), lens.samples.end(), [&](const LensSample& sample) {
                          return intersects(lens.project(clip, sample), depthTolerance);
                      });
            bool caster = false;
            if (e.castShadow && (frame.flags & 2)) {
                const auto sun = bounds * lightVP;
                caster = intersects(sun);
                if (caster) {
                    // The directional light uses an orthographic projection.
                    // Include every candidate, even outside the camera. A
                    // pose lookahead may conservatively include the same box twice.
                    const auto extent =
                        (XMVectorAbs(sun.r[0]) + XMVectorAbs(sun.r[1]) + XMVectorAbs(sun.r[2])) * .50002f;
                    nearest = XMVectorMin(nearest, sun.r[3] - extent);
                    farthest = XMVectorMax(farthest, sun.r[3] + extent);
                }
            }
            uint32_t faces = 0;
            if (e.castShadow) {
                for (unsigned j = 0; j < lights.faces(); ++j) {
                    if (e.id != lights.owner(j) && intersects(bounds * XMLoadFloat4x4(&lights.projection(j))))
                        faces |= 1u << j;
                }
            }
            return Visibility{visible, caster, faces};
        };
        poseLookup.reset();
        for (const auto& e : scene.entities) {
            if (!detail::drawsMesh(e))
                continue;
            const auto s = e.size;
            const auto world = meshTransform(e);
            XMMATRIX bounds = world;
            Asset* source = nullptr;
            Animated* pose = nullptr;
            bool fresh = false, colorOnly = false;
            Asset::Phase phase{-1, 0};
            auto sample = [&]() -> Animated* {
                try {
                    if (phase.clip < 0) {
                        phase = detail::posePhase(source->model, e.animation, scene.sampleTime);
                        // A pure color blend keeps bind geometry only if both endpoints do.
                        Vec3 minimum, maximum;
                        colorOnly =
                            detail::colorClipBounds(source->model, phase.clip, minimum, maximum) &&
                            (phase.nextClip < 0 ||
                             detail::colorClipBounds(source->model, phase.nextClip, minimum, maximum));
                        if (colorOnly) {
                            bounds = meshBounds(minimum, maximum, world);
                            return nullptr; // Evaluate only after visibility and material checks.
                        }
                    }
                    return &evaluate(*source, phase, e.animation, scene.sampleTime, colorOnly, fresh);
                } catch (const std::exception& err) {
                    if (warning.empty())
                        warning = e.name + " - " + err.what();
                    return nullptr;
                }
            };
            if (e.shape == Shape::Model && e.animation.clip >= 0) {
                source = &geometry(e);
                if (!source->error.empty()) {
                    if (warning.empty())
                        warning = source->error;
                } else {
                    pose = sample();
                    if (pose)
                        bounds = meshBounds(pose->min, pose->max, world);
                }
            }
            const auto passes = visibility(e, bounds);
            const auto [visible, caster, faces] = passes;
            if (visible)
                ++stats.visible;
            else
                ++stats.culled;
            // Animated opacity may affect a shadow even outside the camera.
            if (!passes.needed()) {
                // Before reusing scratchPose, stream it once if a later
                // instance needs this exact phase in any camera or light.
                if (pose && fresh &&
                    poseLookup.neededLater(scene, e, source->model, pose->phase, [&](const Entity& later) {
                        auto box = meshBounds(pose->min, pose->max, meshTransform(later));
                        return visibility(later, box).needed();
                    }))
                    updatePose(*source, *pose, e.animation, scene.sampleTime, true);
                continue;
            }
            if (colorOnly && !e.material)
                pose = sample();
            const int segments = e.detailPixels > 0
                                     ? chooseSegments(e, world, frame, visible, caster, faces, primary, lens)
                                     : 0;
            const auto* preview = primary && e.id == primary ? selectedTaper : nullptr;
            auto& asset = source ? *source : geometry(e, preview, segments);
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
            if (e.shape == Shape::Box && e.bevel.radius > 0) {
                const auto face = (preview ? *preview : e.taper).face;
                object.flags = 16u | (uint32_t(face) << 5);
                object.tile = std::bit_cast<uint32_t>(bevelRadius(e));
            }
            // An animated mesh can travel far from its bind-space origin.
            float z = XMVectorGetX(XMVector3Dot(bounds.r[3] - eye, look));
            const auto* shared = e.material && asset.error.empty()
                                     ? library.resolve(*this, e.material, stats, warning)
                                     : nullptr;
            if (e.shape == Shape::Sprite && asset.error.empty() && (e.spriteClip || e.flipX || e.flipY)) {
                const auto uv = spriteLibrary.sample(e, scene.sampleTime);
                object.flags = (uv.flipX ? 1u : 0u) | (uv.flipY ? 2u : 0u);
                if (uv.rows > 1 || uv.columns > 1) {
                    const auto& mat = shared ? *shared : asset.parts.front().material;
                    const auto columns = uint32_t(uv.columns), rows = uint32_t(uv.rows);
                    bool fits = true;
                    for (const auto& size : mat.sizes)
                        if (size.width % columns || size.height % rows)
                            fits = false;
                    if (!fits) {
                        if (warning.empty())
                            warning =
                                e.name + " - Sprite sheet dimensions must be divisible by the clip grid";
                    } else {
                        object.flags |= 4u;
                        object.tile = (columns - 1) | ((rows - 1) << 8) | ((uv.cell % columns) << 16) |
                                      ((uv.cell / columns) << 24);
                    }
                }
            }
            Coverage coverage = Coverage::Card;
            if (flat) {
                if (e.shape == Shape::Model)
                    coverage = Coverage::BeginModel;
                else if (e.shape == Shape::Box || e.shape == Shape::Sphere || e.shape == Shape::Cylinder)
                    coverage = Coverage::Convex;
            }
            auto& parts = pose && !pose->usesBindGeometry ? pose->parts : asset.parts;
            const auto* colors =
                pose && !e.material && !pose->baseColors.empty() ? pose->baseColors.data() : nullptr;
            for (size_t i = 0; i < parts.size(); ++i) {
                auto& part = parts[i];
                auto* slots = shared ? &sharedSlots[{&part, e.material}] : nullptr;
                const auto* material = shared ? shared : &part.material;
                object.tintRoughness = {linear(e.color.x), linear(e.color.y), linear(e.color.z), e.roughness};
                object.metalEmission = {e.metallic, e.emission};
                if (!asset.error.empty() || (e.material && !shared))
                    object.tintRoughness = {1, .008f, .45f, 1};
                if (packets.size() >= 1'000'000)
                    throw std::runtime_error("More than one million mesh instances in one frame");
                auto& packet = packets.emplace_back();
                packet.data = object;
                if (colors && colors[i][3] >= 0) {
                    // Replace the original factor, including when it was zero.
                    // Keep the mesh, texture and 96-byte instance format shared.
                    auto& tint = packet.data.tintRoughness;
                    tint.x *= colors[i][0];
                    tint.y *= colors[i][1];
                    tint.z *= colors[i][2];
                    packet.data.flags |= 8u;
                    packet.data.tile = std::bit_cast<uint32_t>(colors[i][3]);
                }
                if (caster) {
                    ++stats.shadowInstances;
                    packet.caster = grouped(casters, part, material, slots ? slots->shadow : part.shadow);
                }
                if (faces) {
                    auto [it, added] =
                        faceGroups.try_emplace({&part, material, faces}, uint32_t(localCasters.size()));
                    if (added) {
                        localCasters.push_back({&part, material});
                        localCasters.back().faces = faces;
                    }
                    packet.local = it->second;
                    ++localCasters[packet.local].count;
                }
                if (visible) {
                    ++stats.instances;
                    stats.triangles += part.count / 3;
                    if (flat) {
                        packet.surface = ordered(&part, material, coverage);
                        if (coverage == Coverage::BeginModel)
                            coverage = Coverage::ContinueModel;
                    } else if (material->blend)
                        transparent.push_back({&part, material, z, uint32_t(packets.size() - 1)});
                    else
                        packet.surface =
                            grouped(surfaces, part, material, slots ? slots->solid : part.opaque);
                }
            }
        }
        // A short, bounded grace period prevents repeated imports when an object
        // crosses the frustum. Failed imports never linger once out of view.
        uint64_t idle = 0;
        auto retainIdle = [&](uint64_t lastDraw, uint64_t bytes) {
            if (frameIndex - lastDraw > 120 || bytes > 64ull * 1024 * 1024 - idle)
                return false;
            idle += bytes;
            return true;
        };
        for (auto& [key, asset] : assets) {
            // Reuse vertex streams at matching occupancy without letting
            // previous peak character counts pin unused animated geometry.
            if (!asset.used)
                asset.phases.clear();
            asset.animation.resize(asset.phases.size());
            // Culled instances still need their animated bounds. Share the
            // idle asset budget so those bounds cannot pin GPU streams.
            for (const auto& pose : asset.animation)
                if (pose->bytes && pose->lastDraw != frameIndex && !retainIdle(pose->lastDraw, pose->bytes))
                    pose->releaseStream();
        }
        std::erase_if(assets, [&](const auto& item) {
            const auto& a = item.second;
            if (!a.used) {
                auto payload = a.bytes + meridian::rigBytes(a.model);
                if (!a.error.empty() || !retainIdle(a.lastDraw, payload))
                    return true;
            }
            for (const auto& slot : a.animation)
                stats.assetBytes += slot->bytes;
            stats.rigBytes += meridian::rigBytes(a.model);
            stats.assetBytes += a.bytes;
            return false;
        });
        if (!stats.rigBytes)
            poseWorkspace.clear();
        stats.poseScratchBytes = poseWorkspace.bytes();
        // Sorted cards have to be packed in actual back-to-front order.
        opaqueEnd = surfaces.size();
        std::stable_sort(transparent.begin(), transparent.end(),
                         [](auto& a, auto& b) { return a.depth > b.depth; });
        for (auto& item : transparent)
            item.surface = ordered(item.part, item.material);
        library.finish(stats);
        stats.draws = uint32_t(surfaces.size());
        stats.shadowDraws = uint32_t(casters.size());
        if (stats.shadowDraws) {
            // Include PCF support and subpixel rounding in light NDC. Never
            // shrink to camera-visible casters or to the hard-shadow outline.
            const float pad =
                .002f + 2 * (frame.sunlight.w > 0 ? 26.f : 3.f) / sunMapSize(Style(frame.style));
            frame.sunBounds = {XMVectorGetX(nearest) - pad, XMVectorGetY(nearest) - pad,
                               XMVectorGetX(farthest) + pad, XMVectorGetY(farthest) + pad};
            frame.post.w = XMVectorGetZ(nearest) - .002f;
        }
        uploadInstances();
    }
    Frame constants(const Scene& scene, Style style, bool grid, uint32_t selected, bool shadows) const {
        Frame f{};
        const auto cam = effectiveCamera(scene.dimension, scene.camera);
        const auto view = activeView(scene.dimension, scene.camera);
        const bool fixed = view != CameraView::Free;
        const auto& env = scene.environment;
        const float aspect = float(output.width) / output.height;
        const auto eye = point3(cam.position), target = point3(cam.target);
        // Fixed axes stay exact even when subtracting large world coordinates
        // would round the components of target - eye unequally.
        const auto forward =
            fixed ? XMVectorSetW(point3(fixedForward(scene.dimension, view)), 0) : direction(target - eye);
        const auto up = XMVectorSetW(point3(cameraUp(scene.dimension, scene.camera)), 0);
        const auto sun = direction(XMVectorSetW(point3(env.sun), 0));
        XMStoreFloat4(&f.cameraAxis, XMVectorSetW(forward, fixed ? 1.f : 0.f));
        const float fov = XMConvertToRadians(std::clamp(cam.fov, 1.f, 175.f));
        const float nearZ = .025f, farZ = 4000;
        const float span = std::max(.001f, cam.span);
        const XMMATRIX projection = usesOrthographic(scene.dimension, scene.camera)
                                        ? XMMatrixOrthographicLH(span * aspect, span, nearZ, farZ)
                                        : XMMatrixPerspectiveFovLH(fov, aspect, nearZ, farZ);
        XMFLOAT4X4 proj;
        XMStoreFloat4x4(&proj, projection);
        f.projection = {proj._11, proj._22, proj._33, proj._43};
        const XMMATRIX vp = XMMatrixLookToLH(eye, forward, up) * projection;
        XMStoreFloat4x4(&f.vp, vp);
        XMStoreFloat4x4(&f.invVP, XMMatrixInverse(nullptr, vp));
        float radius;
        if (fixed) {
            // Project onto XY in Layered and XZ in Space. Top Down's +Z
            // screen-up hint lies in XZ. Its plane normal is still +Y.
            const float incidence = std::abs(scene.dimension == Dimension::Layered ? XMVectorGetZ(forward)
                                                                                   : XMVectorGetY(forward));
            // Cover the half-diagonal, including the stretched vertical
            // extent, with room for the PCF fade starting at 0.84.
            radius = .6f * span * std::hypot(aspect, 1.f / incidence);
        } else {
            const float distance = XMVectorGetX(XMVector3Length(target - eye));
            radius = std::clamp(1.5f * std::max(aspect, 1.f) * distance * std::tan(fov * .5f), 4.f, 1024.f);
        }
        const float reach = std::max(4.f, radius);
        auto lightView = XMMatrixLookToLH(target + sun * (3.f * reach), -sun, upFor(sun));
        if (fixed && shadows) {
            // Keep the sun texels on the world as the orthographic camera pans.
            const float texel = 2 * radius / sunMapSize(style);
            auto& origin = lightView.r[3];
            origin = XMVectorSetX(origin, std::round(XMVectorGetX(origin) / texel) * texel);
            origin = XMVectorSetY(origin, std::round(XMVectorGetY(origin) / texel) * texel);
        }
        const auto light = lightView * XMMatrixOrthographicLH(2 * radius, 2 * radius, .02f, 6 * reach);
        XMStoreFloat4x4(&f.lightVP, light);
        f.eyeExposure = {cam.position.x, cam.position.y, cam.position.z, env.exposure};
        XMStoreFloat4(&f.sunIntensity, sun);
        f.sunIntensity.w = env.intensity;
        f.sunlight = {linear(env.sunColor.x), linear(env.sunColor.y), linear(env.sunColor.z), 0};
        if (shadows && style >= Style::Realistic && env.sunDiameter > 0) {
            // The sun's depth interval is 6 * reach - near and its world-space
            // width is 2 * radius. Convert a depth difference to a UV radius.
            f.sunlight.w =
                std::tan(XMConvertToRadians(.5f * env.sunDiameter)) * (6 * reach - .02f) / (2 * radius);
        }
        f.fog = {linear(env.fogColor.x), linear(env.fogColor.y), linear(env.fogColor.z), env.fog};
        const bool allowBloom = scene.dimension != Dimension::Flat && style > Style::Pixel32;
        f.post = {allowBloom ? env.bloom : 0.f, env.threshold, 0, 0};
        f.backgroundAmbient = {env.background.x, env.background.y, env.background.z, env.ambient};
        f.resolution = {float(color.width), float(color.height), float(output.width), float(output.height)};
        f.dimension = uint32_t(scene.dimension);
        f.style = uint32_t(style);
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
    void drawBloom(float amount, const Target& sourceColor) {
        unsigned levels = 0;
        if (amount > 0) {
            // Create optional programs lazily. No compilation or disk access on this path.
            auto ensure = [&](auto& dest, const auto& data) {
                if (!dest)
                    check(device->CreatePixelShader(data, sizeof(data), nullptr, &dest), "bloom shader");
            };
            ensure(bloomExtractPS, shaders::bloomExtractPS);
            ensure(bloomReducePS, shaders::bloomReducePS);
            ensure(bloomExpandPS, shaders::bloomExpandPS);
            auto pass = [&](Target& dest, const Target& src, ID3D11PixelShader* shader) {
                // On the change of direction the previous input becomes an output.
                ID3D11ShaderResourceView* empty = nullptr;
                dc->PSSetShaderResources(2, 1, &empty);
                dc->OMSetRenderTargets(1, dest.rtv.GetAddressOf(), nullptr);
                dc->PSSetShaderResources(2, 1, src.srv.GetAddressOf());
                viewport(dest);
                fullscreen(shader);
                ++stats.bloomPasses;
            };
            const Target* source = &sourceColor;
            do {
                auto& dest = bloom[levels++];
                resize(dest, (source->width + 1) / 2, (source->height + 1) / 2, DXGI_FORMAT_R11G11B10_FLOAT);
                stats.bloomBytes += uint64_t(dest.width) * dest.height * 4;
                pass(dest, *source, source == &sourceColor ? bloomExtractPS.Get() : bloomReducePS.Get());
                source = &dest;
            } while (levels < maxBloomLevels && (source->width > 1 || source->height > 1));
            dc->OMSetBlendState(blend.Get(), nullptr, 0xffffffff);
            for (unsigned i = levels - 1; i > 0; --i)
                pass(bloom[i - 1], bloom[i], bloomExpandPS.Get());
            dc->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        }
        for (unsigned i = levels; i < maxBloomLevels; ++i)
            if (bloom[i].texture)
                bloom[i] = {};
    }
    void drawMeshes(std::span<const Batch> batches, bool casting, uint32_t faceBit = 0,
                    ID3D11RenderTargetView** flatTargets = nullptr) {
        bool volume = false, model = false;
        dc->IASetInputLayout(layout.Get());
        dc->VSSetShader(casting ? shadowVS.Get() : meshVS.Get(), nullptr, 0);
        dc->PSSetShader(casting ? shadowPS.Get() : surfacePS.Get(), nullptr, 0);
        const UINT stride = sizeof(GpuVertex), perInstance = sizeof(Instance), offset = 0;
        dc->IASetVertexBuffers(1, 1, instanceBuffer.GetAddressOf(), &perInstance, &offset);
        for (const auto& batch : batches) {
            if (faceBit) {
                if (!(batch.faces & faceBit))
                    continue;
                ++stats.shadowFaceDraws;
            }
            if (flatTargets) {
                const auto rule = batch.coverage;
                if (volume != (rule == Coverage::Convex)) {
                    volume = rule == Coverage::Convex;
                    dc->RSSetState(volume ? frontOnly.Get() : doubleSided.Get());
                }
                const bool wantsDepth = rule == Coverage::BeginModel || rule == Coverage::ContinueModel;
                if (model != wantsDepth) {
                    model = wantsDepth;
                    dc->OMSetRenderTargets(2, flatTargets, model ? depth.dsv.Get() : nullptr);
                }
                if (rule == Coverage::BeginModel)
                    dc->ClearDepthStencilView(depth.dsv.Get(), D3D11_CLEAR_DEPTH, 1, 0);
            }
            auto* part = batch.part;
            dc->IASetVertexBuffers(0, 1, part->vertices.GetAddressOf(), &stride, &offset);
            dc->IASetIndexBuffer(part->indices.Get(), part->indexFormat, 0);
            const auto& mat = *batch.material;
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
        if (volume)
            dc->RSSetState(doubleSided.Get());
    }
    void drawLocalShadows(Frame& frame) {
        if (localCasters.empty()) {
            localShadow = {};
            return;
        }
        const float edge = float(localMapSize(Style(frame.style)));
        resize(localShadow, int(edge) * lights.columns(), int(edge) * lights.rows(), depthFormat);
        stats.shadowAtlasBytes = uint64_t(localShadow.width) * localShadow.height * 4;
        dc->RSSetState(shadowRaster.Get());
        dc->OMSetRenderTargets(0, nullptr, localShadow.dsv.Get());
        dc->ClearDepthStencilView(localShadow.dsv.Get(), D3D11_CLEAR_DEPTH, 1, 0);
        Frame pass = frame;
        for (unsigned face = 0; face < lights.faces(); ++face) {
            D3D11_VIEWPORT rect{
                edge * (face % lights.columns()), edge * (face / lights.columns()), edge, edge, 0, 1};
            dc->RSSetViewports(1, &rect);
            pass.lightVP = lights.projection(face);
            upload(frameBuffer.Get(), pass);
            drawMeshes(localCasters, true, 1u << face);
        }
        frame.flags |= 16u;
        upload(frameBuffer.Get(), frame);
    }
    void ensureAccumulator() {
        if (!additive) {
            UINT support = 0;
            constexpr UINT required = D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_RENDER_TARGET |
                                      D3D11_FORMAT_SUPPORT_BLENDABLE | D3D11_FORMAT_SUPPORT_SHADER_LOAD |
                                      D3D11_FORMAT_SUPPORT_SHADER_SAMPLE;
            if (FAILED(device->CheckFormatSupport(accumulationFormat, &support)) ||
                (support & required) != required)
                throw std::runtime_error("Shutter accumulation requires blendable RGBA32F targets. "
                                         "Use one sample or a different graphics adapter.");
            D3D11_BLEND_DESC desc{};
            auto& rt = desc.RenderTarget[0];
            rt.BlendEnable = TRUE;
            rt.SrcBlend = rt.DestBlend = D3D11_BLEND_ONE;
            rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            rt.SrcBlendAlpha = D3D11_BLEND_ONE;
            rt.DestBlendAlpha = D3D11_BLEND_ZERO;
            rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            check(device->CreateBlendState(&desc, &additive), "shutter blending");
        }
        if (!accumulatePS)
            check(device->CreatePixelShader(shaders::accumulatePS, sizeof(shaders::accumulatePS), nullptr,
                                            &accumulatePS),
                  "shutter shader");
    }
    void unbindTargets() {
        ID3D11ShaderResourceView* empty[16]{};
        dc->OMSetRenderTargets(0, nullptr, nullptr);
        dc->PSSetShaderResources(0, UINT(std::size(empty)), empty);
    }
    void ensureContact() {
        if (!subtract) {
            D3D11_BLEND_DESC desc{};
            auto& rt = desc.RenderTarget[0];
            rt.BlendEnable = TRUE;
            rt.SrcBlend = rt.DestBlend = D3D11_BLEND_ONE;
            rt.BlendOp = D3D11_BLEND_OP_REV_SUBTRACT;
            rt.SrcBlendAlpha = D3D11_BLEND_ZERO;
            rt.DestBlendAlpha = D3D11_BLEND_ONE;
            rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            rt.RenderTargetWriteMask =
                D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
            check(device->CreateBlendState(&desc, &subtract), "contact blending");
        }
        if (!contactPS)
            check(device->CreatePixelShader(shaders::contactPS, sizeof(shaders::contactPS), nullptr,
                                            &contactPS),
                  "contact shader");
    }
    uint64_t prepareTargets(const Scene& scene, Style style, int width, int height, bool multiple) {
        ready = false;
        const bool retro = style <= Style::Pixel32;
        const bool cinema = style == Style::Cinematic;
        // Equal RGB precision keeps neutral colors on the same palette step.
        // Flat cards and built-in solids do not need a depth texture.
        const auto sceneFormat = retro ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R11G11B10_FLOAT;
        const bool flat = scene.dimension == Dimension::Flat;
        const bool needsDepth =
            !flat || std::any_of(scene.entities.begin(), scene.entities.end(), [](const auto& e) {
                return e.enabled && e.shape == Shape::Model &&
                       (e.light.kind == LightKind::Off || !e.light.hideMesh);
            });
        const bool contact = cinema && !flat && scene.environment.ambient > 0;
        // A sampled Cinematic exposure has no picking or cartoon contours.
        // Reuse the ID budget for indirect radiance across all its views.
        const bool needsIds = !(multiple && contact);
        const int bytesPerPixel =
            (retro ? 8 : 4) + (needsIds ? 4 : 0) + (needsDepth ? 4 : 0) + (contact ? 4 : 0);
        constexpr int budget = 96 * 1024 * 1024;
        int maxPixels = budget / bytesPerPixel;
        if (multiple) {
            ensureAccumulator();
            // Resolve supersampling before accumulation, but never upsample
            // a small internal target just to average it. For internal and
            // output areas P and Q, bound base*P + 16*min(P,Q) by the budget.
            const auto reserve = int64_t(width) * height * accumulationStride;
            maxPixels = std::max(budget / (bytesPerPixel + accumulationStride),
                                 int((budget - reserve) / bytesPerPixel));
        } else if (accumulation.texture)
            accumulation = {};
        float scale = std::clamp(scene.renderScale, .25f, 2.f) * (cinema ? 1.5f : 1.f);
        if (retro)
            scale *= std::min(1.f, (style == Style::Pixel16 ? 180.f : 360.f) / height);
        scale = std::min(
            {scale, 8192.f / std::max(width, height), std::sqrt(float(maxPixels) / (float(width) * height))});
        int w = std::max(1, int(std::lround(width * scale))),
            h = std::max(1, int(std::lround(height * scale)));
        // The nearest integer dimensions can round past the area limit.
        if (w * h > maxPixels) {
            if (w >= h)
                w = maxPixels / h;
            else
                h = maxPixels / w;
        }
        ID3D11ShaderResourceView* empty[16]{};
        dc->PSSetShaderResources(0, UINT(std::size(empty)), empty);
        if (output.width != width || output.height != height)
            colorRead.Reset();
        resize(output, width, height, colorFormat);
        resize(color, w, h, sceneFormat);
        if (needsIds)
            resize(ids, w, h, DXGI_FORMAT_R32_UINT);
        else
            ids = {};
        if (contact) {
            ensureContact();
            resize(indirect, w, h, DXGI_FORMAT_R11G11B10_FLOAT);
        } else
            indirect = {};
        if (!needsDepth)
            depth = {};
        else
            resize(depth, w, h, depthFormat);
        if (contact && !depth.readOnly) {
            D3D11_DEPTH_STENCIL_VIEW_DESC d{};
            depth.dsv->GetDesc(&d);
            d.Flags = D3D11_DSV_READ_ONLY_DEPTH;
            check(device->CreateDepthStencilView(depth.texture.Get(), &d, &depth.readOnly),
                  "read-only scene depth");
        }
        if (multiple) {
            resize(accumulation, std::min(width, w), std::min(height, h), accumulationFormat);
            constexpr float zero[4]{};
            dc->ClearRenderTargetView(accumulation.rtv.Get(), zero);
        }
        retroPass = retro;
        return uint64_t(width) * height * 4 + uint64_t(w) * h * bytesPerPixel;
    }
    Frame drawSample(const Scene& scene, Style style, bool grid, uint32_t selected,
                     const std::unordered_set<uint32_t>* group, bool exporting, float weight,
                     const BoxTaper* selectedTaper = nullptr, int lenses = 1, int timeIndex = 0,
                     int timeCount = 1, int spatialSamples = 1) {
        const bool flat = scene.dimension == Dimension::Flat;
        const bool wantShadows = scene.environment.shadows && !flat && !scene.entities.empty();
        Frame frame = constants(scene, style, grid, selected, wantShadows);
        frame.post.z = weight;
        std::optional<LensPattern> pattern;
        LensProjection lens{};
        if (lenses > 1) {
            const auto& c = scene.camera;
            pattern = sampleLens({lenses, c.apertureMm, c.focusMeters}, frame.projection.x,
                                 frame.projection.y, timeIndex, timeCount);
            lens.samples = std::span{pattern->taps}.first(pattern->count);
            lens.focus = c.focusMeters;
        }
        // All pupils share one pose, instance stream, tessellation and shadow set.
        prepare(scene, frame, group, selectedTaper, lens);
        if (!exporting && profiler)
            profiler->prepared();
        if (exporting && !warning.empty())
            return frame;
        const bool shadows = stats.shadowDraws != 0;
        if (shadows) {
            const int n = sunMapSize(style);
            resize(shadow, n, n, depthFormat);
        } else {
            shadow = {};
            frame.flags &= ~2u;
        }
        stats.shadowSize = shadow.width;
        upload(frameBuffer.Get(), frame);
        dc->VSSetConstantBuffers(0, 1, frameBuffer.GetAddressOf());
        dc->PSSetConstantBuffers(0, 1, frameBuffer.GetAddressOf());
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
            drawMeshes(casters, true);
        }
        drawLocalShadows(frame);
        // Displace the raster grid only. All coverage taps within a lens view
        // use the same eye, frustum, light lists, shadow maps and vertex streams.
        const auto gridTaps = sampleSubpixels(spatialSamples);
        auto drawPupil = [&](bool finalPupil) {
            for (const auto& tap : gridTaps) {
                if (spatialSamples > 1) {
                    frame.pupil.w = -2 * tap.x / float(color.width);
                    frame.eyeOffset.w = 2 * tap.y / float(color.height);
                }
                if (spatialSamples > 1 || !lens.samples.empty())
                    upload(frameBuffer.Get(), frame);
                drawView(frame, shadows, flat);
                if (weight > 0)
                    accumulate(finalPupil && &tap == &gridTaps.back());
            }
        };
        if (lens.samples.empty()) {
            drawPupil(true);
        } else {
            // The first two VP columns encode the orthonormal right and up
            // axes scaled by perspective. Avoid re-deriving the near-pole basis.
            const auto& vp = frame.vp;
            const auto right = XMVectorSet(vp._11, vp._21, vp._31, 0) / frame.projection.x;
            const auto up = XMVectorSet(vp._12, vp._22, vp._32, 0) / frame.projection.y;
            for (const auto& tap : lens.samples) {
                frame.pupil = {float(tap.shiftX), float(tap.shiftY), lens.focus, 0};
                XMStoreFloat4(&frame.eyeOffset, right * float(tap.x) + up * float(tap.y));
                drawPupil(&tap == &lens.samples.back());
            }
        }
        return frame;
    }
    void drawView(const Frame& frame, bool shadows, bool flat) {
        viewport(color);
        dc->RSSetState(doubleSided.Get());
        dc->OMSetRenderTargets(1, color.rtv.GetAddressOf(), nullptr);
        if (shadows)
            dc->PSSetShaderResources(1, 1, shadow.srv.GetAddressOf());
        lights.bind(*this);
        if (frame.flags & 16u)
            dc->PSSetShaderResources(11, 1, localShadow.srv.GetAddressOf());
        fullscreen(backdropPS.Get());
        ID3D11RenderTargetView* targets[] = {color.rtv.Get(), ids.rtv.Get(), indirect.rtv.Get()};
        const bool correct = indirect.rtv && opaqueEnd;
        // Flat mode follows scene order for both blending and object IDs. A
        // retained 3D depth must not prevent a later XY layer from drawing.
        dc->OMSetRenderTargets(correct ? 3 : 2, targets, flat ? nullptr : depth.dsv.Get());
        constexpr float zero[4]{};
        if (ids.rtv)
            dc->ClearRenderTargetView(ids.rtv.Get(), zero);
        if (correct)
            dc->ClearRenderTargetView(indirect.rtv.Get(), zero);
        if (!flat)
            dc->ClearDepthStencilView(depth.dsv.Get(), D3D11_CLEAR_DEPTH, 1, 0);
        dc->OMSetBlendState(blend.Get(), nullptr, 0xffffffff);
        if (correct) {
            const std::span<const Batch> batches{surfaces};
            drawMeshes(batches.first(opaqueEnd), false);
            // Keep the shadow, local light and environment bindings intact
            // across the fullscreen pass and any following lens samples.
            // The fullscreen triangle lies at the clear plane. Reject
            // untouched sky in early Z while reading the same depth map.
            dc->OMSetDepthStencilState(covered.Get(), 0);
            dc->OMSetRenderTargets(1, targets, depth.readOnly.Get());
            dc->OMSetBlendState(subtract.Get(), nullptr, 0xffffffff);
            ID3D11ShaderResourceView* inputs[] = {indirect.srv.Get(), nullptr, depth.srv.Get()};
            dc->PSSetShaderResources(2, 3, inputs);
            fullscreen(contactPS.Get());
            ID3D11ShaderResourceView* empty[3]{};
            dc->PSSetShaderResources(2, 3, empty);
            dc->OMSetDepthStencilState(depthTest.Get(), 0);
            if (opaqueEnd < batches.size()) {
                dc->OMSetRenderTargets(2, targets, depth.dsv.Get());
                dc->OMSetBlendState(blend.Get(), nullptr, 0xffffffff);
                drawMeshes(batches.subspan(opaqueEnd), false);
            }
        } else
            drawMeshes(surfaces, false, 0, flat ? targets : nullptr);
        dc->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    }
    void accumulate(bool lastView) {
        viewport(accumulation);
        dc->OMSetRenderTargets(1, accumulation.rtv.GetAddressOf(), nullptr);
        ID3D11ShaderResourceView* inputs[] = {color.srv.Get(), ids.srv.Get(), depth.srv.Get()};
        dc->PSSetShaderResources(2, 3, inputs);
        dc->OMSetBlendState(additive.Get(), nullptr, 0xffffffff);
        fullscreen(accumulatePS.Get());
        dc->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        if (lastView)
            unbindTargets();
        else {
            // Release targets for reuse without unbinding the resident sky and IBL.
            ID3D11ShaderResourceView* empty[3]{};
            dc->OMSetRenderTargets(0, nullptr, nullptr);
            dc->PSSetShaderResources(2, 3, empty);
        }
    }
    void finish(const Frame& frame, const Target& source, uint64_t baseBytes) {
        drawBloom(frame.post.x, source);
        stats.targetBytes = baseBytes + stats.accumulationBytes + uint64_t(shadow.width) * shadow.height * 4 +
                            stats.shadowAtlasBytes + stats.bloomBytes;
        viewport(output);
        dc->OMSetRenderTargets(1, output.rtv.GetAddressOf(), nullptr);
        if (frame.post.x > 0)
            dc->PSSetShaderResources(15, 1, bloom[0].srv.GetAddressOf());
        ID3D11ShaderResourceView* inputs[] = {source.srv.Get(), ids.srv.Get(), depth.srv.Get()};
        dc->PSSetShaderResources(2, 3, inputs);
        fullscreen(finishPS.Get());
        unbindTargets();
        ready = true;
    }
    void draw(const Scene& scene, Style style, int width, int height, bool grid, uint32_t selected,
              const std::unordered_set<uint32_t>* group, const BoxTaper* selectedTaper) {
        checkViewport(width, height);
        if (profiler)
            profiler->begin();
        try {
            const auto bytes = prepareTargets(scene, style, width, height, false);
            const auto frame = drawSample(scene, style, grid, selected, group, false, 0, selectedTaper);
            stats.exposurePoses = stats.posesEvaluated;
            stats.exposureAnimatedBytes = stats.animatedBytes;
            finish(frame, color, bytes);
        } catch (...) {
            if (profiler)
                profiler->cancel();
            throw;
        }
        if (profiler)
            profiler->complete(stats);
    }
    void abandonExposure() {
        unbindTargets();
        dc->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        accumulation = {};
        ready = false;
        stats = {};
        stats.exposureSamples = stats.lensSamples = stats.spatialSamples = stats.exposureViews = 0;
    }
    // For a recorded exposure scratch aliases scene. A still uses the current
    // immutable scene, including edits which have not been keyed.
    void expose(const Scene& scene, Scene* scratch, int width, int height, const Exposure& exposure) {
        checkViewport(width, height);
        if (exposure.count < 1 || exposure.count > int(exposure.times.size()))
            throw std::runtime_error("Shutter sample count must be between 1 and 32.");
        if (exposure.lensSamples < minLensSamples || exposure.lensSamples > maxLensSamples)
            throw std::invalid_argument("Lens samples must be between 2 and 64.");
        if (!validSubpixelCount(exposure.spatialSamples))
            throw std::invalid_argument("Spatial samples must be 1, 4, 8 or 16.");
        // Check every time before changing any transforms or discarding a good image.
        constexpr auto capacity = Exposure{}.times.size();
        std::array<Camera, capacity> cameras;
        std::array<int, capacity> counts;
        int totalViews = 0, peak = 1;
        for (int i = 0; i < exposure.count; ++i) {
            const auto t = exposure.times[i];
            if (scratch && !(std::isfinite(t) && t >= 0 && t <= scene.duration))
                throw std::runtime_error("Shutter sample time must be inside the sequence.");
            const auto& c = cameras[i] = scratch ? sampleCamera(scene, t) : scene.camera;
            if (!(c.apertureMm >= minApertureMm && c.apertureMm <= maxApertureMm &&
                  c.focusMeters >= minFocusMeters && c.focusMeters <= maxFocusMeters))
                throw std::invalid_argument("Invalid aperture or focus distance.");
            counts[i] = usesAperture(scene.dimension, c) ? exposure.lensSamples : 1;
            peak = std::max(peak, counts[i]);
            totalViews += counts[i] * exposure.spatialSamples;
        }
        if (totalViews > maxExposureViews)
            throw std::invalid_argument("Exposure exceeds the 256-view limit.");
        const bool multiple = totalViews > 1;
        try {
            const auto bytes = prepareTargets(scene, scene.style, width, height, multiple);
            Frame frame{};
            uint64_t poses = 0, animatedBytes = 0;
            for (int i = 0; i < exposure.count; ++i) {
                if (scratch) {
                    scratch->camera = cameras[i];
                    sampleTransforms(*scratch, exposure.times[i]);
                }
                // Equal time weights even when the iris closes during a shot.
                const float weight =
                    multiple ? 1.f / (exposure.count * counts[i] * exposure.spatialSamples) : 0.f;
                frame = drawSample(scene, scene.style, false, 0, nullptr, true, weight, nullptr, counts[i], i,
                                   exposure.count, exposure.spatialSamples);
                if (!warning.empty()) {
                    abandonExposure();
                    return;
                }
                poses += stats.posesEvaluated;
                animatedBytes += stats.animatedBytes;
            }
            stats.exposureSamples = uint32_t(exposure.count);
            stats.lensSamples = uint32_t(peak);
            stats.spatialSamples = uint32_t(exposure.spatialSamples);
            stats.exposureViews = uint32_t(totalViews);
            stats.exposurePoses = poses;
            stats.exposureAnimatedBytes = animatedBytes;
            if (multiple) {
                stats.accumulationBytes =
                    uint64_t(accumulation.width) * accumulation.height * accumulationStride;
                frame.resolution.x = float(accumulation.width);
                frame.resolution.y = float(accumulation.height);
                upload(frameBuffer.Get(), frame);
            }
            finish(frame, multiple ? accumulation : color, bytes);
        } catch (...) {
            abandonExposure();
            throw;
        }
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
void Renderer::setProfiling(bool enabled, int gpuQueueDepth) {
    if (enabled == profiling())
        return;
    if (!state)
        throw std::runtime_error("Renderer::init must be called before enabling profiling");
    if (enabled) {
        if (gpuQueueDepth < 1 || gpuQueueDepth > profileCapacity)
            throw std::invalid_argument("Profile GPU queue depth must be between 1 and 240.");
        state->profiler = std::make_unique<d3d::FrameProfiler>(*state, gpuQueueDepth);
    } else
        state->profiler.reset();
}
bool Renderer::profiling() const noexcept {
    return state && state->profiler;
}
std::span<const FrameTiming> Renderer::profile() {
    return profiling() ? state->profiler->read() : std::span<const FrameTiming>{};
}
void Renderer::clearAssets() {
    if (state) {
        state->assets.clear();
        state->poseWorkspace.clear();
        state->poseLookup = {};
        state->scratchPose = {};
        state->scratchColors = {};
        state->library.clear();
        state->spriteLibrary.clear();
        state->sky.clear();
    }
}
void Renderer::reloadAsset(const std::string& path) {
    if (!state || path.empty())
        return;
    std::erase_if(state->assets, [&](const auto& entry) { return entry.first.path == path; });
    state->library.reload(path);
    state->sky.reload(path);
}
void Renderer::primeModel(const std::string& path, const Model& decoded) {
    if (!state)
        return;
    if (path.empty())
        throw std::runtime_error("A model must have an asset path.");
    auto ready = state->uploadModel(decoded);
    state->assets.insert_or_assign(AssetKey{Shape::Model, 0, path}, std::move(ready));
}
void Renderer::draw(const Scene& scene, int width, int height, bool grid, uint32_t selected,
                    const std::unordered_set<uint32_t>* group, const BoxTaper* selectedTaper,
                    std::optional<Style> styleOverride) {
    if (!state)
        throw std::runtime_error("Renderer::init must be called before drawing");
    state->draw(scene, styleOverride.value_or(scene.style), width, height, grid, selected, group,
                selectedTaper);
}
void Renderer::drawExposure(Scene& scratch, int width, int height, const Exposure& exposure) {
    if (!state)
        throw std::runtime_error("Renderer::init must be called before drawing");
    state->expose(scratch, &scratch, width, height, exposure);
}
void Renderer::drawStill(const Scene& scene, int width, int height, int lensSamples, int spatialSamples) {
    if (!state)
        throw std::runtime_error("Renderer::init must be called before drawing");
    Exposure exposure;
    exposure.lensSamples = lensSamples;
    exposure.spatialSamples = spatialSamples;
    state->expose(scene, nullptr, width, height, exposure);
}
ID3D11ShaderResourceView* Renderer::view() const {
    return state && state->ready ? state->output.srv.Get() : nullptr;
}
void Renderer::prepareSprite(const std::string& path) {
    if (!state || path.empty())
        throw std::runtime_error("A sprite preview needs a renderer and an image path.");
    AssetKey key{Shape::Sprite, 0, path};
    auto found = state->assets.find(key);
    if (found != state->assets.end() && found->second.error.empty())
        return;
    // No draw or camera change. Publish only after decoding and GPU upload
    // succeed, preserving a previous failure diagnostic if import fails again.
    auto loaded = state->uploadSprite(path);
    state->assets.insert_or_assign(std::move(key), std::move(loaded));
}
ID3D11ShaderResourceView* Renderer::spriteView(const std::string& path, int& width, int& height) const {
    width = height = 0;
    if (!state || path.empty())
        return nullptr;
    auto entry = state->assets.find({Shape::Sprite, 0, path});
    if (entry == state->assets.end() || !entry->second.error.empty() || entry->second.parts.empty())
        return state->library.colorPreview(*state, path, width, height);
    auto& asset = entry->second;
    const auto& material = asset.parts.front().material;
    return displayColor(*state, material.image[Base], asset.spriteDisplay, material.sizes[Base], width,
                        height);
}
const std::string& Renderer::warning() const {
    static const std::string none;
    return state ? state->warning : none;
}
RenderStats Renderer::stats() const {
    return state ? state->stats : RenderStats{};
}
uint32_t Renderer::pick(const Scene& scene, float nx, float ny) const {
    if (!view() || !state->ids.texture || state->stats.exposureViews != 1 ||
        !(nx >= 0 && nx < 1 && ny >= 0 && ny < 1))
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
