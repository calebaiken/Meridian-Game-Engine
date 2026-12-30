#include "engine/image_io.hpp"
#include "engine/files.hpp"
#include <wincodec.h>
#include <wrl/client.h>
#include <cstring>
#include <algorithm>

namespace meridian {
using Microsoft::WRL::ComPtr;
bool imageDimensions(const std::string& name, int& width, int& height) noexcept {
    width = height = 0;
    try {
        const auto path = localFile(name);
        std::error_code ec;
        const auto bytes = fs::file_size(path, ec);
        if (ec || !bytes || bytes > detail::maxImageBytes)
            return false;
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        UINT w = 0, h = 0;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&factory))) ||
            FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                      WICDecodeMetadataCacheOnDemand, &decoder)) ||
            FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) ||
            !detail::supportedSize(w, h))
            return false;
        width = int(w);
        height = int(h);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}
Image detail::decodeImage(const uint8_t* data, size_t bytes, size_t remaining) {
    auto verify = [](bool ok, const char* error) {
        if (!ok)
            throw std::runtime_error(error);
    };
    ComPtr<IWICImagingFactory> f;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> conv;
    verify(data && bytes > 0 && bytes <= maxImageBytes, "Invalid image size");
    verify(SUCCEEDED(
               CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) &&
               SUCCEEDED(f->CreateStream(&stream)) &&
               SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE*>(data), DWORD(bytes))) &&
               SUCCEEDED(f->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand,
                                                    &decoder)) &&
               SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(f->CreateFormatConverter(&conv)) &&
               SUCCEEDED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                                          nullptr, 0, WICBitmapPaletteTypeCustom)),
           "Unable to decode texture. Use a PNG or JPEG.");
    UINT w = 0, h = 0;
    verify(SUCCEEDED(conv->GetSize(&w, &h)), "Invalid image dimensions");
    checkImageSize(w, h, remaining);
    Image result{int(w), int(h), std::vector<uint8_t>(size_t(w) * h * 4)};
    verify(SUCCEEDED(conv->CopyPixels(nullptr, w * 4, UINT(result.rgba.size()), result.rgba.data())),
           "Incomplete image");
    return result;
}
std::vector<uint8_t> encodePNG(const Image& im) {
    detail::checkPNG(im);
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
} // namespace meridian
