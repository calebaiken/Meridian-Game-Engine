#include "engine/assets.hpp"
#include "engine/files.hpp"
#include <wincodec.h>
#include <wrl/client.h>
#include <cstring>
#include <algorithm>

namespace meridian {
using Microsoft::WRL::ComPtr;
std::vector<uint8_t> encodePNG(const Image& im) {
    if (im.width < 1 || im.height < 1 || im.width > 16384 || im.height > 16384 ||
        im.rgba.size() != size_t(im.width) * im.height * 4)
        throw std::runtime_error("Expected a positive, tightly packed RGBA8 image");
    auto require = [](HRESULT hr) {
        if (FAILED(hr))
            throw std::runtime_error("Windows PNG encode failed");
    };
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IStream> stream;
    require(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    require(CreateStreamOnHGlobal(nullptr, TRUE, &stream));
    require(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder));
    require(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache));
    require(encoder->CreateNewFrame(&frame, nullptr));
    require(frame->Initialize(nullptr));
    require(frame->SetSize(im.width, im.height));
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    require(frame->SetPixelFormat(&format));
    if (format != GUID_WICPixelFormat32bppBGRA)
        throw std::runtime_error("Windows PNG encoder lacks BGRA support");
    UINT stride = UINT(im.width) * 4;
    std::vector<uint8_t> row(stride);
    for (int y = 0; y < im.height; y++) {
        std::memcpy(row.data(), im.rgba.data() + size_t(y) * stride, stride);
        for (UINT x = 0; x < stride; x += 4)
            std::swap(row[x], row[x + 2]);
        require(frame->WritePixels(1, stride, stride, row.data()));
    }
    require(frame->Commit());
    require(encoder->Commit());
    STATSTG info{};
    require(stream->Stat(&info, STATFLAG_NONAME));
    if (!info.cbSize.QuadPart || info.cbSize.HighPart)
        throw std::runtime_error("Invalid PNG file size");
    std::vector<uint8_t> result(info.cbSize.LowPart);
    require(stream->Seek({}, STREAM_SEEK_SET, nullptr));
    ULONG got = 0;
    require(stream->Read(result.data(), ULONG(result.size()), &got));
    if (got != result.size())
        throw std::runtime_error("Incomplete PNG encode");
    return result;
}
void savePNG(const Image& image, const std::string& path, bool replace) {
    auto file = localFile(path);
    auto encoded = encodePNG(image);
    publish(file, encoded.data(), encoded.size(), replace);
}
} // namespace meridian
