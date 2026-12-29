#include "engine/prefilter.hpp"
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using namespace meridian;
using Clock = std::chrono::steady_clock;
constexpr double pi = std::numbers::pi;
int checks = 0;
void expect(bool valid, const char* message) {
    if (!valid)
        throw std::runtime_error(message);
    ++checks;
}
template <class F> void reject(F operation, const char* message) {
    try {
        operation();
    } catch (const std::invalid_argument&) {
        ++checks;
        return;
    }
    throw std::runtime_error(message);
}
double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
double dot(Vec3 a, Vec3 b) {
    return double(a.x) * b.x + double(a.y) * b.y + double(a.z) * b.z;
}
void axes() {
    constexpr Vec3 axis[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    constexpr int right[] = {5, 4, 0, 0, 0, 1};
    constexpr int down[] = {3, 3, 4, 5, 3, 3};
    for (int i = 0; i < 6; ++i) {
        expect(dot(cubeDirection(i, .5f, .5f), axis[i]) == 1, "Incorrect cubemap face");
        expect(dot(cubeDirection(i, 1, .5f), axis[right[i]]) > .707, "Reversed cubemap column");
        expect(dot(cubeDirection(i, .5f, 1), axis[down[i]]) > .707, "Reversed cubemap row");
    }
    expect(dot(cubeDirection(0, 0, 0), cubeDirection(4, 1, 0)) > .999999, "Cube corner discontinuity");
    for (int m = 0; m < reflectionMipCount; ++m)
        expect(std::abs(reflectionLod(reflectionRoughness(m)) - m) < 1e-6f, "Roughness round trip");
    expect(reflectionLod(-1) == 0 && reflectionLod(2) == reflectionMipCount - 1, "LOD clamp");
    reject([] { cubeDirection(-1, .5f, .5f); }, "Negative cube face accepted");
    reject([] { cubeDirection(6, .5f, .5f); }, "Invalid cube face accepted");
    reject([] { cubeDirection(0, 1.01f, .5f); }, "Out-of-range U accepted");
    reject([] { cubeDirection(0, 0, std::numeric_limits<float>::quiet_NaN()); }, "NaN in V accepted");
    reject([] { prefilterGGX({}); }, "Empty image accepted");
    reject([] { prefilterGGX({1, 2, {{1, 1, 1}}}); }, "Inconsistent image size accepted");
    reject([] { prefilterGGX({1, 1, {{1, -1, 1}}}); }, "Negative light accepted");
    reject([] { prefilterGGX({1, 1, {{0, 1, std::numeric_limits<float>::infinity()}}}); },
           "Nonfinite light accepted");
}

// Independent equal-solid-angle midpoint integration in incident directions.
// The production table instead integrates a transformed half-vector domain.
std::array<double, 2> directDFG(double nv, double r) {
    constexpr int rows = 256, cols = 512;
    const double a2 = r * r * r * r;
    const double vx = std::sqrt(1 - nv * nv), kv = std::sqrt(a2 + (1 - a2) * nv * nv);
    std::array<double, 2> sum{};
    for (int y = 0; y < rows; ++y) {
        const double nl = (y + .5) / rows, lx = std::sqrt(1 - nl * nl);
        const double kl = std::sqrt(a2 + (1 - a2) * nl * nl);
        for (int x = 0; x < cols; ++x) {
            const double vl = nv * nl + vx * lx * std::cos(2 * pi * (x + .5) / cols);
            const double vh = std::sqrt((1 + vl) / 2), nh = (nv + nl) / (2 * vh);
            const double d = 1 + (a2 - 1) * nh * nh;
            const double weight = a2 * nl / (d * d * (nl * kv + nv * kl) * rows * cols);
            const double fc = std::pow(1 - vh, 5);
            sum[0] += weight * (1 - fc);
            sum[1] += weight * fc;
        }
    }
    return sum;
}
void reflectance() {
    const auto start = Clock::now();
    const auto& table = ggxDFG();
    std::cout << "DFG first evaluation " << elapsed(start) << " ms, " << sizeof(table) << " bytes\n";
    expect(&table == &ggxDFG(), "Reflectance LUT rebuilt");
    expect(
        std::all_of(table.begin(), table.end(),
                    [](auto pair) { return pair[0] >= 0 && pair[1] >= 0 && pair[0] + pair[1] <= 1.00001f; }),
        "Nonphysical DFG energy");
    for (int x : {3, 20, 45, 63}) {
        const double f = std::pow(1 - (x + .5) / dfgSize, 5);
        expect(std::abs(table[x][0] - (1 - f)) < 1e-5 && std::abs(table[x][1] - f) < 1e-5,
               "Smooth-limit Fresnel split");
    }
    double error = 0;
    constexpr int probes[][2] = {{8, 52}, {32, 36}, {50, 45}, {63, 63}, {28, 60}};
    for (auto [x, y] : probes) {
        auto reference = directDFG((x + .5) / dfgSize, (y + .5) / dfgSize);
        for (int k = 0; k < 2; ++k)
            error = std::max(error, std::abs(reference[k] - table[y * dfgSize + x][k]));
    }
    std::cout << "Maximum direct hemisphere DFG discrepancy " << error << '\n';
    expect(error < 1e-5, "DFG differs from direct hemisphere integration");
}

// An exact spherical triangle area, independent of the production primitive.
double pixelArea(int x, int y, int n) {
    const double u = 2. * x / n - 1, v = 2. * y / n - 1, h = 2. / n;
    auto triangle = [h](double a, double b, double step) {
        const double r2 = 1 + a * a + b * b;
        const double p = std::sqrt(r2), q = std::sqrt(r2 + 2 * a * step + h * h);
        const double r = std::sqrt(r2 + 2 * b * step + h * h);
        const double divisor =
            p * q * r + (r2 + a * step) * r + (r2 + b * step) * q + (r2 + (a + b) * step) * p;
        return 2 * std::atan2(h * h, divisor);
    };
    return triangle(u, v, h) + triangle(u + h, v + h, -h);
}
void compactLights() {
    constexpr int w = 2048, h = 1024;
    RadianceImage image{w, h, std::vector<Vec3>(w * h, {0, 2.25f, 0})};
    // Unit power split exactly across the +Z/+X boundary. A second unit
    // light occupies a single high-latitude texel near the longitude seam.
    const double step = pi / h;
    for (int y : {h / 2 - 1, h / 2})
        for (int x : {5 * w / 8 - 1, 5 * w / 8})
            image.pixels[y * w + x].x = float(.25 / (step * std::sin(step)));
    image.pixels[0].z = float(1 / (step * (1 - std::cos(step))));
    const auto start = Clock::now();
    const auto cube = prefilterGGX(image);
    std::cout << w << " x " << h << " bright-source bake " << elapsed(start) << " ms\n";
    double lastX = 1e30, lastZ = 1e30;
    size_t bytes = 0;
    for (int m = 0; m < reflectionMipCount; ++m) {
        const auto& level = cube[m];
        const int n = level.size;
        expect(n == (reflectionFaceSize >> m), "Unexpected cube mip size");
        double energyX = 0, energyZ = 0, peakX = 0, peakZ = 0, seamError = 0;
        int faceX = -1, faceZ = -1;
        bool valid = true;
        for (int f = 0; f < 6; ++f) {
            const auto& face = level.faces[f];
            expect(face.size() == size_t(n * n), "Incomplete cube face");
            bytes += face.size() * sizeof(Vec3);
            for (int y = 0; y < n; ++y) {
                for (int x = 0; x < n; ++x) {
                    const auto c = face[y * n + x];
                    valid &= c.x >= 0 && c.z >= 0 && std::abs(c.y - 2.25f) < 1e-6f;
                    const double area = pixelArea(x, y, n);
                    energyX += area * c.x;
                    energyZ += area * c.z;
                    if (c.x > peakX) {
                        peakX = c.x;
                        faceX = f;
                    }
                    if (c.z > peakZ) {
                        peakZ = c.z;
                        faceZ = f;
                    }
                }
                seamError = std::max(
                    seamError, std::abs(double(level.faces[0][y * n].x) - level.faces[4][y * n + n - 1].x));
            }
        }
        std::cout << "Mip " << m << " powers " << energyX << " / " << energyZ << ", peaks " << peakX << " / "
                  << peakZ << ", relative seam error " << seamError / peakX << '\n';
        expect(valid, "Uniform channel changed or light became negative");
        expect(std::abs(energyX - 1) < 1e-5 && std::abs(energyZ - 1) < 1e-5, "Lost bright-source power");
        expect((faceX == 0 || faceX == 4) && faceZ == 2, "Compact light on incorrect cube face");
        expect(peakX < lastX && peakZ < lastZ, "Roughness failed to broaden a light");
        expect(seamError < peakX * 1e-5, "Discontinuity at a symmetric cube edge");
        lastX = peakX;
        lastZ = peakZ;
    }
    std::cout << bytes << " RGB cube bytes\n";
    expect(bytes == 1572480, "Unexpected GGX cube memory");
}

void transformedLight() {
    // Green is the red field rotated by +90 degrees around Y. Blue is
    // red reflected across the equator. Neither axis aligns to the working
    // grid, and the asymmetric pattern exercises the polar image rotations.
    constexpr int width = 52, height = 27;
    RadianceImage image{width, height, std::vector<Vec3>(width * height)};
    auto source = [](int x, int y) -> float {
        if (x == 0 && y == 0)
            return 16000;
        if (x == 11 && y == 24)
            return 800;
        return float((x * y + 17 * x + 41 * y + 23) % 97) / 29;
    };
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            image.pixels[y * width + x] = {source(x, y), source((x + 3 * width / 4) % width, y),
                                           source(x, height - 1 - y)};
    const auto cube = prefilterGGX(image);
    constexpr int turned[] = {5, 4, 2, 3, 0, 1};
    constexpr int flipped[] = {0, 1, 3, 2, 4, 5};
    double worst = 0;
    for (const auto& mip : cube) {
        const int n = mip.size;
        for (int f = 0; f < 6; ++f)
            for (int y = 0; y < n; ++y)
                for (int x = 0; x < n; ++x) {
                    const int u = f == 2 ? y : f == 3 ? n - 1 - y : x;
                    const int v = f == 2 ? n - 1 - x : f == 3 ? x : y;
                    const double red = mip.faces[f][y * n + x].x;
                    const double green = mip.faces[turned[f]][v * n + u].y;
                    const double blue = mip.faces[flipped[f]][(n - 1 - y) * n + x].z;
                    const double error = std::max(std::abs(green - red), std::abs(blue - red));
                    worst = std::max(worst, error / std::max(1., red));
                }
    }
    std::cout << "Maximum scaled quarter-turn and equator error " << worst << '\n';
    expect(worst < 2e-6, "Rotated or equator-reflected panorama changed the filtered light");
}

void hemispheres() {
    RadianceImage image{4, 2, std::vector<Vec3>(8)};
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 4; ++x)
            image.pixels[y * 4 + x] = {float(x >= 2), float(y == 0), float(x == 1 || x == 2)};
    auto start = Clock::now();
    auto cube = prefilterGGX(image);
    std::cout << "4 x 2 hemisphere bake " << elapsed(start) << " ms\n";
    for (const auto& level : cube) {
        const int n = level.size;
        for (int k = 0; k < 3; ++k) {
            const auto& positive = level.faces[2 * k];
            const auto& negative = level.faces[2 * k + 1];
            const int center = n / 2 * n + n / 2;
            expect(positive[center][k] > .9f && negative[center][k] < .1f, "Hemisphere orientation");
            double error = 0;
            for (size_t i = 0; i < positive.size(); ++i)
                error = std::max(error, std::abs(double(positive[i][k]) + negative[i][k] - 1));
            expect(error < 1e-5, "Complementary hemispheres created or destroyed light");
        }
    }
}
} // namespace

int main() {
    try {
        axes();
        reflectance();
        compactLights();
        transformedLight();
        hemispheres();
        std::cout << checks << " GGX reflection checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "After " << checks << " GGX checks: " << e.what() << '\n';
        return 1;
    }
}
