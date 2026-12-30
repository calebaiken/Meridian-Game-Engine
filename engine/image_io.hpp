#pragma once
#include "engine/assets.hpp"
#include <stdexcept>

namespace meridian::detail {
inline constexpr size_t maxImageBytes = 256u << 20;
inline constexpr unsigned maxImageSide = 8192;
inline bool supportedSize(unsigned width, unsigned height) {
    return width && height && width <= maxImageSide && height <= maxImageSide;
}
inline void checkImageSize(unsigned width, unsigned height, size_t remaining) {
    if (!supportedSize(width, height))
        throw std::runtime_error("Image exceeds 8192 pixels per side");
    if (size_t(width) * height * 4 > remaining)
        throw std::runtime_error("GLB texture budget exceeds 384 MiB");
}
inline void checkPNG(const Image& im) {
    if (im.width < 1 || im.height < 1 || im.width > 16384 || im.height > 16384 ||
        im.rgba.size() != size_t(im.width) * im.height * 4)
        throw std::runtime_error("Expected a positive, tightly packed RGBA8 image");
}
// Embedded textures and standalone images use exactly the same decoder.
// Remaining bytes cap decoded RGBA storage, excluding transient codec buffers.
Image decodeImage(const uint8_t* data, size_t bytes, size_t remaining = maxImageBytes);
} // namespace meridian::detail
