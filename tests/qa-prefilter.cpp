#include "engine/prefilter.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

using namespace meridian;
namespace {
using D3 = std::array<double, 3>;
constexpr double pi = std::numbers::pi;
int checks = 0;
void expect(bool ok, const char* reason) {
    if (!ok)
        throw std::runtime_error(reason);
    ++checks;
}
template <class F> void reject(F call, const char* reason) {
    try {
        call();
    } catch (const std::exception&) {
        ++checks;
        return;
    }
    throw std::runtime_error(reason);
}
double dot(const D3& a, const D3& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
D3 cross(const D3& a, const D3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
// Build six left-handed camera frames from look and up vectors. This also
// defines the expected image axes without calling the production face mapper.
constexpr D3 look[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
constexpr D3 up[] = {{0, 1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {0, 1, 0}, {0, 1, 0}};
D3 ray(int face, double u, double v) {
    const auto right = cross(up[face], look[face]);
    D3 d = look[face];
    for (int k = 0; k < 3; ++k)
        d[k] += (2 * u - 1) * right[k] + (1 - 2 * v) * up[face][k];
    const double length = std::sqrt(dot(d, d));
    for (double& x : d)
        x /= length;
    return d;
}
double area(int x, int y, int size) {
    auto corner = [size](int x, int y) {
        const double a = 2. * x / size - 1, b = 2. * y / size - 1;
        return std::atan2(a * b, std::sqrt(1 + a * a + b * b));
    };
    return corner(x + 1, y + 1) + corner(x, y) - corner(x + 1, y) - corner(x, y + 1);
}
void mapping() {
    for (int f = 0; f < 6; ++f)
        for (float u : {0.f, .125f, .5f, .875f, 1.f})
            for (float v : {0.f, .25f, .5f, 1.f}) {
                const auto expected = ray(f, u, v);
                const auto d = cubeDirection(f, u, v);
                for (int k = 0; k < 3; ++k)
                    expect(std::abs(d[k] - expected[k]) < 2e-6, "Face axis, corner or normalization");
            }
    expect(reflectionFaceSize == 128 && reflectionMipCount == 6, "Cube layout changed");
    for (int m = 0; m < 6; ++m) {
        expect(std::abs(reflectionRoughness(m) - m / 5.) < 1e-6, "Unexpected roughness schedule");
        expect(std::abs(reflectionLod(m / 5.f) - m) < 1e-6, "Wrong roughness to LOD");
    }
    expect(reflectionLod(-.5f) == 0 && reflectionLod(2.f) == 5, "Unclamped LOD");
}
void bounds() {
    for (int f : {-1, 6})
        reject([&] { cubeDirection(f, .5f, .5f); }, "Invalid cube face accepted");
    for (float bad :
         {-.01f, 1.01f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        reject([&] { cubeDirection(1, bad, .5f); }, "Invalid cube U accepted");
        reject([&] { cubeDirection(5, .5f, bad); }, "Invalid cube V accepted");
    }
    reject([] { prefilterGGX({}); }, "Empty image accepted");
    reject([] { prefilterGGX({2, 1, {{1, 1, 1}}}); }, "Short image accepted");
    reject([] { prefilterGGX({16385, 1, std::vector<Vec3>(16385)}); }, "Oversize row accepted");
    for (float bad : {-1.f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()})
        reject([&] { prefilterGGX({1, 1, {{1, bad, 2}}}); }, "Invalid environment value accepted");
}

// With V=N the reflected GGX lobe is zonal. After cancelling constants, a
// linear sky keeps its mean and its slope is multiplied by the first moment.
double kernel(double mu, double r) {
    const double a2 = r * r * r * r;
    const double q = 1 + a2 + (a2 - 1) * mu;
    return std::max(0., mu) / (q * q);
}
struct Moments {
    double integral, slope;
};
Moments moments(double r) {
    if (r == 0)
        return {0, 1};
    constexpr int steps = 8192;
    double total = 0, first = 0;
    for (int i = 0; i <= steps; ++i) {
        const double mu = double(i) / steps;
        const double w = (i == 0 || i == steps ? 1 : i % 2 ? 4 : 2) * kernel(mu, r);
        total += w;
        first += mu * w;
    }
    return {2 * pi * total / (3 * steps), first / total};
}
D3 skyDirection(int x, int y, int w, int h) {
    const double latitude = (.5 - (y + .5) / h) * pi;
    const double longitude = ((x + .5) / w - .5) * 2 * pi;
    return {std::cos(latitude) * std::sin(longitude), std::sin(latitude),
            std::cos(latitude) * std::cos(longitude)};
}
template <class F> void visit(const ReflectionMip& mip, int level, F callback) {
    const int size = 128 >> level;
    expect(mip.size == size, "Unexpected mip side length");
    for (int f = 0; f < 6; ++f) {
        expect(mip.faces[f].size() == size * size, "Wrong cube face pixel count");
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x) {
                const auto& rgb = mip.faces[f][y * size + x];
                if (!(rgb.x >= 0 && rgb.y >= 0 && rgb.z >= 0 && std::isfinite(rgb.x) &&
                      std::isfinite(rgb.y) && std::isfinite(rgb.z)))
                    throw std::runtime_error("Invalid radiance in reflection mip");
                callback(f, x, y, ray(f, (x + .5) / size, (y + .5) / size), rgb, area(x, y, size));
            }
    }
}
void dipoles() {
    constexpr int w = 256, h = 128;
    RadianceImage image{w, h};
    const D3 mean{2, 9, .5}, slope{1.5, 7, .375};
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const auto d = skyDirection(x, y, w, h);
            auto& p = image.pixels.emplace_back();
            for (int k = 0; k < 3; ++k)
                p[k] = float(mean[k] + slope[k] * d[k]);
        }
    const auto cube = prefilterGGX(image);
    double worst = 0, seam = 0, meanError = 0;
    for (int level = 0; level < 6; ++level) {
        const auto& mip = cube[level];
        const double gain = moments(level / 5.).slope;
        const int size = mip.size;
        std::array<std::vector<D3>, 6> residual;
        D3 integral{};
        double omega = 0;
        visit(mip, level, [&](int f, int, int, D3 n, Vec3 rgb, double weight) {
            omega += weight;
            auto& error = residual[f].emplace_back();
            for (int k = 0; k < 3; ++k) {
                integral[k] += weight * rgb[k];
                error[k] = (rgb[k] - mean[k]) / slope[k] - gain * n[k];
                worst = std::max(worst, std::abs(error[k]));
            }
        });
        expect(std::abs(omega - 4 * pi) < 1e-9, "Cube solid angle normalization");
        for (int k = 0; k < 3; ++k)
            meanError = std::max(meanError, std::abs(integral[k] / omega - mean[k]) / slope[k]);
        // Compare residuals at adjacent pixel centers across every shared edge.
        // This removes the true change in radiance caused by their angular gap.
        auto edge = [&](int face, const D3& point) {
            auto index = [size](double x) { return std::clamp(int((1 + x) * size / 2), 0, size - 1); };
            const int x = index(dot(cross(up[face], look[face]), point)), y = index(-dot(up[face], point));
            return residual[face].at(y * size + x);
        };
        for (int a = 0; a < 6; ++a)
            for (int b = a + 1; b < 6; ++b) {
                if (dot(look[a], look[b]) != 0)
                    continue;
                auto axis = cross(look[a], look[b]);
                for (int i = 0; i < size; ++i) {
                    D3 point{};
                    for (int k = 0; k < 3; ++k)
                        point[k] = look[a][k] + look[b][k] + axis[k] * ((2. * i + 1) / size - 1);
                    auto left = edge(a, point), right = edge(b, point);
                    for (int k = 0; k < 3; ++k)
                        seam = std::max(seam, std::abs(left[k] - right[k]));
                }
            }
    }
    std::cout << "  Maximum dipole error " << worst << ", edge mismatch " << seam << ", mean error "
              << meanError << '\n';
    expect(worst < .018, "Directional transfer exceeds 1.8 percent of the input slope");
    expect(seam < .025, "Edge discontinuity exceeds 2.5 percent of the input slope");
    expect(meanError < .005, "Weighted dipole mean drift");
}

void brightSource() {
    constexpr int w = 128, h = 64, sx = 79, sy = 28;
    constexpr double intensity = 4096;
    const auto source = skyDirection(sx, sy, w, h);
    const double input = intensity * (2 * pi / w) * (std::cos(pi * sy / h) - std::cos(pi * (sy + 1) / h));
    RadianceImage image{w, h};
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const auto d = skyDirection(x, y, w, h);
            image.pixels.push_back({x == sx && y == sy ? float(intensity) : 0.f, 27.5f,
                                    float(1024 * std::pow(std::max(0., d[2]), 32))});
        }
    const auto cube = prefilterGGX(image);
    double constantError = 0, maxEnergyError = 0, broadError = 0;
    double previousPeak = 1e9, previousMoment = 1;
    bool broadens = true;
    for (int level = 0; level < 6; ++level) {
        const double r = level / 5., normalization = moments(r).integral;
        double energy = 0, first = 0, peak = 0, l1 = 0;
        visit(cube[level], level, [&](int, int, int, D3 n, Vec3 rgb, double weight) {
            const double mu = dot(source, n);
            energy += weight * rgb.x;
            first += weight * rgb.x * mu;
            peak = std::max(peak, double(rgb.z));
            constantError = std::max(constantError, std::abs(rgb.y - 27.5));
            if (level >= 3)
                l1 += weight * std::abs(rgb.x - input * kernel(mu, r) / normalization);
        });
        expect(energy > 0, "Isolated source disappeared");
        std::cout << "  Mip " << level << " source energy ratio " << energy / input << ", mean cosine "
                  << first / energy << ", broad peak " << peak;
        if (level >= 3)
            std::cout << ", point approximation error " << l1 / input;
        std::cout << '\n';
        broadens &= first / energy <= previousMoment + .002 && peak < previousPeak;
        previousMoment = first / energy;
        previousPeak = peak;
        maxEnergyError = std::max(maxEnergyError, std::abs(energy / input - 1));
        broadError = std::max(broadError, l1 / input);
    }
    std::cout << "  Maximum constant error " << constantError << ", relative source energy error "
              << maxEnergyError << '\n';
    expect(constantError < .0001, "Uniform HDR channel changed");
    expect(maxEnergyError < 1e-5, "Solid angle conservation lost");
    expect(broadError < .02, "Broad lobe disagrees with compact light reference");
    expect(broadens && previousMoment < .72 && previousPeak < 100, "Roughness did not broaden both sources");
}

// Direct incoming-light integral for the split-sum table. Integrate in
// (N dot L, azimuth) instead of drawing a sequence of GGX microfacet normals.
std::array<double, 2> dfgReference(double v, double r, int steps) {
    const double a2 = std::pow(r, 4), vt = std::sqrt(1 - v * v);
    double A = 0, B = 0;
    for (int i = 0; i < steps; ++i) {
        const double l = (i + .5) / steps, lt = std::sqrt(1 - l * l);
        const double smith =
            2 * l * v / (l * std::sqrt(a2 + (1 - a2) * v * v) + v * std::sqrt(a2 + (1 - a2) * l * l));
        for (int j = 0; j < 2 * steps; ++j) {
            const double vl = v * l + vt * lt * std::cos((j + .5) * pi / steps);
            const double vh = std::sqrt((1 + vl) / 2), nh = (v + l) / (2 * vh);
            const double q = 1 + (a2 - 1) * nh * nh;
            const double density = a2 / (pi * q * q);
            const double w = density * smith / (4 * v), fc = std::pow(1 - vh, 5);
            A += w * (1 - fc);
            B += w * fc;
        }
    }
    const double area = pi / (steps * steps);
    return {A * area, B * area};
}
void splitSum() {
    const auto& lut = ggxDFG();
    expect(dfgSize == 64 && lut.size() == 4096, "DFG dimensions");
    for (auto [a, b] : lut)
        if (!(a >= 0 && b >= 0 && a + b <= 1.001f))
            throw std::runtime_error("DFG has invalid values or exceeds unit reflectance");
    double largest = 0, refinement = 0;
    for (int x : {5, 26, 58})
        for (int y : {32, 47, 63}) {
            const double v = (x + .5) / 64, r = (y + .5) / 64;
            const auto coarse = dfgReference(v, r, 192), reference = dfgReference(v, r, 384);
            for (int k = 0; k < 2; ++k) {
                refinement = std::max(refinement, std::abs(reference[k] - coarse[k]));
                largest = std::max(largest, std::abs(reference[k] - lut[64 * y + x][k]));
            }
        }
    std::cout << "  Maximum absolute DFG error " << largest << ", reference refinement " << refinement
              << '\n';
    expect(refinement < 1e-5, "DFG angular reference did not converge");
    expect(largest < .0001, "DFG disagrees with direct hemisphere integral");
    // In the mirror limit the integral approaches the two Schlick weights.
    for (int x : {15, 31, 60}) {
        const double fc = std::pow(1 - (x + .5) / 64, 5);
        expect(std::abs(lut[x][0] - (1 - fc)) < .002 && std::abs(lut[x][1] - fc) < .002, "DFG mirror limit");
    }
}
} // namespace

int main() {
    int failures = 0;
    auto run = [&](const char* label, auto test) {
        try {
            test();
            std::cout << "PASS " << label << '\n';
        } catch (const std::exception& e) {
            ++failures;
            std::cout << "FAIL " << label << " | " << e.what() << '\n';
        }
    };
    std::cout << std::setprecision(7);
    run("Face orientation and roughness mapping", mapping);
    run("Input bounds", bounds);
    run("Directional moments and twelve edges", dipoles);
    run("Bright source energy and broadening", brightSource);
    run("Split-sum BRDF table", splitSum);
    std::cout << checks << " GGX assertions passed, " << failures << " cases failed\n";
    return failures ? 1 : 0;
}
