#include "engine/files.hpp"
#include "engine/radiance.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numbers>
#include <string_view>
#include <utility>

using namespace meridian;
namespace {
using Bytes = std::vector<uint8_t>;
using Triple = std::array<double, 3>;
using SH = std::array<Vec3, 9>;
constexpr double pi = std::numbers::pi;
int passed = 0;

void expect(bool ok, std::string_view reason) {
    if (!ok)
        throw std::runtime_error(std::string(reason));
    ++passed;
}
void requireClose(double actual, double expected, double tolerance, const char* reason) {
    if (!(std::abs(actual - expected) <= tolerance)) {
        std::cerr << std::setprecision(12) << "  expected " << expected << ", got " << actual << '\n';
        throw std::runtime_error(reason);
    }
    ++passed;
}
template <class F> void reject(F operation, const char* reason) {
    try {
        operation();
    } catch (const std::runtime_error&) {
        ++passed;
        return;
    }
    throw std::runtime_error(reason);
}

// No third-party images or encoder. The byte strings below are the test oracle.
struct File {
    const fs::path folder =
        fs::temp_directory_path() / (L"meridian-qa-hdr-" + std::to_wstring(GetCurrentProcessId()));
    const fs::path file = folder / L"Δ pole.hdr";
    File() {
        if (!fs::create_directory(folder))
            throw std::runtime_error("Temporary HDR directory collision");
    }
    ~File() {
        std::error_code ec;
        fs::remove(file, ec);
        fs::remove(folder, ec);
    }
    std::string write(const std::string& dimensions, const Bytes& body) const {
        std::ofstream out(file, std::ios::binary);
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out << "#?RADIANCE\r\nFORMAT=32-bit_rle_rgbe\r\n\r\n" << dimensions << "\r\n";
        out.write(reinterpret_cast<const char*>(body.data()), std::streamsize(body.size()));
        out.close();
        return utf8(file.wstring());
    }
};

void scanOrder(const File& file) {
    struct Order {
        const char* header;
        int index[6];
    };
    // Each list names the canonical top-left pixel index stored at successive file positions.
    const Order orders[] = {{"-Y 2 +X 3", {0, 1, 2, 3, 4, 5}}, {"-Y 2 -X 3", {2, 1, 0, 5, 4, 3}},
                            {"+Y 2 +X 3", {3, 4, 5, 0, 1, 2}}, {"+Y 2 -X 3", {5, 4, 3, 2, 1, 0}},
                            {"+X 3 -Y 2", {0, 3, 1, 4, 2, 5}}, {"+X 3 +Y 2", {3, 0, 4, 1, 5, 2}},
                            {"-X 3 -Y 2", {2, 5, 1, 4, 0, 3}}, {"-X 3 +Y 2", {5, 2, 4, 1, 3, 0}}};
    for (const auto& order : orders) {
        Bytes body;
        for (int i : order.index)
            body.insert(body.end(), {uint8_t(128 + 16 * i), uint8_t(2 * i), uint8_t(250 - i), 136});
        const auto image = loadRadiance(file.write(order.header, body));
        expect(image.width == 3 && image.height == 2 && image.pixels.size() == 6, "Scan dimensions");
        for (int i = 0; i < 6; ++i) {
            const auto& p = image.pixels[i];
            requireClose(p.x, 128.5 + 16 * i, 0, "Red axis flip");
            requireClose(p.y, .5 + 2 * i, 0, "Green axis flip");
            requireClose(p.z, 250.5 - i, 0, "Blue axis flip");
        }
    }
}

void packets(const File& file) {
    Bytes rows;
    for (int r : {144, 160}) {
        rows.insert(rows.end(), {2, 2, 0, 8, 8});
        for (int j = 0; j < 8; ++j)
            rows.push_back(uint8_t(r + j));
        rows.insert(rows.end(), {130, 200, 6, 10, 11, 12, 13, 14, 15, 136, 27, 136, 128});
    }
    const auto image = loadRadiance(file.write("-X 2 +Y 8", rows));
    expect(image.width == 2 && image.height == 8, "Transposed modern scanlines");
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 2; ++x) {
            const auto& p = image.pixels.at(2 * y + x);
            requireClose(p.x, (167.5 - 16 * x - y) / 256, 0, "Modern literal");
            requireClose(p.y, (y >= 6 ? 200.5 : 15.5 - y) / 256, 0, "Modern mixed packets");
            requireClose(p.z, 27.5 / 256, 0, "Modern repeat");
        }
    Bytes block{2, 2, 0, 128, 128};
    for (int i = 0; i < 128; ++i)
        block.push_back(uint8_t(128 + i));
    block.insert(block.end(), {255, 20, 129, 25, 255, 40, 129, 45, 255, 136, 129, 136});
    const auto wide = loadRadiance(file.write("-Y 1 +X 128", block));
    requireClose(wide.pixels.at(127).x, 255.5, 0, "128-byte literal");
    requireClose(wide.pixels.at(126).y, 20.5, 0, "127-byte repeat");
    requireClose(wide.pixels.at(127).y, 25.5, 0, "Single-byte repeat");

    const Bytes legacy{192, 48, 8, 135, 1,   1,   1, 0, 1, 1, 1, 1, 250, 250,
                       250, 0,  4, 96,  173, 137, 1, 1, 1, 1, 1, 1, 1,   1};
    const auto old = loadRadiance(file.write("-Y 2 +X 258", legacy));
    requireClose(old.pixels.at(256).x, 96.25, 0, "Legacy count 256");
    const auto black = old.pixels.at(257);
    expect(black.x == 0 && black.y == 0 && black.z == 0, "Zero exponent must decode as black");
    requireClose(old.pixels.at(515).z, 347, 0, "Legacy count 257");
}

void malformed(const File& file) {
    auto bad = [&](const char* dimensions, const Bytes& body, const char* reason) {
        const auto path = file.write(dimensions, body);
        reject([&] { loadRadiance(path); }, reason);
    };
    const char* modern = "-Y 1 +X 8";
    bad(modern, {2, 2, 0, 7, 136, 155, 136, 50, 136, 30, 136, 129}, "Wrong encoded width");
    bad(modern, {2, 2, 0, 8, 136, 155, 136, 50, 136, 30, 136}, "Truncated modern repeat");
    bad(modern, {2, 2, 0, 8, 8, 200, 201, 202, 203, 204, 205, 206}, "Truncated modern literal");
    bad(modern, {2, 2, 0, 8, 132, 155, 133, 50, 136, 30, 136, 129}, "Modern repeat overrun");
    bad(modern, {2, 2, 0, 8, 9, 1, 2, 3, 4, 5, 6, 7, 8, 9, 136, 50, 136, 30, 136, 129},
        "Modern literal overrun");
    bad(modern, {2, 2, 0, 8, 0, 136, 155, 136, 50, 136, 30, 136, 129}, "Zero packet length");
    bad("-Y 1 +X 4", {1, 1, 1, 3, 196, 30, 15, 130}, "Legacy repeat without previous pixel");
    bad("-Y 1 +X 4", {196, 30, 15, 130, 1, 1, 1, 4}, "Legacy repeat overrun");
    bad("-Y 1 +X 4", {196, 30, 15, 130, 1, 1, 1, 2, 192, 64, 21}, "Truncated legacy pixel");
    bad("-Y 1 +X 258", {196, 30, 15, 130, 1, 1, 1, 1, 1, 1, 1, 2}, "Legacy high byte overrun");
    bad("-Y 1 +X 258", {196, 30, 15, 130, 1, 1, 1, 0, 178, 64, 33, 129}, "Lost high byte");
    bad("-Y 1 +X 1", {196, 30, 15, 130, 0}, "Trailing byte");
}

Triple evaluate(const SH& coefficients, Triple n) {
    const auto [x, y, z] = n;
    const double a = std::sqrt(3 / (4 * pi)), b = std::sqrt(15 / (4 * pi));
    const double basis[] = {1 / std::sqrt(4 * pi),
                            a * y,
                            a * z,
                            a * x,
                            b * x * y,
                            b * y * z,
                            std::sqrt(5 / (16 * pi)) * (3 * z * z - 1),
                            b * x * z,
                            b * (x * x - y * y) / 2};
    Triple value{};
    for (int i = 0; i < 9; ++i)
        for (int k = 0; k < 3; ++k)
            value[k] += basis[i] * coefficients[i][k];
    return value;
}

void normalization() {
    const Vec3 sky{.125f, 1.75f, 37.5f};
    for (const auto [w, h] : {std::pair{1, 1}, {2, 1}, {1, 5}, {13, 7}, {64, 32}}) {
        const auto c = diffuseSH({w, h, std::vector<Vec3>(size_t(w) * h, sky)});
        for (int k = 0; k < 3; ++k) {
            requireClose(c[0][k] / std::sqrt(4 * pi), sky[k], 1e-7 * sky[k], "Constant sky scale");
            for (int j = 1; j < 9; ++j)
                requireClose(c[j][k], 0, 1e-8, "Constant sky acquired directionality");
        }
    }
    // Exact hemisphere integrals apply even with the order-two projection.
    const Vec3 a{.25f, 16, 1}, b{7, 2, .5f};
    const RadianceImage hemispheres[] = {{2, 1, {b, a}}, {1, 2, {a, b}}, {4, 1, {b, a, a, b}}};
    for (int axis = 0; axis < 3; ++axis) {
        const auto c = diffuseSH(hemispheres[axis]);
        Triple n{};
        n[axis] = 1;
        const auto forward = evaluate(c, n);
        n[axis] = -1;
        const auto backward = evaluate(c, n);
        for (int k = 0; k < 3; ++k) {
            requireClose(forward[k], a[k], 2e-6, "Hemisphere forward");
            requireClose(backward[k], b[k], 2e-6, "Hemisphere reverse");
        }
    }
}

// Independent reference. Directly integrate the rotationally symmetric kernel
// of the degree-two Lambert projection over each texel with product Simpson
// weights. No row harmonics, analytic latitude integrals or coefficient fitting.
Triple integrate(const RadianceImage& image, Triple n, int divisions) {
    auto factor = [=](int i) { return i == 0 || i == divisions ? 1 : i % 2 ? 4 : 2; };
    Triple result{};
    const double dt = pi / (image.height * divisions), dp = 2 * pi / (image.width * divisions);
    for (int y = 0; y < image.height; ++y)
        for (int x = 0; x < image.width; ++x) {
            const auto& rgb = image.pixels[y * image.width + x];
            if (rgb.x == 0 && rgb.y == 0 && rgb.z == 0)
                continue;
            double weight = 0;
            for (int j = 0; j <= divisions; ++j) {
                const double theta = (y * divisions + j) * dt;
                const double s = std::sin(theta), c = std::cos(theta);
                for (int i = 0; i <= divisions; ++i) {
                    const double phi = (x * divisions + i) * dp - pi;
                    const double t = n[0] * s * std::sin(phi) + n[1] * c + n[2] * s * std::cos(phi);
                    weight += factor(i) * factor(j) * s * (1 + 2 * t + .625 * (3 * t * t - 1));
                }
            }
            for (int k = 0; k < 3; ++k)
                result[k] += rgb[k] * weight * dt * dp / (36 * pi);
        }
    return result;
}

double maxError = 0, maxRefinement = 0;
void compare(const RadianceImage& image, const SH& c, Triple normal) {
    const double length = std::hypot(normal[0], normal[1], normal[2]);
    for (double& v : normal)
        v /= length;
    const auto coarse = integrate(image, normal, 32), fine = integrate(image, normal, 64);
    const auto actual = evaluate(c, normal);
    for (int k = 0; k < 3; ++k) {
        const double ref = fine[k] + (fine[k] - coarse[k]) / 15;
        const double scale = std::max(1., std::abs(ref));
        maxRefinement = std::max(maxRefinement, std::abs(fine[k] - coarse[k]) / scale);
        maxError = std::max(maxError, std::abs(actual[k] - ref) / scale);
        requireClose(coarse[k], fine[k], 2e-6 * scale, "Quadrature did not converge");
        requireClose(actual[k], ref, 2e-6 * scale, "SH reconstruction disagrees with direct quadrature");
    }
}

void arbitrarySky() {
    RadianceImage image{7, 5};
    for (int i = 0; i < 35; ++i)
        image.pixels.push_back(
            {float((i * 11 + 7) % 31) / 13, float((i * i + 3) % 19) / 7, float((i * 29 + 1) % 23) * 2});
    const auto c = diffuseSH(image);
    const Triple normals[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1},  {0, 0, -1},
                              {1, 1, 0}, {1, 0, -1}, {0, 1, 1}, {2, -3, 5}, {-1, 7, -4}};
    for (auto n : normals)
        compare(image, c, n);
}

void glare(const File& file) {
    Bytes body(17 * 9 * 4, 0);
    const uint8_t light[] = {240, 57, 13, 146};
    std::copy_n(light, 4, body.begin() + (2 * 17 + 11) * 4);
    const auto image = loadRadiance(file.write("-Y 9 +X 17", body));
    const auto c = diffuseSH(image);
    const double theta = 2.5 * pi / 9, phi = 6 * pi / 17;
    const Triple n{std::sin(theta) * std::sin(phi), std::cos(theta), std::sin(theta) * std::cos(phi)};
    const Triple away{-n[0], -n[1], -n[2]};
    compare(image, c, n);
    compare(image, c, away);
    const auto front = evaluate(c, n), back = evaluate(c, away);
    for (int k = 0; k < 3; ++k) {
        requireClose(image.pixels.at(45)[k], (light[k] + .5) * 1024, 0, "HDR glare decoding");
        expect(front[k] > 10 * back[k] && back[k] > 0, "Directional glare reversed or lost");
    }
    std::cout << "  Red response toward glare " << front[0] << ", opposite " << back[0] << '\n';
}

void invalidLight() {
    reject([] { diffuseSH({2, 1, {{1, 1, 1}}}); }, "Missing texel accepted");
    for (float v : {-1.f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(),
                    std::numeric_limits<float>::max()})
        reject([=] { diffuseSH({1, 1, {{0, v, 0}}}); }, "Invalid light or coefficient overflow accepted");
}
} // namespace

int main() {
    int failures = 0;
    auto run = [&](const char* name, auto test) {
        try {
            test();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& e) {
            ++failures;
            std::cout << "FAIL " << name << " | " << e.what() << '\n';
        }
    };
    File file;
    run("Eight axis orders", [&] { scanOrder(file); });
    run("Modern and legacy packets", [&] { packets(file); });
    run("Truncated and overlong packets", [&] { malformed(file); });
    run("Constant sky and axis hemispheres", normalization);
    run("Arbitrary RGB sky", arbitrarySky);
    run("Directional HDR glare", [&] { glare(file); });
    run("Invalid light values", invalidLight);
    std::cout << "  Max scaled quadrature refinement " << maxRefinement << ", SH error " << maxError << '\n';
    std::cout << passed << " Radiance assertions passed, " << failures << " cases failed\n";
    return failures ? 1 : 0;
}
