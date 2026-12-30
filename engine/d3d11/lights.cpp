#include "engine/d3d11/lights.hpp"
#include "engine/camera.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

using namespace DirectX;
namespace meridian::d3d {
namespace {
constexpr int tileSize = 16;
struct Rectangle {
    int left, top, right, bottom;
};
struct Candidate {
    const Entity* entity;
    Rectangle bounds;
    float distance2;
};
float linearColor(float s) {
    return s <= .04045f ? s / 12.92f : std::pow((s + .055f) / 1.055f, 2.4f);
}
XMVECTOR point(Vec3 p) {
    return XMVectorSet(p.x, p.y, p.z, 1);
}

// Clip a world-space box enclosing the light's influence before projection.
// When it crosses the eye plane the finite corner projections need not bound
// the projected volume. Cover the whole screen in that case.
bool project(FXMMATRIX volume, int width, int height, Rectangle& result) {
    const auto center = volume.r[3];
    const auto dx = volume.r[0], dy = volume.r[1], dz = volume.r[2];
    const XMVECTOR extent = XMVectorAbs(dx) + XMVectorAbs(dy) + XMVectorAbs(dz);
    const XMVECTOR lo = center - extent, hi = center + extent;
    const float w = XMVectorGetW(hi);
    if (w <= 0 || XMVectorGetZ(hi) < 0 || XMVectorGetZ(lo) > w || XMVectorGetX(lo) > w ||
        XMVectorGetX(hi) < -w || XMVectorGetY(lo) > w || XMVectorGetY(hi) < -w)
        return false;
    if (XMVectorGetW(lo) < 1e-4f) {
        result = {0, 0, (width + tileSize - 1) / tileSize, (height + tileSize - 1) / tileSize};
        return true;
    }
    XMVECTOR minimum = XMVectorSplatOne(), maximum = XMVectorReplicate(-1);
    for (int z : {-1, 1})
        for (int y : {-1, 1})
            for (int x : {-1, 1}) {
                XMVECTOR corner = center + dx * float(x) + dy * float(y) + dz * float(z);
                XMVECTOR ndc = corner / XMVectorSplatW(corner);
                minimum = XMVectorMin(minimum, ndc);
                maximum = XMVectorMax(maximum, ndc);
            }
    auto first = [](float ndc, int pixels) {
        return int(std::max(0.f, (ndc + 1) * (.5f * pixels) - 1)) / tileSize;
    };
    auto last = [](float ndc, int pixels) {
        // An influence volume can approach the eye without crossing it.
        // Bound the projected extent before converting to integer pixels.
        const float edge = std::min(float(pixels), (ndc + 1) * (.5f * pixels) + 1);
        return (int(std::ceil(edge)) + tileSize - 1) / tileSize;
    };
    result = {first(XMVectorGetX(minimum), width), first(-XMVectorGetY(maximum), height),
              last(XMVectorGetX(maximum), width), last(-XMVectorGetY(minimum), height)};
    return result.left < result.right && result.top < result.bottom;
}
XMVECTOR spotDirection(const Entity& e) {
    const auto r = e.rotation;
    const auto m = XMMatrixRotationRollPitchYaw(XMConvertToRadians(r.x), XMConvertToRadians(r.y),
                                                XMConvertToRadians(r.z));
    return m.r[2];
}
} // namespace

void LightGrid::prepare(const DeviceContext& ctx, const Scene& scene, const XMFLOAT4X4& vp,
                        RenderStats& stats, const LensProjection& lens) {
    static_assert(sizeof(Source) == 64 && sizeof(Data) == 9232);
    usedFaces = 0;
    std::array<Candidate, 128> active{};
    size_t count = 0;
    if (scene.dimension != Dimension::Flat) {
        const auto view = XMLoadFloat4x4(&vp);
        const auto eye = point(effectiveCamera(scene.dimension, scene.camera).position);
        for (const Entity& e : scene.entities) {
            if (!e.enabled || e.light.kind == LightKind::Off || e.light.intensity <= 0)
                continue;
            const float r = e.light.range;
            const XMMATRIX volume(view.r[0] * r, view.r[1] * r, view.r[2] * r,
                                  XMVector4Transform(point(e.position), view));
            Rectangle bounds{};
            bool visible = false;
            if (lens.samples.empty()) {
                visible = project(volume, stats.width, stats.height, bounds);
            } else {
                // One conservative grid for all rays. A light can enter
                // from a side of the aperture and miss the central view.
                for (const auto& sample : lens.samples) {
                    Rectangle tile;
                    if (!project(lens.project(volume, sample), stats.width, stats.height, tile))
                        continue;
                    if (!visible)
                        bounds = tile;
                    else
                        bounds = {std::min(bounds.left, tile.left), std::min(bounds.top, tile.top),
                                  std::max(bounds.right, tile.right), std::max(bounds.bottom, tile.bottom)};
                    visible = true;
                }
            }
            if (!visible) {
                ++stats.culledLights;
                continue;
            }
            if (count == active.size())
                throw std::runtime_error("A view supports up to 128 local lights.");
            const auto delta = eye - point(e.position);
            active[count++] = {&e, bounds, XMVectorGetX(XMVector3LengthSq(delta))};
        }
    }
    if (!count) {
        texture.Reset();
        view.Reset();
        lightBuffer.Reset();
        columnsInTiles = rowsInTiles = 0;
        return;
    }
    stats.localLights = uint32_t(count);
    // Use stable scene indices for the masks. Assign the independent shadow
    // budget by distance, breaking ties by object ID, never by pointer value.
    const int across = (stats.width + tileSize - 1) / tileSize,
              down = (stats.height + tileSize - 1) / tileSize;
    tiles.assign(size_t(across) * down, Tile{});
    std::array<unsigned, 128> order;
    unsigned eligible = 0;
    for (unsigned index = 0; index < count; ++index) {
        const auto& e = *active[index].entity;
        const auto& light = e.light;
        const auto& c = light.color;
        auto& source = constants.sources[index];
        source.positionRange = {e.position.x, e.position.y, e.position.z, 1 / (light.range * light.range)};
        source.colorPower = {linearColor(c.x), linearColor(c.y), linearColor(c.z), light.intensity};
        const bool spot = light.kind == LightKind::Spot;
        const float outer = std::cos(XMConvertToRadians(light.outer));
        XMStoreFloat4(&source.axisOuter, spotDirection(e));
        source.axisOuter.w = outer;
        source.shape = {light.radius * light.radius,
                        1 / std::max(1e-8f, std::cos(XMConvertToRadians(light.inner)) - outer),
                        spot ? 1.f : 0.f, -1.f};
        const auto [left, top, right, bottom] = active[index].bounds;
        for (int y = top; y < bottom; ++y)
            for (int x = left; x < right; ++x)
                tiles[size_t(y) * across + x].mask[index / 32] |= 1u << (index % 32);
        stats.lightTileReferences += uint32_t((right - left) * (bottom - top));
        if (scene.environment.shadows && light.shadows)
            order[eligible++] = index;
    }
    std::sort(order.begin(), order.begin() + eligible, [&](unsigned i, unsigned j) {
        const auto& a = active[i];
        const auto& b = active[j];
        if (a.distance2 != b.distance2)
            return a.distance2 < b.distance2;
        return a.entity->id < b.entity->id;
    });
    constexpr Vec3 axes[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (unsigned pos = 0; pos < eligible; ++pos) {
        const unsigned index = order[pos];
        const auto& e = *active[index].entity;
        const auto& l = e.light;
        const bool spot = l.kind == LightKind::Spot;
        const unsigned required = spot ? 1 : 6;
        if (usedFaces + required > maxFaces) {
            ++stats.unshadowedByBudget;
            continue;
        }
        constants.sources[index].shape.w = float(usedFaces);
        float aperture = spot ? XMConvertToRadians(l.outer * 2) : XM_PIDIV2;
        auto lens = XMMatrixPerspectiveFovLH(aperture, 1, std::clamp(l.range * .001f, .001f, .05f), l.range);
        for (unsigned face = 0; face < required; ++face) {
            const auto axis = spot ? spotDirection(e) : XMVectorSetW(point(axes[face]), 0);
            const auto up =
                std::abs(XMVectorGetY(axis)) > .999f ? XMVectorSet(0, 0, 1, 0) : XMVectorSet(0, 1, 0, 0);
            XMStoreFloat4x4(&constants.projection[usedFaces],
                            XMMatrixLookToLH(point(e.position), axis, up) * lens);
            faceOwner[usedFaces] = e.id;
            ++usedFaces;
        }
    }
    const unsigned columns = std::max(1u, unsigned(std::ceil(std::sqrt(float(usedFaces)))));
    constants.atlas = {float(columns), float((usedFaces + columns - 1) / columns), 0, 0};
    stats.shadowFaces = usedFaces;
    if (!lightBuffer)
        lightBuffer = ctx.buffer(D3D11_BIND_CONSTANT_BUFFER, sizeof(constants));
    ctx.upload(lightBuffer.Get(), constants);
    if (columnsInTiles != across || rowsInTiles != down) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = across;
        desc.Height = down;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R32G32B32A32_UINT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        ComPtr<ID3D11Texture2D> newTexture;
        ComPtr<ID3D11ShaderResourceView> newView;
        check(ctx.device->CreateTexture2D(&desc, nullptr, &newTexture), "light tile map");
        check(ctx.device->CreateShaderResourceView(newTexture.Get(), nullptr, &newView), "light tile view");
        texture = std::move(newTexture);
        view = std::move(newView);
        columnsInTiles = across;
        rowsInTiles = down;
    }
    D3D11_MAPPED_SUBRESOURCE map{};
    check(ctx.dc->Map(texture.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map), "light tile upload");
    for (int i = 0; i < down; ++i)
        std::memcpy(static_cast<unsigned char*>(map.pData) + size_t(i) * map.RowPitch,
                    tiles.data() + size_t(i) * across, sizeof(Tile) * across);
    ctx.dc->Unmap(texture.Get(), 0);
    stats.lightGridBytes = tiles.size() * sizeof(Tile);
}
void LightGrid::bind(const DeviceContext& ctx) const {
    ctx.dc->PSSetConstantBuffers(2, 1, lightBuffer.GetAddressOf());
    ctx.dc->PSSetShaderResources(10, 1, view.GetAddressOf());
}
} // namespace meridian::d3d
