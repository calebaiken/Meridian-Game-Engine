#include "engine/image_io.hpp"
#include "engine/linux/files.hpp"
#include <algorithm>
#include <bit>
#include <csetjmp>
#include <cstdio>
#include <cstring>
#include <new>
#include <jpeglib.h>
#include <png.h>

namespace meridian {
namespace {
// During a probe only the header prefix is resident. JPEG and PNG can read
// further metadata from the file without ever starting pixel decompression.
struct Source {
    const uint8_t* data;
    size_t size;
    std::FILE* probe = nullptr;
    size_t probeSize = 0;
};

// Keep the codec handles and output containers in the caller of each setjmp
// frame. A codec error never jumps over a C++ object requiring destruction.
struct Png {
    png_structp codec = nullptr;
    png_infop info = nullptr;
    bool writing = false;
    ~Png() {
        if (writing)
            png_destroy_write_struct(&codec, &info);
        else
            png_destroy_read_struct(&codec, &info, nullptr);
    }
    static void fail(png_structp png, png_const_charp) { png_longjmp(png, 1); }
    static void warn(png_structp, png_const_charp) {}
    static void take(png_structp png, png_bytep dest, size_t count) {
        auto& src = *static_cast<Source*>(png_get_io_ptr(png));
        if (count > src.size)
            png_error(png, "Short PNG");
        std::memcpy(dest, src.data, count);
        src.data += count;
        src.size -= count;
    }
    void read(Source src, size_t remaining, Image& out) {
        codec = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, fail, warn);
        if (!codec)
            throw std::bad_alloc();
        if (setjmp(png_jmpbuf(codec)))
            throw std::runtime_error("Invalid or incomplete PNG texture");
        info = png_create_info_struct(codec);
        if (!info)
            throw std::bad_alloc();
        if (src.probe)
            png_init_io(codec, src.probe);
        else
            png_set_read_fn(codec, &src, take);
        // Decode raw texture samples. A gamma or color profile must not
        // change normals or packed roughness, metalness and occlusion maps.
        png_set_keep_unknown_chunks(codec, PNG_HANDLE_CHUNK_NEVER, nullptr, -1);
        png_set_chunk_malloc_max(codec, 1u << 20);
        png_set_crc_action(codec, PNG_CRC_ERROR_QUIT, PNG_CRC_ERROR_QUIT);
        png_read_info(codec, info);
        auto w = png_get_image_width(codec, info), h = png_get_image_height(codec, info);
        detail::checkImageSize(w, h, remaining);
        out.width = int(w);
        out.height = int(h);
        if (src.probe)
            return;
        png_set_expand(codec);
        png_set_gray_to_rgb(codec);
        png_set_strip_16(codec); // Keep the high byte of each 16-bit channel.
        if (!(png_get_color_type(codec, info) & PNG_COLOR_MASK_ALPHA) &&
            !png_get_valid(codec, info, PNG_INFO_tRNS))
            png_set_add_alpha(codec, 255, PNG_FILLER_AFTER);
        const int passes = png_set_interlace_handling(codec);
        png_read_update_info(codec, info);
        if (png_get_rowbytes(codec, info) != w * 4)
            throw std::runtime_error("Unsupported PNG pixel format");
        out.rgba.resize(size_t(w) * h * 4);
        for (int pass = 0; pass < passes; ++pass)
            for (unsigned y = 0; y < h; ++y)
                png_read_row(codec, out.rgba.data() + size_t(y) * w * 4, nullptr);
        png_read_end(codec, nullptr);
    }
    static void append(png_structp png, png_bytep data, size_t count) {
        auto& bytes = *static_cast<std::vector<uint8_t>*>(png_get_io_ptr(png));
        try {
            bytes.insert(bytes.end(), data, data + count);
            return;
        } catch (...) {
        }
        png_error(png, "PNG output allocation failed");
    }
    void write(const Image& im, std::vector<uint8_t>& bytes) {
        writing = true;
        codec = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, fail, warn);
        if (!codec)
            throw std::bad_alloc();
        if (setjmp(png_jmpbuf(codec)))
            throw std::runtime_error("PNG encode failed");
        info = png_create_info_struct(codec);
        if (!info)
            throw std::bad_alloc();
        png_set_write_fn(codec, &bytes, append, nullptr);
        png_set_IHDR(codec, info, im.width, im.height, 8, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE,
                     PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
        png_write_info(codec, info);
        for (int y = 0; y < im.height; ++y)
            png_write_row(codec, im.rgba.data() + size_t(y) * im.width * 4);
        png_write_end(codec, info);
    }
};

struct Jpeg {
    struct Error : jpeg_error_mgr {
        std::jmp_buf jump;
    } error{};
    jpeg_decompress_struct codec{};
    ~Jpeg() { jpeg_destroy_decompress(&codec); }
    static void fail(j_common_ptr c) { std::longjmp(static_cast<Error*>(c->err)->jump, 1); }
    void read(Source src, size_t remaining, Image& out) {
        codec.err = jpeg_std_error(&error);
        error.error_exit = fail;
        // libjpeg ordinarily synthesizes an end marker for a truncated scan.
        error.emit_message = [](j_common_ptr c, int level) {
            if (level < 0)
                fail(c);
        };
        if (setjmp(error.jump))
            throw std::runtime_error("Invalid or incomplete JPEG texture");
        jpeg_create_decompress(&codec);
        if (src.probe)
            jpeg_stdio_src(&codec, src.probe);
        else
            jpeg_mem_src(&codec, src.data, src.size);
        if (jpeg_read_header(&codec, TRUE) != JPEG_HEADER_OK || codec.data_precision != 8 ||
            (codec.num_components != 1 && codec.num_components != 3))
            throw std::runtime_error("Expected an 8-bit grayscale or color JPEG");
        detail::checkImageSize(codec.image_width, codec.image_height, remaining);
        out.width = int(codec.image_width);
        out.height = int(codec.image_height);
        if (src.probe)
            return;
#ifdef JCS_ALPHA_EXTENSIONS
        codec.out_color_space = JCS_EXT_RGBA;
#else
        codec.out_color_space = JCS_RGB;
#endif
        if (!jpeg_start_decompress(&codec))
            throw std::runtime_error("Incomplete JPEG data");
        out.rgba.resize(size_t(out.width) * out.height * 4);
        while (codec.output_scanline < codec.output_height) {
            auto row = out.rgba.data() + size_t(codec.output_scanline) * out.width * 4;
            if (jpeg_read_scanlines(&codec, &row, 1) != 1)
                throw std::runtime_error("Incomplete JPEG scan");
#ifndef JCS_ALPHA_EXTENSIONS
            for (int x = out.width - 1; x >= 0; --x) {
                std::memmove(row + 4 * x, row + 3 * x, 3);
                row[4 * x + 3] = 255;
            }
#endif
        }
        if (!jpeg_finish_decompress(&codec))
            throw std::runtime_error("Incomplete JPEG trailer");
    }
};
unsigned little16(const uint8_t* p) {
    return p[0] | (unsigned(p[1]) << 8);
}
unsigned little32(const uint8_t* p) {
    return little16(p) | (little16(p + 2) << 16);
}
// Windows DIBs with uncompressed rows. Plain 32-bit BI_RGB has a reserved
// high byte, not alpha. Only explicit alpha masks describe transparency.
void bitmap(Source src, size_t remaining, Image& out) {
    auto require = [](bool ok) {
        if (!ok)
            throw std::runtime_error("Invalid or unsupported BMP. Use uncompressed bitmap rows.");
    };
    auto p = src.data;
    require(src.size >= 54);
    const unsigned declared = little32(p + 2), offset = little32(p + 10), dib = little32(p + 14);
    const auto length = src.probe ? src.probeSize : src.size;
    require((dib == 40 || dib == 52 || dib == 56 || dib == 108 || dib == 124) && src.size >= 14 + dib &&
            offset >= 14 + dib && offset <= length && little16(p + 26) == 1);
    const unsigned w = little32(p + 18), rawHeight = little32(p + 22);
    const bool topDown = (rawHeight >> 31) != 0;
    const unsigned h = topDown ? 0u - rawHeight : rawHeight;
    detail::checkImageSize(w, h, remaining);
    const unsigned bits = little16(p + 28), mode = little32(p + 30);
    require(bits == 1 || bits == 4 || bits == 8 || bits == 16 || bits == 24 || bits == 32);
    require(!mode || ((mode == 3 || mode == 6) && (bits == 16 || bits == 32)));
    const size_t stride = ((w * bits + 31) / 32) * 4;
    const size_t end = offset + stride * h;
    require(end <= length && (!declared || (declared >= end && declared <= length)));
    const auto imageBytes = little32(p + 34);
    require(!imageBytes ||
            (imageBytes >= stride * h && imageBytes <= (declared ? declared : length) - offset));
    unsigned palette = 0;
    if (bits <= 8) {
        palette = little32(p + 46);
        if (!palette)
            palette = 1u << bits;
        require(palette <= (1u << bits) && offset >= 14 + dib + 4 * palette);
    }
    unsigned shifts[4]{}, maxima[4]{};
    if (mode || bits == 16) {
        const unsigned channels = mode == 6 || (mode == 3 && dib >= 56 && little32(p + 66)) ? 4 : 3;
        require(!mode || (offset >= 54 + 4 * channels && src.size >= 54 + 4 * channels));
        unsigned used = 0;
        for (unsigned i = 0; i < channels; ++i) {
            unsigned mask = mode ? little32(p + 54 + i * 4) : (31u << (10 - i * 5));
            require(mask && !(mask & used) && (bits == 32 || mask <= 65535));
            used |= mask;
            shifts[i] = std::countr_zero(mask);
            maxima[i] = mask >> shifts[i];
            require(!(maxima[i] & (maxima[i] + 1)));
        }
    }
    out.width = int(w);
    out.height = int(h);
    if (src.probe)
        return;
    out.rgba.resize(size_t(w) * h * 4);
    for (unsigned y = 0; y < h; ++y) {
        auto row = p + offset + (topDown ? y : h - y - 1) * stride;
        auto dst = out.rgba.data() + size_t(y) * w * 4;
        for (unsigned x = 0; x < w; ++x, dst += 4) {
            auto pixel = row + x * bits / 8;
            dst[3] = 255;
            if (mode || bits == 16) {
                const unsigned raw = bits == 16 ? little16(pixel) : little32(pixel);
                for (unsigned i = 0; i < 4 && maxima[i]; ++i) {
                    const uint64_t value = (raw >> shifts[i]) & maxima[i];
                    dst[i] = uint8_t((value * 255 + maxima[i] / 2) / maxima[i]);
                }
            } else {
                if (bits <= 8) {
                    const unsigned index = (*pixel >> (8 - bits - x * bits % 8)) & ((1u << bits) - 1);
                    require(index < palette);
                    pixel = p + 14 + dib + 4 * index;
                }
                dst[0] = pixel[2];
                dst[1] = pixel[1];
                dst[2] = pixel[0];
            }
        }
    }
}
Image decode(Source src, size_t remaining) {
    if (!src.data || !src.size || src.size > detail::maxImageBytes)
        throw std::runtime_error("Invalid image size");
    Image image;
    if (src.size >= 8 && !png_sig_cmp(src.data, 0, 8))
        Png{}.read(src, remaining, image);
    else if (src.size >= 2 && src.data[0] == 0xff && src.data[1] == 0xd8)
        Jpeg{}.read(src, remaining, image);
    else if (src.size >= 2 && src.data[0] == 'B' && src.data[1] == 'M')
        bitmap(src, remaining, image);
    else
        throw std::runtime_error("Unable to decode texture. Use a PNG, JPEG or BMP.");
    return image;
}
} // namespace

Image detail::decodeImage(const uint8_t* data, size_t bytes, size_t remaining) {
    return decode({data, bytes}, remaining);
}
bool imageDimensions(const std::string& path, int& width, int& height) noexcept {
    width = height = 0;
    try {
        const auto file = localFile(path);
        linux_files::Descriptor input(::open(file.c_str(), O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK));
        struct stat status{};
        if (input.fd < 0 || ::fstat(input.fd, &status) || !S_ISREG(status.st_mode) || status.st_size <= 0 ||
            uint64_t(status.st_size) > detail::maxImageBytes)
            return false;
        std::unique_ptr<std::FILE, decltype(&std::fclose)> stream(::fdopen(input.fd, "rb"), std::fclose);
        if (!stream)
            return false;
        input.fd = -1; // fdopen transferred ownership.
        // A BITMAPV5HEADER plus its 14-byte file header is the largest DIB we parse.
        uint8_t header[138];
        const auto count = std::min(size_t(status.st_size), sizeof(header));
        if (std::fread(header, 1, count, stream.get()) != count || std::fseek(stream.get(), 0, SEEK_SET))
            return false;
        auto image = decode({header, count, stream.get(), size_t(status.st_size)}, detail::maxImageBytes);
        width = image.width;
        height = image.height;
        return true;
    } catch (...) {
        return false;
    }
}
std::vector<uint8_t> encodePNG(const Image& image) {
    detail::checkPNG(image);
    std::vector<uint8_t> bytes;
    Png{}.write(image, bytes);
    return bytes;
}
} // namespace meridian
