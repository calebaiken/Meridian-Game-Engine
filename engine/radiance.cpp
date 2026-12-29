#include "engine/radiance.hpp"
#include "engine/files.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string_view>

namespace meridian {
namespace {
constexpr int maxSide = 16384;
constexpr size_t maxPixels = 32u << 20;
constexpr size_t maxFile = 256u << 20;
constexpr size_t maxHeader = 64u << 10;
using RGBE = std::array<uint8_t, 4>;

void check(bool valid, const char* message) {
    if (!valid)
        throw std::runtime_error(message);
}
size_t pixelCount(int width, int height) {
    check(width > 0 && height > 0 && width <= maxSide && height <= maxSide,
          "Radiance HDR dimensions must be between 1 and 16384");
    const size_t count = size_t(width) * height;
    check(count <= maxPixels, "Radiance HDR exceeds the 32 megapixel import budget");
    return count;
}

// Keep one scanline and a small input block alongside the final image. A
// large, uncompressed HDR does not need a second file-sized allocation.
class Input {
    std::ifstream file;
    std::array<uint8_t, 32768> buffer;
    size_t left = 0, head = 0, end = 0, headerBytes = 0;

  public:
    explicit Input(const std::string& path) : file(localFile(path), std::ios::binary | std::ios::ate) {
        if (!file)
            throw std::runtime_error("Cannot open Radiance HDR file " + path);
        const std::streamoff bytes = file.tellg();
        check(bytes > 0 && uint64_t(bytes) <= maxFile, "Radiance HDR file is empty or exceeds 256 MiB");
        left = size_t(bytes);
        file.seekg(0);
    }
    size_t remaining() const { return left + end - head; }
    uint8_t next() {
        if (head == end) {
            check(left != 0, "Truncated Radiance HDR data");
            end = std::min(left, buffer.size());
            check(bool(file.read(reinterpret_cast<char*>(buffer.data()), std::streamsize(end))),
                  "Short read in Radiance HDR data");
            left -= end;
            head = 0;
        }
        return buffer[head++];
    }
    std::string line() {
        std::string text;
        for (;;) {
            check(++headerBytes <= maxHeader, "Radiance HDR header exceeds 64 KiB");
            const auto ch = next();
            if (ch == '\n')
                break;
            check(ch != 0, "Binary data in Radiance HDR header");
            text.push_back(char(ch));
        }
        if (!text.empty() && text.back() == '\r')
            text.pop_back();
        return text;
    }
};

std::string_view trim(std::string_view text) {
    const auto start = text.find_first_not_of(" \t");
    if (start == text.npos)
        return {};
    return text.substr(start, text.find_last_not_of(" \t") - start + 1);
}
std::string_view word(std::string_view& line) {
    line = trim(line);
    const auto token = line.substr(0, line.find_first_of(" \t"));
    line.remove_prefix(token.size());
    return token;
}
struct Axis {
    bool x, forward;
    int length;
    int coord(int i) const { return forward ? i : length - 1 - i; }
};
Axis readAxis(std::string_view& line) {
    auto tag = word(line);
    auto size = word(line);
    check(tag.size() == 2 && (tag[0] == '+' || tag[0] == '-') && (tag[1] == 'X' || tag[1] == 'Y') &&
              !size.empty(),
          "Invalid Radiance HDR scan order");
    int n = 0;
    const char* end = size.data() + size.size();
    const auto result = std::from_chars(size.data(), end, n);
    check(result.ec == std::errc{} && result.ptr == end && n > 0, "Invalid Radiance HDR dimension");
    const bool x = tag[1] == 'X';
    // The file's positive Y axis points up. The first output row is the top.
    return {x, x == (tag[0] == '+'), n};
}
std::array<Axis, 2> readHeader(Input& input) {
    const auto magic = input.line();
    check(magic == "#?RADIANCE" || magic == "#?RGBE", "Expected a Radiance HDR or RGBE header");
    bool format = false;
    for (;;) {
        const auto text = input.line();
        auto line = trim(text);
        if (line.empty())
            break;
        const auto equals = line.find('=');
        if (equals == line.npos || trim(line.substr(0, equals)) != "FORMAT")
            continue;
        check(!format, "Duplicate Radiance HDR format");
        check(trim(line.substr(equals + 1)) == "32-bit_rle_rgbe",
              "Unsupported Radiance HDR format. Export 32-bit_rle_rgbe.");
        format = true;
    }
    check(format, "Missing Radiance HDR format");
    const auto dimensions = input.line();
    std::string_view resolution = dimensions;
    Axis major = readAxis(resolution);
    Axis minor = readAxis(resolution);
    check(major.x != minor.x && trim(resolution).empty(), "Invalid Radiance HDR resolution line");
    return {major, minor};
}

RGBE readPixel(Input& input) {
    return {input.next(), input.next(), input.next(), input.next()};
}
void readScanline(Input& input, std::vector<RGBE>& row) {
    auto pixel = readPixel(input);
    const size_t length = row.size();
    if (length >= 8 && pixel[0] == 2 && pixel[1] == 2 && pixel[2] < 128) {
        check(size_t(pixel[2]) * 256 + pixel[3] == length, "Radiance HDR RLE scanline length mismatch");
        for (int channel = 0; channel < 4; ++channel) {
            size_t pos = 0;
            while (pos < length) {
                const unsigned code = input.next();
                const bool repeat = code > 128;
                const size_t count = repeat ? code - 128 : code;
                check(count > 0 && count <= length - pos, "Invalid Radiance HDR RLE packet length");
                const size_t stop = pos + count;
                if (repeat) {
                    const uint8_t value = input.next();
                    while (pos < stop)
                        row[pos++][channel] = value;
                } else {
                    while (pos < stop)
                        row[pos++][channel] = input.next();
                }
            }
        }
        return;
    }

    // Legacy interleaved pixels use successive repeat markers as the
    // little-endian base-256 digits of a count. A low zero can mean 256.
    size_t pos = 0;
    unsigned shift = 0;
    bool needsHighByte = false;
    for (;;) {
        if (pixel[0] == 1 && pixel[1] == 1 && pixel[2] == 1) {
            check(pos && shift < 16 && (!shift || pixel[3]), "Invalid legacy Radiance HDR repeat marker");
            const size_t count = size_t(pixel[3]) << shift;
            check(count <= length - pos, "Legacy Radiance HDR repeat crosses a scanline");
            needsHighByte = count == 0;
            std::fill_n(row.data() + pos, count, row[pos - 1]);
            pos += count;
            shift += 8;
        } else {
            check(!needsHighByte, "Incomplete legacy Radiance HDR repeat length");
            row[pos++] = pixel;
            shift = 0;
        }
        if (pos == length)
            return;
        pixel = readPixel(input);
    }
}

Vec3 linearRGB(const RGBE& pixel) {
    // Reconstruct the center of the quantization interval. Exponent zero is
    // reserved for black even when the other three bytes are nonzero.
    static const auto scales = [] {
        std::array<float, 256> values{};
        for (int e = 1; e < 256; ++e)
            values[e] = std::ldexp(1.f, e - 136);
        return values;
    }();
    const float step = scales[pixel[3]];
    return {(pixel[0] + .5f) * step, (pixel[1] + .5f) * step, (pixel[2] + .5f) * step};
}
} // namespace

RadianceImage loadRadiance(const std::string& path) {
    Input input(path);
    const auto [major, minor] = readHeader(input);
    RadianceImage image;
    image.width = major.x ? major.length : minor.length;
    image.height = major.x ? minor.length : major.length;
    const auto count = pixelCount(image.width, image.height);
    // Even an all-identical scanline needs a literal and enough repeat digits.
    const size_t minimum = minor.length == 1 ? 4 : minor.length <= 256 ? 8 : 12;
    check(input.remaining() >= size_t(major.length) * minimum, "Truncated Radiance HDR scanlines");
    image.pixels.resize(count);
    std::vector<RGBE> row(minor.length);
    const int step = (minor.x ? 1 : image.width) * (minor.forward ? 1 : -1);
    for (int i = 0; i < major.length; ++i) {
        readScanline(input, row);
        int dst = major.x ? major.coord(i) + image.width * minor.coord(0)
                          : minor.coord(0) + image.width * major.coord(i);
        for (const auto& pixel : row) {
            image.pixels[dst] = linearRGB(pixel);
            dst += step;
        }
    }
    check(input.remaining() == 0, "Unexpected trailing Radiance HDR data");
    return image;
}

std::array<Vec3, 9> diffuseSH(const RadianceImage& image) {
    check(image.pixels.size() == pixelCount(image.width, image.height),
          "Radiance HDR pixel count does not match its dimensions");
    // Integrate each piecewise-constant texel over its entire solid angle.
    // Only the first two Fourier harmonics of a row enter the nine SH terms.
    constexpr double pi = std::numbers::pi;
    const double dPhi = 2 * pi / image.width, dTheta = pi / image.height;
    const double first = image.width == 1 ? 0 : 2 * std::sin(dPhi / 2);
    const double second = image.width <= 2 ? 0 : std::sin(dPhi);
    std::vector<std::array<double, 4>> longitude(image.width);
    for (int x = 0; x < image.width; ++x) {
        const double phi = (x + .5) * dPhi - pi;
        const double s = std::sin(phi), c = std::cos(phi);
        longitude[x] = {first * s, first * c, second * 2 * s * c, second * (c * c - s * s)};
    }

    std::array<std::array<double, 3>, 9> sum{};
    for (int y = 0; y < image.height; ++y) {
        std::array<std::array<double, 5>, 3> row{};
        const auto* pixels = image.pixels.data() + size_t(y) * image.width;
        for (int x = 0; x < image.width; ++x) {
            const auto& weights = longitude[x];
            for (int k = 0; k < 3; ++k) {
                const double value = pixels[x][k];
                check(std::isfinite(value) && value >= 0,
                      "Radiance HDR requires nonnegative finite radiance");
                auto& m = row[k];
                m[0] += value;
                for (int i = 0; i < 4; ++i)
                    m[i + 1] += weights[i] * value;
            }
        }
        // Latitude integrals of 1, cos, cos^2, sin, sin*cos and sin^2
        // with the solid-angle factor sin(theta) included in every term.
        const double a = y * dTheta, b = (y + 1) * dTheta;
        const double ca = std::cos(a), cb = std::cos(b);
        const double sa = std::sin(a), sb = y + 1 == image.height ? 0 : std::sin(b);
        const double area = ca - cb;
        const double up = area * (ca + cb) * .5;
        const double up2 = area * (ca * ca + ca * cb + cb * cb) / 3;
        const double radial = (dTheta - std::cos(a + b) * std::sin(dTheta)) * .5;
        const double radialUp = (sb * sb * sb - sa * sa * sa) / 3;
        const double radial2 = area - up2;
        for (int k = 0; k < 3; ++k) {
            const auto [dc, s, c, s2, c2] = row[k];
            const double mean = dc * dPhi;
            sum[0][k] += mean * area;
            sum[1][k] += mean * up;
            sum[2][k] += c * radial;
            sum[3][k] += s * radial;
            sum[4][k] += s * radialUp;
            sum[5][k] += c * radialUp;
            sum[6][k] += 1.5 * radial2 * (mean + c2) - mean * area;
            sum[7][k] += .5 * radial2 * s2;
            sum[8][k] += .5 * radial2 * (mean - c2) - mean * up2;
        }
    }
    // Orthonormal real SH projection followed by the clamped-cosine / pi
    // convolution. The first three band gains are 1, 2/3 and 1/4.
    const double l0 = std::sqrt(1 / (4 * pi));
    const double l1 = std::sqrt(3 / (4 * pi)) * (2. / 3.);
    const double cross = std::sqrt(15 / (4 * pi)) * .25;
    const double zonal = std::sqrt(5 / (16 * pi)) * .25;
    const double scale[9] = {l0, l1, l1, l1, cross, cross, zonal, cross, .5 * cross};
    std::array<Vec3, 9> result{};
    for (size_t i = 0; i < result.size(); ++i)
        for (int k = 0; k < 3; ++k) {
            const double coefficient = scale[i] * sum[i][k];
            check(std::abs(coefficient) <= std::numeric_limits<float>::max(),
                  "Radiance HDR lighting exceeds the float coefficient range");
            result[i][k] = float(coefficient);
        }
    return result;
}
} // namespace meridian
