#include "engine/assets.hpp"
#include "engine/curve_detail.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using namespace meridian;
using namespace DirectX;
using enum Shape;
constexpr double pi = std::numbers::pi, margin = 2e-6;
int checks;
double gridPeak;

void check(bool condition, const char* reason) {
    ++checks;
    if (!condition)
        throw std::runtime_error(reason);
}
void reject(auto&& fn) {
    try {
        fn();
    } catch (const std::invalid_argument&) {
        ++checks;
        return;
    }
    throw std::runtime_error("invalid input accepted");
}
XMFLOAT4X4 store(FXMMATRIX matrix) {
    XMFLOAT4X4 p;
    XMStoreFloat4x4(&p, matrix);
    return p;
}
XMFLOAT4X4 unit() {
    // At 2 x 2 pixels the projected radius is exactly one pixel.
    return {2, 0, 0, 0, 0, 2, 0, 0, 0, 0, .25f, 0, 0, 0, .5f, 1};
}

// Independently measure all meridian chords between adjacent latitude rings
// on the longitude bisector. This includes polar triangles and odd counts.
double planeGap(int n) {
    const int rows = (n + 1) / 2;
    const double c = std::cos(pi / n);
    double previousX = 0, previousY = 1, worst = 0;
    for (int i = 1; i <= rows; ++i) {
        const double x = c * std::sin(pi * i / rows), y = std::cos(pi * i / rows);
        const double d = std::abs(previousX * y - x * previousY) / std::hypot(previousX - x, previousY - y);
        worst = std::max(worst, 1 - d);
        previousX = x;
        previousY = y;
    }
    return worst;
}

void nativeGrid() {
    for (auto shape : {Sphere, Cylinder}) {
        double previous = 1;
        for (int n = 6; n <= 128; ++n) {
            const double expected = shape == Sphere ? planeGap(n) : 1 - std::cos(pi / n);
            const double error = curveError(shape, unit(), 2, 2, n);
            check(std::abs(error - expected - margin) < 1e-12, "wrong unit-radius chord gap");
            check(error < previous, "gap must decrease as segments increase");
            previous = error;
            const Mesh mesh = primitive(shape, n);
            const int rows = shape == Sphere ? (n + 1) / 2 : 1;
            const int vertexCount = shape == Sphere ? (n + 1) * (rows + 1) : 4 * n + 6;
            const int triangles = shape == Sphere ? 2 * n * (rows - 1) : 4 * n;
            check(mesh.vertices.size() == size_t(vertexCount) && mesh.indices.size() == size_t(3 * triangles),
                  "mesh topology changed");
            size_t index = 0;
            double peak = 0;
            auto point = [&](double x, double y, double z) {
                const auto actual = mesh.vertices.at(index++).position;
                const double drift = std::hypot(2. * actual.x - x, 2. * actual.y - y, 2. * actual.z - z);
                if (!std::isfinite(drift) || (shape == Cylinder && 2. * actual.y != y))
                    throw std::runtime_error("invalid native grid coordinate");
                peak = std::max(peak, drift);
            };
            auto ring = [&](double y, double r) {
                for (int j = 0; j <= n; ++j)
                    point(r * std::cos(2 * pi * j / n), y, r * std::sin(2 * pi * j / n));
            };
            if (shape == Sphere)
                for (int i = 0; i <= rows; ++i)
                    ring(std::cos(pi * i / rows), std::sin(pi * i / rows));
            else {
                ring(1, 1);
                ring(-1, 1);
                for (double y : {-1., 1.}) {
                    point(0, y, 0);
                    ring(y, 1);
                }
            }
            check(index == mesh.vertices.size() && peak < margin, "native float grid exceeded margin");
            gridPeak = std::max(gridPeak, peak);
        }
    }
}

void passes() {
    const auto sphere = XMMatrixScaling(.8f, .8f, .8f);
    const auto light = sphere * XMMatrixTranslation(0, 0, 2);
    const float radius = .6f * 12 * std::hypot(16.f / 9, 1.f);
    auto choose = [](const XMFLOAT4X4& p, int w, int h, int expected) {
        const CurveDetail choice = curveDetail(Sphere, p, w, h, 1);
        check(choice.guaranteed && !choice.saturated && !choice.clipped && choice.segments == expected,
              "unexpected pass level");
        check(choice.errorPixels == curveError(Sphere, p, w, h, expected) && choice.errorPixels <= 1,
              "pass error mismatch");
    };
    const auto camera = sphere * XMMatrixTranslation(0, 0, 10);
    choose(store(camera * XMMatrixOrthographicLH(12 * 16.f / 9, 12, .025f, 4000)), 1920, 1080, 20);
    choose(store(camera * XMMatrixOrthographicLH(2 * radius, 2 * radius, .02f, radius * 6)), 2048, 2048, 20);
    choose(store(light * XMMatrixPerspectiveFovLH(XM_PIDIV2, 1, .01f, 10)), 512, 512, 32);
    choose(store(light * XMMatrixPerspectiveFovLH(XM_PI / 6, 1, .01f, 10)), 512, 512, 64);

    for (auto shape : {Sphere, Cylinder}) {
        const auto saturation = curveDetail(shape, unit(), 10000, 10000, 1);
        check(saturation.segments == 128 && saturation.saturated && !saturation.guaranteed &&
                  !saturation.clipped && std::isfinite(saturation.errorPixels) && saturation.errorPixels > 1,
              "large object was incorrectly certified");
        for (int n : curveLevels) {
            const float edge = float(curveError(shape, unit(), 1000, 1000, n));
            const auto above = curveDetail(shape, unit(), 1000, 1000, std::nextafter(edge, edge * 2));
            const auto below = curveDetail(shape, unit(), 1000, 1000, std::nextafter(edge, 0.f));
            check(above.guaranteed && above.segments == n, "level skipped on the high side of a threshold");
            check(n == 128 ? below.saturated : below.guaranteed && below.segments > n,
                  "budget rounded up at level transition");
        }
    }
}

double clipCoord(Vec3 v, const XMFLOAT4X4& p, int column) {
    return v.x * double(p.m[0][column]) + v.y * double(p.m[1][column]) + v.z * double(p.m[2][column]) +
           p.m[3][column];
}
void offAxis() {
    const auto lens = XMMatrixPerspectiveFovLH(XM_PI / 3, 16.f / 9, .025f, 4000);
    for (auto shape : {Sphere, Cylinder}) {
        const bool ball = shape == Sphere;
        const float yaw = XMConvertToRadians(ball ? 46.474082f : 48.741807f);
        const auto turn = XMMatrixRotationRollPitchYaw(0, yaw, ball ? -XM_PI / 32 : 0);
        const auto scale = XMMatrixScaling(ball ? 1.f : 2.f, 1, ball ? 1.f : 2.f);
        const auto p = store(scale * turn * XMMatrixTranslation(8, 0, 10) * lens);
        const double r = ball ? .5 : 1, f = 1080 * std::sqrt(3.);
        const double tangent = (80 + r * std::sqrt(164 - r * r)) / (100 - r * r);
        double support = 0;
        const Mesh mesh = primitive(shape, 32);
        for (const auto& v : mesh.vertices)
            support = std::max(support, clipCoord(v.position, p, 0) / clipCoord(v.position, p, 3));
        const double observed = f * tangent - 1920 * support;
        const double bound = curveError(shape, p, 3840, 2160, 32);
        check(observed > 1.2 && observed <= bound && bound < 1.5, "off-axis silhouette was underestimated");
        check(curveDetail(shape, p, 3840, 2160, 1).segments == 40, "off-axis level selection");
        for (float factor : {0x1p-54f, 0x1p54f}) {
            auto scaled = p;
            for (auto& row : scaled.m)
                for (auto& value : row)
                    value *= factor;
            check(std::abs(curveError(shape, scaled, 3840, 2160, 32) - bound) < 1e-12,
                  "homogeneous scaling changed the projected error");
        }
    }
}

void depth() {
    auto clipped = [](Shape shape, const XMFLOAT4X4& p) {
        auto result = curveDetail(shape, p, 1920, 1080, 1);
        check(!result.guaranteed && !result.saturated && result.clipped && result.segments == 128 &&
                  std::isinf(result.errorPixels) && std::isinf(curveError(shape, p, 1920, 1080, 128)),
              "depth crossing needs an explicit warning");
    };
    // Aim one equatorial face along the camera axis. The analytic sphere
    // extends through the near plane, but every native vertex falls short.
    const float a = XM_PI / 128;
    auto axis = XMVectorSet(std::cos(a), std::sin(a), std::sin(a), 0);
    auto turn = XMMatrixLookToLH(XMVectorZero(), axis, XMVectorSet(0, 1, 0, 0));
    auto sphere = XMMatrixScaling(.02f, .02f, .02f) * turn * XMMatrixTranslation(0, 0, .015003f);
    auto nearCut = store(sphere * XMMatrixPerspectiveFovLH(XM_PI / 3, 16.f / 9, .025f, 4000));
    const Mesh mesh = primitive(Sphere, 128);
    check(std::all_of(mesh.vertices.begin(), mesh.vertices.end(),
                      [&](const Vertex& v) { return clipCoord(v.position, nearCut, 2) < 0; }),
          "near-plane sliver fixture no longer excludes the mesh");
    clipped(Sphere, nearCut);
    for (auto shape : {Sphere, Cylinder}) {
        clipped(shape, XMFLOAT4X4{});
        auto p = unit();
        p._43 = .1250001f; // Analytic surface inside by less than the grid uncertainty.
        clipped(shape, p);
        p._43 = .9f;
        clipped(shape, p);
        for (float z : {-1.f, 2.f}) {
            p._43 = z;
            auto result = curveDetail(shape, p, 1920, 1080, .1f);
            check(result.guaranteed && result.errorPixels == 0 && !result.clipped && result.segments == 6,
                  "fully hidden object raised detail");
        }
    }
}

void invalid() {
    for (float detail :
         {0.f, -1.f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()})
        reject([&] { (void)curveDetail(Sphere, unit(), 1, 1, detail); });
    for (int n : {5, 129})
        reject([&] { (void)curveError(Cylinder, unit(), 1, 1, n); });
    reject([] { (void)curveDetail(Box, unit(), 1, 1, 1); });
    reject([] { (void)curveDetail(Sphere, unit(), 0, 1, 1); });
    reject([] { (void)curveError(Sphere, unit(), 1, -1, 8); });
    auto p = unit();
    p._41 = std::numeric_limits<float>::infinity();
    reject([&] { (void)curveDetail(Cylinder, p, 1, 1, 1); });
}
} // namespace

int main() {
    try {
        nativeGrid();
        passes();
        offAxis();
        depth();
        invalid();
        std::cout << checks << " curve detail checks passed, peak normalized grid displacement " << gridPeak
                  << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Curve detail test failed. " << e.what() << '\n';
        return 1;
    }
}
