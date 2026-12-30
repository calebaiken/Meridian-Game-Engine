#include "engine/linux/files.hpp"
#include "engine/image_io.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <jpeglib.h>

using namespace meridian;
namespace {
using Bytes = std::vector<uint8_t>;
int checks = 0;
void expect(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
    ++checks;
}
template <class F> void rejects(F operation, const char* message) {
    try {
        operation();
    } catch (const std::runtime_error&) {
        ++checks;
        return;
    }
    throw std::runtime_error(message);
}
struct Temp {
    fs::path dir = fs::temp_directory_path() / ("meridian-images-" + std::to_string(::getpid()));
    fs::path file = dir / "Épreuve-λ.png";
    fs::path model = dir / "物.glb";
    Temp() {
        if (!fs::create_directory(dir))
            throw std::runtime_error("Test directory collision");
    }
    ~Temp() {
        std::error_code ec;
        fs::remove(file, ec);
        fs::remove(model, ec);
        fs::remove(dir, ec);
    }
    void write(const Bytes& bytes) const { publish(file, bytes.data(), bytes.size(), true); }
    void dimensions(int width, int height) const {
        int w = 123, h = 456;
        expect(imageDimensions(file.native(), w, h) && w == width && h == height, "Wrong image dimensions");
    }
};
void noDimensions(const std::string& path) {
    int w = 35, h = 42;
    expect(!imageDimensions(path, w, h) && !w && !h, "Metadata probe must clear both dimensions on failure");
}
Image decode(const Bytes& bytes) {
    return detail::decodeImage(bytes.data(), bytes.size());
}
void verifyBudget(const Bytes& bytes, size_t decoded) {
    expect(detail::decodeImage(bytes.data(), bytes.size(), decoded).rgba.size() == decoded,
           "An exact fit exceeded the remaining texture budget");
    rejects([&] { detail::decodeImage(bytes.data(), bytes.size(), decoded - 1); }, "Texture exceeded budget");
}
void checkPNG(const Temp& t) {
    const Image original{3, 2, {1,   2,  3,  0, 0,  35, 201, 127, 213, 57, 6,   255,
                                151, 48, 63, 1, 17, 81, 88,  254, 173, 0,  232, 0}};
    const auto path = t.file.native();
    savePNG(original, path);
    t.dimensions(3, 2);
    expect(loadImage(path).rgba == original.rgba, "PNG round trip changed straight RGBA or orientation");
    const auto encoded = readBytes(path, 1u << 16);
    verifyBudget(encoded, original.rgba.size());
    Image other{1, 1, {5, 8, 3, 92}};
    rejects([&] { savePNG(other, path); }, "Default PNG publication replaced a file");
    expect(readBytes(path, 1u << 16) == encoded, "Rejected overwrite changed destination");
    savePNG(other, path, true);
    expect(loadImage(path).rgba == other.rgba, "Explicit PNG replacement failed");
    other.rgba.pop_back();
    rejects([&] { savePNG(other, path, true); }, "Accepted partial RGBA pixel");
    t.dimensions(1, 1);
    rejects([&] { encodePNG({0, 1, {}}); }, "Accepted zero width");
    rejects([&] { encodePNG({16385, 1, Bytes(16385 * 4)}); }, "Accepted an oversized PNG export");
    for (const int width : {8192, 8193, 16384}) {
        savePNG({width, 1, Bytes(width * 4)}, path, true);
        if (width == 8192) {
            t.dimensions(width, 1);
            expect(loadImage(path).width == width, "Exact image size cap");
        } else {
            noDimensions(path);
            rejects([&] { loadImage(path); }, "Oversized texture decoded");
        }
    }

    // Independent PNG fixtures, assembled from raw filtered rows with zlib.
    // A 1-bit palette with gAMA 1.0 and tRNS must retain encoded texture values.
    const Bytes palette{137, 80, 78, 71,  13,  10,  26, 10,  0,   0,   0,   13,  73,  72,  68,  82,  0,
                        0,   0,  2,  0,   0,   0,   1,  1,   3,   0,   0,   0,   206, 236, 237, 201, 0,
                        0,   0,  4,  103, 65,  77,  65, 0,   1,   134, 160, 49,  232, 150, 95,  0,   0,
                        0,   6,  80, 76,  84,  69,  21, 67,  119, 200, 130, 59,  56,  197, 68,  78,  0,
                        0,   0,  2,  116, 82,  78,  83, 0,   127, 182, 41,  161, 149, 0,   0,   0,   10,
                        73,  68, 65, 84,  120, 156, 99, 112, 0,   0,   0,   66,  0,   65,  41,  55,  244,
                        239, 0,  0,  0,   0,   73,  69, 78,  68,  174, 66,  96,  130};
    expect(decode(palette).rgba == Bytes{21, 67, 119, 0, 200, 130, 59, 127}, "PNG palette or transparency");
    const Bytes adam7{137, 80,  78, 71,  13,  10,  26,  10,  0,   0,   0,  13,  73,  72,  68,  82,  0,
                      0,   0,   2,  0,   0,   0,   2,   8,   6,   0,   0,  1,   5,   177, 61,  178, 0,
                      0,   0,   27, 73,  68,  65,  84,  120, 156, 99,  96, 100, 98,  102, 97,  96,  101,
                      99,  231, 96, 224, 228, 226, 230, 225, 229, 227, 23, 0,   0,   3,   113, 0,   137,
                      136, 97,  55, 221, 0,   0,   0,   0,   73,  69,  78, 68,  174, 66,  96,  130};
    expect(decode(adam7).rgba == Bytes{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16},
           "Adam7 PNG row order");
    const Bytes gray{137, 80,  78,  71,  13,  10, 26, 10, 0,   0,   0,   13,  73,  72,  68, 82, 0,  0,   0,
                     2,   0,   0,   0,   1,   16, 4,  0,  0,   0,   14,  187, 107, 66,  0,  0,  0,  17,  73,
                     68,  65,  84,  120, 156, 99, 72, 78, 214, 214, 254, 255, 159, 153, 25, 0,  14, 177, 3,
                     33,  112, 175, 96,  39,  0,  0,  0,  0,   73,  69,  78,  68,  174, 66, 96, 130};
    expect(decode(gray).rgba == Bytes{99, 99, 99, 43, 255, 255, 255, 3}, "16-bit PNG gray and alpha");
    const Bytes rgb16{137, 80,  78,  71, 13, 10,  26, 10,  0,  0,   0,   13, 73,  72,  68,  82,
                      0,   0,   0,   2,  0,  0,   0,  1,   16, 2,   0,   0,  0,   43,  208, 52,
                      158, 0,   0,   0,  21, 73,  68, 65,  84, 120, 156, 99, 208, 255, 31,  205,
                      124, 159, 233, 13, 79, 241, 53, 163, 47, 0,   35,  79, 5,   213, 150, 181,
                      174, 122, 0,   0,  0,  0,   73, 69,  78, 68,  174, 66, 96,  130};
    expect(decode(rgb16).rgba == Bytes{47, 91, 223, 255, 236, 115, 50, 255},
           "16-bit RGB PNG should keep the high byte and add opaque alpha");
    auto corrupt = encoded;
    corrupt[corrupt.size() - 13] ^= 1; // CRC immediately before IEND.
    t.write(corrupt);
    t.dimensions(3, 2);
    rejects([&] { loadImage(path); }, "PNG with bad IDAT checksum");
    corrupt = encoded;
    corrupt.pop_back();
    rejects([&] { decode(corrupt); }, "Incomplete PNG trailer");
}

Bytes jpeg(bool gray) {
    jpeg_compress_struct c{};
    jpeg_error_mgr error{};
    c.err = jpeg_std_error(&error);
    jpeg_create_compress(&c);
    unsigned char* buffer = nullptr;
    unsigned long size = 0;
    jpeg_mem_dest(&c, &buffer, &size);
    c.image_width = 8;
    c.image_height = 16;
    c.input_components = gray ? 1 : 3;
    c.in_color_space = gray ? JCS_GRAYSCALE : JCS_RGB;
    jpeg_set_defaults(&c);
    jpeg_set_quality(&c, 100, TRUE);
    for (int i = 0; i < c.num_components; ++i)
        c.comp_info[i].h_samp_factor = c.comp_info[i].v_samp_factor = 1;
    if (!gray)
        jpeg_simple_progression(&c);
    jpeg_start_compress(&c, TRUE);
    while (c.next_scanline < 16) {
        uint8_t data[24];
        for (int x = 0; x < 8; ++x) {
            if (gray)
                data[x] = c.next_scanline < 8 ? 41 : 184;
            else {
                data[x * 3] = c.next_scanline < 8 ? 211 : 9;
                data[x * 3 + 1] = 51;
                data[x * 3 + 2] = c.next_scanline < 8 ? 12 : 197;
            }
        }
        auto row = data;
        jpeg_write_scanlines(&c, &row, 1);
    }
    jpeg_finish_compress(&c);
    jpeg_destroy_compress(&c);
    Bytes result(buffer, buffer + size);
    std::free(buffer);
    return result;
}
void checkJPEG(const Temp& t) {
    for (bool gray : {true, false}) {
        auto encoded = jpeg(gray);
        t.write(encoded); // Magic bytes take precedence over file suffix.
        t.dimensions(8, 16);
        auto pixels = loadImage(t.file.native()).rgba;
        expect(pixels.size() == 8 * 16 * 4, "Wrong JPEG stride");
        for (size_t i = 0; i < pixels.size(); i += 4) {
            bool top = i < 8 * 8 * 4;
            int r = gray ? (top ? 41 : 184) : (top ? 211 : 9);
            int g = gray ? r : 51, b = gray ? r : (top ? 12 : 197);
            expect(std::abs(pixels[i] - r) <= 2 && std::abs(pixels[i + 1] - g) <= 2 &&
                       std::abs(pixels[i + 2] - b) <= 2 && pixels[i + 3] == 255,
                   "JPEG color, alpha or row inversion");
        }
        verifyBudget(encoded, pixels.size());
        encoded.resize(encoded.size() - 2);
        t.write(encoded);
        t.dimensions(8, 16);
        rejects([&] { loadImage(t.file.native()); }, "JPEG accepted a missing EOI");
    }
}

void put(Bytes& data, size_t at, uint32_t value) {
    for (int i = 0; i < 4; ++i)
        data.at(at + i) = uint8_t(value >> (8 * i));
}
Bytes bmp(int width, int height, unsigned bits, const Bytes& rows, unsigned offset = 54) {
    Bytes b(offset);
    b[0] = 'B';
    b[1] = 'M';
    put(b, 2, uint32_t(offset + rows.size()));
    put(b, 10, offset);
    put(b, 14, 40);
    put(b, 18, uint32_t(width));
    put(b, 22, uint32_t(height));
    b[26] = 1;
    b[28] = uint8_t(bits);
    b.insert(b.end(), rows.begin(), rows.end());
    return b;
}
void checkBMP(const Temp& t) {
    auto bottom = bmp(2, 2, 24, {255, 0, 0, 0, 255, 0, 1, 2, 0, 0, 255, 255, 255, 255, 3, 4});
    t.write(bottom);
    t.dimensions(2, 2);
    const Bytes expected{255, 0, 0, 255, 255, 255, 255, 255, 0, 0, 255, 255, 0, 255, 0, 255};
    expect(loadImage(t.file.native()).rgba == expected, "BMP BGR, padding or bottom-up row order");
    verifyBudget(bottom, expected.size());
    auto top = bmp(2, -2, 32, {0, 0, 255, 0, 255, 255, 255, 34, 255, 0, 0, 0, 0, 255, 0, 0});
    expect(decode(top).rgba == expected, "Top-down BGRX should be opaque");
    auto masked = bmp(1, 1, 32, {100, 60, 10, 127}, 70);
    put(masked, 14, 56);
    put(masked, 30, 3);
    for (size_t k = 0; k < 4; ++k)
        put(masked, 54 + 4 * k, 255u << (8 * k));
    expect(decode(masked).rgba == Bytes{100, 60, 10, 127}, "Explicit BMP alpha or RGBA masks");
    put(masked, 58, 255);
    rejects([&] { decode(masked); }, "Overlapping BMP masks");
    auto rgb565 = bmp(1, 1, 16, {0xe0, 0x07, 0, 0}, 66);
    put(rgb565, 30, 3);
    put(rgb565, 54, 0xf800);
    put(rgb565, 58, 0x07e0);
    put(rgb565, 62, 0x001f);
    expect(decode(rgb565).rgba == Bytes{0, 255, 0, 255}, "RGB565 green channel");
    for (auto bits : {1u, 4u, 8u}) {
        auto indexed = bmp(2, 1, bits, {uint8_t(1u << (8 - bits)), 0, 0, 0}, 62);
        put(indexed, 46, 2);
        put(indexed, 54, 0x00010203);
        put(indexed, 58, 0x00658843);
        expect(decode(indexed).rgba == Bytes{101, 136, 67, 255, 1, 2, 3, 255},
               "Indexed BMP palette or bit order");
        put(indexed, 46, 1);
        rejects([&] { decode(indexed); }, "BMP referenced missing palette entry");
    }
    for (auto [at, value] : {std::pair{10u, 53u},
                             {14u, 12u},
                             {18u, 0xffffffffu},
                             {22u, 0x80000000u},
                             {30u, 1u},
                             {34u, 15u},
                             {34u, 17u},
                             {10u, 0xffffffffu}}) {
        auto bad = bottom;
        put(bad, at, value);
        t.write(bad);
        noDimensions(t.file.native());
        rejects([&] { decode(bad); }, "Malformed BMP header");
    }
    bottom.pop_back();
    rejects([&] { decode(bottom); }, "Short final BMP row");
}

// A single textured triangle. Two independent material slots refer to one
// embedded image, testing the shared importer and its decoded-image cache.
void writeGLB(const Temp& t, const Bytes& texture, const char* mime) {
    const float vertex[]{0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 1};
    Bytes bin(sizeof(vertex));
    std::memcpy(bin.data(), vertex, sizeof(vertex));
    bin.insert(bin.end(), texture.begin(), texture.end());
    while (bin.size() % 4)
        bin.push_back(0);
    std::string json = R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"scene":0,"nodes":[{"mesh":0}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":0}]}],
        "materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}},"emissiveTexture":{"index":0}}],
        "textures":[{"source":0}],"images":[{"bufferView":2,"mimeType":")";
    json += mime;
    json += R"("}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3",
        "min":[0,0,0],"max":[1,1,0]},{"bufferView":1,"componentType":5126,"count":3,"type":"VEC2"}],
        "bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":24},
        {"buffer":0,"byteOffset":60,"byteLength":)";
    json += std::to_string(texture.size()) + R"(}],"buffers":[{"byteLength":)" + std::to_string(bin.size()) +
            "}]}";
    while (json.size() % 4)
        json.push_back(' ');
    Bytes glb(28 + json.size() + bin.size());
    put(glb, 0, 0x46546c67);
    put(glb, 4, 2);
    put(glb, 8, uint32_t(glb.size()));
    put(glb, 12, uint32_t(json.size()));
    put(glb, 16, 0x4e4f534a);
    std::memcpy(glb.data() + 20, json.data(), json.size());
    put(glb, 20 + json.size(), uint32_t(bin.size()));
    put(glb, 24 + json.size(), 0x004e4942);
    std::memcpy(glb.data() + 28 + json.size(), bin.data(), bin.size());
    publish(t.model, glb.data(), glb.size(), true);
}
void checkGLB(const Temp& t) {
    for (bool jpg : {true, false}) {
        const char* mime = jpg ? "image/jpeg" : "image/png";
        auto encoded = jpg ? jpeg(false) : encodePNG({1, 2, {255, 0, 127, 0, 0, 255, 12, 137}});
        auto expected = decode(encoded);
        writeGLB(t, encoded, mime);
        const auto model = loadModel(t.model.native());
        const auto& maps = model.meshes.at(0).material.maps;
        const auto& base = maps[Base].image;
        expect(base && base == maps[Emissive].image, "GLB failed to share identical image references");
        expect(base->width == expected.width && base->height == expected.height &&
                   base->rgba == expected.rgba,
               "GLB and memory decodes disagree");
        encoded.resize(encoded.size() - 2);
        writeGLB(t, encoded, mime);
        rejects([&] { loadModel(t.model.native()); }, "Truncated texture accepted in GLB");
    }
}
void checkInvalid(const Temp& t) {
    const auto path = t.file.native();
    for (auto bad :
         {std::string(), path + ".missing", path + '\0' + "ignored", t.dir.native(), std::string("\xff")})
        noDimensions(bad);
    for (const auto& bad : {Bytes{}, Bytes{1}, Bytes{0xff, 0xd8}, Bytes{'B', 'M'}, Bytes{'P', 'N', 'G'}}) {
        t.write(bad);
        noDimensions(path);
        rejects([&] { loadImage(path); }, "Short or unsupported source");
    }
    fs::resize_file(t.file, detail::maxImageBytes + 1); // Sparse length, no large test payload.
    noDimensions(path);
    rejects([&] { loadImage(path); }, "Input byte cap");
    fs::remove(t.file);
    expect(::mkfifo(t.file.c_str(), 0600) == 0, "Creating FIFO for metadata check");
    noDimensions(path);
    rejects([&] { loadImage(path); }, "Non-regular texture input");
}
} // namespace

int main() {
    try {
        Temp t;
        checkPNG(t);
        checkJPEG(t);
        checkBMP(t);
        checkGLB(t);
        checkInvalid(t);
        std::cout << "Linux image IO passed " << checks << " checks including embedded PNG and JPEG\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Linux image IO failed after " << checks << " checks. " << e.what() << '\n';
        return 1;
    }
}
