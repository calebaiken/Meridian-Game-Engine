#pragma once
#include "engine/d3d11/device.hpp"
#include "engine/d3d11/lens_projection.hpp"
#include "engine/renderer.hpp"
#include <DirectXMath.h>
#include <array>

namespace meridian::d3d {
// Build a conservative 16 x 16 pixel tile mask. All 128 lights can overlap a
// tile without a variable-length list or a silent per-tile overflow.
class LightGrid {
  public:
    static constexpr unsigned maxFaces = 16;
    void prepare(const DeviceContext& context, const Scene& scene, const DirectX::XMFLOAT4X4& vp,
                 RenderStats& stats, const LensProjection& lens = {});
    void bind(const DeviceContext& context) const;
    unsigned faces() const { return usedFaces; }
    unsigned columns() const { return unsigned(constants.atlas.x); }
    unsigned rows() const { return unsigned(constants.atlas.y); }
    uint32_t owner(unsigned face) const { return faceOwner[face]; }
    const DirectX::XMFLOAT4X4& projection(unsigned face) const { return constants.projection[face]; }

  private:
    struct Source {
        DirectX::XMFLOAT4 positionRange, colorPower, axisOuter, shape;
    };
    struct Data {
        DirectX::XMFLOAT4 atlas;
        DirectX::XMFLOAT4X4 projection[maxFaces];
        Source sources[128];
    };
    struct Tile {
        uint32_t mask[4];
    };
    Data constants{};
    std::array<uint32_t, maxFaces> faceOwner{};
    unsigned usedFaces = 0;
    int columnsInTiles = 0, rowsInTiles = 0;
    std::vector<Tile> tiles;
    ComPtr<ID3D11Buffer> lightBuffer;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
};
} // namespace meridian::d3d
