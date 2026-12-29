#include "engine/radiance.hpp"
#include "engine/files.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>
#include <string_view>
#include <utility>

namespace {
using namespace meridian;
using Bytes = std::vector<uint8_t>;
using SH = std::array<Vec3, 9>;
constexpr double pi = std::numbers::pi;
int checks = 0;

void expect(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
    ++checks;
}
void close(double got, double expected, const char* message, double tolerance = 1e-6) {
    if (!(std::abs(got - expected) <= tolerance))
        throw std::runtime_error(std::string(message) + " expected " + std::to_string(expected) + " got " +
                                 std::to_string(got));
    ++checks;
}
template <typename F> void reject(F operation, std::string_view why) {
    try {
        operation();
    } catch (const std::runtime_error& error) {
        if (std::string_view(error.what()).find(why) == std::string_view::npos)
            throw;
        ++checks;
        return;
    }
    throw std::runtime_error("Missing rejection for " + std::string(why));
}
std::string header(const std::string& size) {
    return "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n" + size + "\n";
}
struct File {
    fs::path folder = fs::temp_directory_path() / (L"meridian-hdr-" + std::to_wstring(GetCurrentProcessId()));
    fs::path file = folder / L"light \u03B1.hdr";
    std::string path = utf8(file.wstring());
    File() {
        if (!fs::create_directory(folder))
            throw std::runtime_error("Cannot create private HDR fixture directory");
    }
    ~File() {
        std::error_code error;
        fs::remove(file, error);
        fs::remove(folder, error);
    }
    void write(const std::string& text, const Bytes& bytes = {}) const {
        std::ofstream out(file, std::ios::binary);
        out << text;
        if (!bytes.empty())
            out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        out.close();
        if (!out)
            throw std::runtime_error("Writing Radiance HDR fixture");
    }
    RadianceImage read(const std::string& dimensions, const Bytes& bytes) const {
        write(header(dimensions), bytes);
        return loadRadiance(path);
    }
    void bad(const std::string& text, const Bytes& bytes, std::string_view why) const {
        write(text, bytes);
        reject([&] { loadRadiance(path); }, why);
    }
};

void orientations(const File& file) {
    struct Layout {
        const char* dimensions;
        std::array<int, 6> order;
    };
    const Layout layouts[] = {{"-Y 2 +X 3", {0, 1, 2, 3, 4, 5}}, {"-Y 2 -X 3", {2, 1, 0, 5, 4, 3}},
                              {"+Y 2 +X 3", {3, 4, 5, 0, 1, 2}}, {"+Y 2 -X 3", {5, 4, 3, 2, 1, 0}},
                              {"+X 3 -Y 2", {0, 3, 1, 4, 2, 5}}, {"+X 3 +Y 2", {3, 0, 4, 1, 5, 2}},
                              {"-X 3 -Y 2", {2, 5, 1, 4, 0, 3}}, {"-X 3 +Y 2", {5, 2, 4, 1, 3, 0}}};
    for (const auto& layout : layouts) {
        Bytes data;
        for (int value : layout.order)
            data.insert(data.end(), {uint8_t(128 + value), 0, 0, 136});
        auto image = file.read(layout.dimensions, data);
        expect(image.width == 3 && image.height == 2 && image.pixels.size() == 6, "HDR orientation size");
        for (size_t i = 0; i < image.pixels.size(); ++i)
            close(image.pixels[i].x, 128.5 + i, "HDR scan orientation", 0);
    }
}
void decode(const File& file) {
    file.write("#?RGBE\r\n# Fixture\r\nEXPOSURE=2\r\nGAMMA=2.2\r\nCOLORCORR=1 2 1\r\n"
               "FORMAT = 32-bit_rle_rgbe\r\n\r\n-Y\t1   +X 4\r\n",
               {128, 64, 32, 129, 255, 0, 255, 0, 255, 0, 0, 255, 128, 0, 0, 1});
    const auto pixels = loadRadiance(file.path).pixels;
    close(pixels.at(0).x, 1.00390625, "RGBE red midpoint", 0);
    close(pixels[0].y, .50390625, "RGBE green midpoint", 0);
    close(pixels[0].z, .25390625, "RGBE blue midpoint", 0);
    expect(pixels[1].x == 0 && pixels[1].y == 0 && pixels[1].z == 0, "Exponent zero is black");
    close(pixels[2].x, std::ldexp(255.5, 119), "Maximum RGBE exponent", 0);
    close(pixels[3].x, std::ldexp(128.5, -135), "Minimum RGBE exponent", 0);

    auto old = file.read("-Y 1 +X 257", {128, 32, 16, 136, 1, 1, 1, 0, 1, 1, 1, 1});
    close(old.pixels.at(256).z, 16.5, "Legacy count with zero low byte");
    old = file.read("-Y 1 +X 262", {128, 32, 16, 136, 1, 1, 1, 3, 1, 1, 1, 1, 130, 70, 3, 136, 1, 1, 1, 1});
    close(old.pixels.at(259).x, 128.5, "Legacy chained counts");
    close(old.pixels.at(261).x, 130.5, "Legacy repeat reset");
    old = file.read("-Y 1 +X 8", {2, 2, 128, 136, 1, 1, 1, 7});
    close(old.pixels.back().z, 128.5, "High blue byte confused with planar RLE");

    Bytes scan = {2, 2, 0, 8, 3, 128, 129, 130, 133, 211, 136, 64, 8,
                  0, 1, 2, 3, 4, 5,   6,   7,   132, 129, 132, 130};
    auto transposed = file.read("+X 1 +Y 8", scan);
    close(transposed.pixels.at(0).x, 211.5 / 64, "Planar repeated red");
    close(transposed.pixels.at(5).x, 130.5 / 128, "Planar literal red");
    close(transposed.pixels.at(7).z, .5 / 128, "Planar bottom pixel");
    scan.insert(scan.end(), {128, 70, 1, 136, 1, 1, 1, 7});
    auto mixed = file.read("-Y 2 +X 8", scan);
    close(mixed.pixels.at(7).y, 64.5 / 64, "Planar shared exponent");
    close(mixed.pixels.at(15).y, 70.5, "Legacy row after planar row");

    Bytes boundary = {2, 2, 0, 128, 128};
    for (int i = 0; i < 128; ++i)
        boundary.push_back(uint8_t(i));
    for (uint8_t value : {64, 128, 136})
        boundary.insert(boundary.end(), {255, value, 129, value});
    auto wide = file.read("-Y 1 +X 128", boundary);
    close(wide.pixels.at(127).x, 127.5, "128-byte planar literal and 127-byte run");
    Bytes raw(8192 * 4, 128);
    raw.back() = 136;
    close(file.read("-Y 1 +X 8192", raw).pixels.back().x, 128.5, "Buffered input boundary");
}

void malformed(const File& file) {
    file.bad("", {}, "empty");
    file.bad("#?OTHER\n", {}, "header");
    file.bad("#?RADIANCE\n\n", {}, "Missing");
    file.bad("#?RADIANCE\nFORMAT=32-bit_rle_xyze\n\n", {}, "Unsupported");
    file.bad("#?RGBE\nFORMAT=32-bit_rle_rgbe\nFORMAT=32-bit_rle_rgbe\n\n", {}, "Duplicate");
    file.bad("#?RGBE\n#" + std::string(65536, 'a') + "\n", {}, "64 KiB");
    file.bad(header("-Y 1 +Y 1"), {}, "resolution");
    file.bad(header("Y 1 +X 1"), {}, "scan order");
    file.bad(header("-Y 2 +X 2 extra"), {}, "resolution");
    for (const char* token : {"-1", "0", "2px", "99999999999999999999", "16385"})
        file.bad(header(std::string("-Y 1 +X ") + token), {}, "dimension");
    file.bad(header("-Y 8192 +X 8192"), {}, "budget");
    file.bad(header("-Y 4096 +X 8192"), {2, 2, 32, 0}, "Truncated");
    file.bad(header("-Y 1 +X 1"), {128, 0, 0, 136, 0}, "trailing");
    file.bad(header("-Y 1 +X 1"), {1, 1, 1, 1}, "legacy");
    file.bad(header("-Y 1 +X 2"), {128, 0, 0, 136, 1, 1, 1, 3}, "crosses");
    file.bad(header("-Y 1 +X 2"), {128, 0, 0, 136, 1, 1, 1, 0, 128, 0, 0, 136}, "Incomplete");
    file.bad(header("-Y 1 +X 512"), {128, 0, 0, 136, 1, 1, 1, 0, 1, 1, 1, 0}, "marker");
    const auto planar = header("-Y 1 +X 8");
    file.bad(planar, {2, 2, 0, 7, 136, 1, 136, 1}, "mismatch");
    file.bad(planar, {2, 2, 0, 8, 0, 1, 136, 1}, "packet");
    file.bad(planar, {2, 2, 0, 8, 137, 1, 136, 1}, "packet");
    file.bad(planar, {2, 2, 0, 8, 9, 1, 136, 1}, "packet");
    file.bad(planar, {2, 2, 0, 8, 8, 1, 2, 3}, "Truncated");
    file.bad(planar, {2, 2, 0, 8, 136, 1, 136, 2, 136}, "Truncated");
}

// Evaluate with conventional real SH basis constants independently of the
// integration code. Keep negative sidelobes for comparison to the expansion.
double sample(const SH& sh, Vec3 n, int channel) {
    const double x = n.x, y = n.y, z = n.z;
    const double basis[] = {.282094791774,
                            .488602511903 * y,
                            .488602511903 * z,
                            .488602511903 * x,
                            1.092548430592 * x * y,
                            1.092548430592 * y * z,
                            .315391565253 * (3 * z * z - 1),
                            1.092548430592 * x * z,
                            .546274215296 * (x * x - y * y)};
    double value = 0;
    for (size_t i = 0; i < sh.size(); ++i)
        value += sh[i][channel] * basis[i];
    return value;
}
constexpr float d = .57735026919f;
constexpr Vec3 normals[] = {{1, 0, 0},  {-1, 0, 0}, {0, 1, 0},  {0, -1, 0}, {0, 0, 1},
                            {0, 0, -1}, {d, d, d},  {d, d, -d}, {-d, d, d}, {d, -d, d}};

void constants() {
    constexpr Vec3 color{.25f, 1.75f, 12};
    constexpr std::pair<int, int> sizes[] = {{1, 1}, {1, 17}, {33, 1}, {2, 2}, {7, 5}, {31, 15}};
    for (auto [w, h] : sizes) {
        const auto sh = diffuseSH({w, h, std::vector<Vec3>(w * h, color)});
        for (int k = 0; k < 3; ++k) {
            close(sh[0][k], color[k] * std::sqrt(4 * pi), "Uniform DC coefficient", 3e-6);
            for (size_t i = 1; i < sh.size(); ++i)
                close(sh[i][k], 0, "Uniform light created a directional term");
            for (auto normal : normals)
                close(sample(sh, normal, k), color[k], "Uniform lighting energy");
        }
    }
    auto black = diffuseSH({1, 1, {Vec3{}}});
    for (auto c : black)
        expect(c.x == 0 && c.y == 0 && c.z == 0, "Black map produced light");
}

void directions(const File& file) {
    // Each color is a hemisphere aligned with its matching Cartesian axis.
    // The normalized cosine integral of a unit hemisphere is (1 + n.axis)/2.
    Bytes pixels;
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 4; ++x)
            pixels.insert(pixels.end(), {uint8_t(x >= 2 ? 255 : 0), uint8_t(y == 0 ? 255 : 0),
                                         uint8_t(x == 1 || x == 2 ? 255 : 0), 129});
    const auto colored = diffuseSH(file.read("-Y 2 +X 4", pixels));
    for (auto n : normals)
        for (int k = 0; k < 3; ++k)
            close(sample(colored, n, k), 1 + (255. / 256.) * n[k], "Colored hemisphere axis");

    // Over the positive octant the moments of 1, x and xy are respectively
    // pi/2, pi/4 and 1/3. Reflections change the signs of the odd factors.
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 4; ++x) {
            RadianceImage octant{4, 2, std::vector<Vec3>(8)};
            octant.pixels[4 * y + x].x = 1;
            const auto sh = diffuseSH(octant);
            for (auto n : normals) {
                const double a = x >= 2 ? n.x : -n.x;
                const double b = y == 0 ? n.y : -n.y;
                const double c = x == 1 || x == 2 ? n.z : -n.z;
                const double expected = (1 + a + b + c) / 8 + 5 * (a * b + b * c + a * c) / (16 * pi);
                close(sample(sh, n, 0), expected, "Octant cross terms");
            }
        }
    // The top third in latitude occupies one quarter of the sphere. The
    // l=0,1,2 projection of this polar cap has a closed form in n.y.
    RadianceImage cap{1, 3, {{0, 1, 0}, {}, {}}};
    const auto sh = diffuseSH(cap);
    for (auto n : normals) {
        const double y = n.y;
        close(sample(sh, n, 1), .25 + .375 * y + (15. / 256.) * (3 * y * y - 1),
              "Polar cap solid angle and quadratic terms");
    }
}
void invalidMaps() {
    reject([] { diffuseSH({}); }, "dimension");
    reject([] { diffuseSH({-1, 1, {}}); }, "dimension");
    reject([] { diffuseSH({1, 16385, {}}); }, "dimension");
    reject([] { diffuseSH({8192, 4097, {}}); }, "budget");
    reject([] { diffuseSH({1, 1, {}}); }, "pixel count");
    reject([] { diffuseSH({1, 1, {{}, {}}}); }, "pixel count");
    using F = std::numeric_limits<float>;
    for (auto value : {-1.f, F::quiet_NaN(), F::infinity()})
        reject([&] { diffuseSH({1, 1, {{1, 1, value}}}); }, "finite");
    reject([] { diffuseSH({1, 1, {{F::max(), 0, 0}}}); }, "coefficient");
}
} // namespace

int main() {
    try {
        File file;
        orientations(file);
        decode(file);
        malformed(file);
        constants();
        directions(file);
        invalidMaps();
        std::cout << checks << " Radiance HDR and diffuse lighting checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "After " << checks << " Radiance HDR checks: " << e.what() << '\n';
        return 1;
    }
}
