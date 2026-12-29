#include "engine/d3d11/sky.hpp"
#include "engine/prefilter.hpp"
#include <bit>
#include <cmath>
#include <numbers>

namespace meridian::d3d {
namespace {
using View = ComPtr<ID3D11ShaderResourceView>;
using Packed = uint32_t;
constexpr int maxWidth = 4096, maxHeight = 2048;

// Convert nonnegative linear light to an unsigned float with a 5-bit exponent.
// Round to nearest even and saturate to the largest finite code. Small inputs
// use fixed subnormal spacing, avoiding large shifts for a zero channel.
template <int bits> unsigned channel(float v) {
    constexpr unsigned unit = 1u << bits;
    if (v < 0x1p-14f) {
        const float scaled = v * (16384.f * unit);
        const unsigned base = unsigned(scaled);
        const float part = scaled - base;
        return base + (part > .5f || (part == .5f && (base & 1u)));
    }
    constexpr int shift = 23 - bits;
    const unsigned value = std::bit_cast<uint32_t>(v) - ((127u - 15u) << 23);
    const unsigned bias = ((1u << (shift - 1)) - 1u) + ((value >> shift) & 1u);
    return std::min(31u * unit - 1, (value + bias) >> shift);
}
Packed pack(Vec3 rgb) {
    return channel<6>(rgb.x) | (channel<6>(rgb.y) << 11) | (channel<5>(rgb.z) << 22);
}

// Source pixels are constant over their angular cells. A wide sky is reduced
// directly into the upload buffer, with one row of double precision scratch.
struct Overlap {
    int input, output;
    double weight;
};
std::vector<Overlap> overlaps(int input, int output, bool polar) {
    std::vector<Overlap> list;
    list.reserve(input + output);
    for (int i = 0, j = 0; i < input && j < output;) {
        const int endI = (i + 1) * output, endJ = (j + 1) * input;
        const int a = std::max(i * output, j * input), b = std::min(endI, endJ);
        double weight = double(b - a) / input;
        if (polar) {
            const double step = std::numbers::pi / (input * output);
            weight = (std::cos(a * step) - std::cos(b * step)) /
                     (std::cos(j * input * step) - std::cos(endJ * step));
        }
        list.push_back({i, j, weight});
        i += endI <= endJ;
        j += endJ <= endI;
    }
    return list;
}
std::vector<Packed> downsample(const RadianceImage& sky, int width, int height) {
    std::vector<Packed> pixels(size_t(width) * height);
    if (sky.width == width && sky.height == height) {
        std::transform(sky.pixels.begin(), sky.pixels.end(), pixels.begin(), pack);
        return pixels;
    }
    const auto columns = overlaps(sky.width, width, false);
    const auto rows = overlaps(sky.height, height, true);
    struct RGB {
        double r, g, b;
    };
    std::vector<RGB> row(width);
    size_t current = 0;
    for (int y = 0; y < height; ++y) {
        std::fill(row.begin(), row.end(), RGB{});
        while (current < rows.size() && rows[current].output == y) {
            const auto& source = rows[current++];
            const Vec3* line = sky.pixels.data() + source.input * sky.width;
            for (auto [i, j, area] : columns) {
                const double w = area * source.weight;
                row[j].r += w * line[i].x;
                row[j].g += w * line[i].y;
                row[j].b += w * line[i].z;
            }
        }
        for (int x = 0; x < width; ++x)
            pixels[y * width + x] = pack({float(row[x].r), float(row[x].g), float(row[x].b)});
    }
    return pixels;
}

View texture(const DeviceContext& ctx, int width, int height, DXGI_FORMAT format,
             const D3D11_SUBRESOURCE_DATA* payload, uint64_t& bytes, int cubeLevels = 0) {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = cubeLevels ? cubeLevels : 1;
    desc.ArraySize = cubeLevels ? 6 : 1;
    desc.SampleDesc.Count = 1;
    desc.Format = format;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.MiscFlags = cubeLevels ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0;
    ComPtr<ID3D11Texture2D> image;
    check(ctx.device->CreateTexture2D(&desc, payload, &image), "sky texture");
    D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = format;
    if (cubeLevels) {
        srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
        srv.TextureCube.MipLevels = cubeLevels;
    } else {
        srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MipLevels = 1;
    }
    View view;
    check(ctx.device->CreateShaderResourceView(image.Get(), &srv, &view), "sky texture view");
    for (UINT mip = 0; mip < desc.MipLevels; ++mip)
        bytes += uint64_t(payload[mip].SysMemPitch) * (desc.Height >> mip) * desc.ArraySize;
    return view;
}
View uploadPanorama(const DeviceContext& ctx, const RadianceImage& sky, uint64_t& bytes) {
    const int width = std::min(sky.width, maxWidth), height = std::min(sky.height, maxHeight);
    const auto pixels = downsample(sky, width, height);
    const D3D11_SUBRESOURCE_DATA payload{pixels.data(), UINT(width * sizeof(Packed)), 0};
    return texture(ctx, width, height, DXGI_FORMAT_R11G11B10_FLOAT, &payload, bytes);
}
View uploadReflections(const DeviceContext& ctx, const ReflectionCube& cube, uint64_t& bytes) {
    std::array<std::vector<Packed>, 6 * reflectionMipCount> pixels;
    std::array<D3D11_SUBRESOURCE_DATA, 6 * reflectionMipCount> payload{};
    for (int face = 0; face < 6; ++face)
        for (int mip = 0; mip < reflectionMipCount; ++mip) {
            const auto index = D3D11CalcSubresource(mip, face, reflectionMipCount);
            const auto& source = cube[mip].faces[face];
            auto& packed = pixels[index];
            packed.resize(source.size());
            std::transform(source.begin(), source.end(), packed.begin(), pack);
            payload[index] = {packed.data(), UINT(cube[mip].size * sizeof(Packed)), 0};
        }
    return texture(ctx, reflectionFaceSize, reflectionFaceSize, DXGI_FORMAT_R11G11B10_FLOAT, payload.data(),
                   bytes, reflectionMipCount);
}
} // namespace

void Sky::update(const DeviceContext& ctx, const Environment& env) {
    const double angle = std::remainder(double(env.skyYaw), 360.) * (std::numbers::pi / 180.);
    data.cosine = float(std::cos(angle));
    data.sine = float(std::sin(angle));
    data.gain = env.skyGain;
    data.maxLod = reflectionLod(1);
    ctx.upload(constants.Get(), data);
    yaw = env.skyYaw;
}
void Sky::load(const DeviceContext& ctx, const Environment& env) {
    auto sky = loadRadiance(env.sky);
    // Leave bright emitters well above the packed range during filtering.
    // Bound pathological RGBE exponents before the SH projection and tonemap.
    for (auto& p : sky.pixels)
        for (int k = 0; k < 3; ++k)
            p[k] = std::min(p[k], 1e12f);
    const auto sh = diffuseSH(sky);
    for (size_t i = 0; i < sh.size(); ++i)
        data.sh[i] = {sh[i].x, sh[i].y, sh[i].z, 0};
    constants = ctx.buffer(D3D11_BIND_CONSTANT_BUFFER, sizeof(Data));
    bytes = sizeof(Data);
    update(ctx, env);
    reflections = uploadReflections(ctx, prefilterGGX(sky), bytes);
    panorama = uploadPanorama(ctx, sky, bytes);
    const auto& lut = ggxDFG();
    const D3D11_SUBRESOURCE_DATA payload{lut.data(), UINT(sizeof(lut[0]) * dfgSize), 0};
    dfg = texture(ctx, dfgSize, dfgSize, DXGI_FORMAT_R32G32_FLOAT, &payload, bytes);
    D3D11_SAMPLER_DESC desc{};
    desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    desc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    desc.AddressV = desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    desc.MaxLOD = D3D11_FLOAT32_MAX;
    desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    desc.MaxAnisotropy = 1;
    check(ctx.device->CreateSamplerState(&desc, &sampler), "sky sampler");
}
bool Sky::bind(const DeviceContext& ctx, const Environment& env, RenderStats& stats, std::string& warning) {
    if (source != env.sky || (context && context.Get() != ctx.dc.Get()))
        clear();
    if (env.sky.empty())
        return false;
    if (source.empty()) {
        try {
            source = env.sky;
            load(ctx, env);
            context = ctx.dc;
            ++stats.skyLoads;
        } catch (const std::exception& ex) {
            clear();
            source = env.sky;
            error = "Sky " + source + " - " + ex.what();
        }
    }
    if (!error.empty()) {
        if (warning.empty())
            warning = error;
        return false;
    }
    if (env.skyYaw != yaw || env.skyGain != data.gain)
        update(ctx, env);
    ID3D11ShaderResourceView* resources[] = {panorama.Get(), reflections.Get(), dfg.Get()};
    context->PSSetShaderResources(12, 3, resources);
    context->PSSetSamplers(8, 1, sampler.GetAddressOf());
    context->PSSetConstantBuffers(3, 1, constants.GetAddressOf());
    stats.skyBytes = bytes;
    stats.assetBytes += bytes;
    return true;
}
void Sky::clear() {
    if (context) {
        ID3D11ShaderResourceView* resources[3]{};
        ID3D11SamplerState* filter = nullptr;
        ID3D11Buffer* buffer = nullptr;
        context->PSSetShaderResources(12, 3, resources);
        context->PSSetSamplers(8, 1, &filter);
        context->PSSetConstantBuffers(3, 1, &buffer);
        context.Reset();
    }
    panorama.Reset();
    reflections.Reset();
    dfg.Reset();
    sampler.Reset();
    constants.Reset();
    bytes = 0;
    source.clear();
    error.clear();
}
void Sky::reload(const std::string& path) {
    if (source == path)
        clear();
}
} // namespace meridian::d3d
