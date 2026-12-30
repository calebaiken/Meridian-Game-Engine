#include "engine/curve_detail.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace meridian {
namespace {
// Radius units. Covers the stored float grid, including the two different
// angle expressions used for cylinder caps and sides. Tested at every n.
constexpr double gridMargin = 2e-6;
constexpr double guard = 1 + 64 * std::numeric_limits<double>::epsilon();
constexpr double unbounded = std::numeric_limits<double>::infinity();

struct Axis {
    double x, y, z;
    Axis operator+(Axis b) const { return {x + b.x, y + b.y, z + b.z}; }
    Axis operator-(Axis b) const { return {x - b.x, y - b.y, z - b.z}; }
    Axis operator*(double k) const { return {x * k, y * k, z * k}; }
};
double dot(Axis a, Axis b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
double length(Axis a) {
    return std::sqrt(dot(a, a));
}
// Largest singular value of a matrix with two rows.
double gain(Axis x, Axis y) {
    const double xx = dot(x, x), yy = dot(y, y);
    return std::sqrt(.5 * (xx + yy + std::hypot(xx - yy, 2 * dot(x, y))));
}

struct Gap {
    double sphere, cylinder;
};
// Only a function of native mesh topology. Keep trigonometry out of per-pass work.
const auto& gaps() {
    static const auto table = [] {
        std::array<Gap, curveLevels.back() + 1> result{};
        for (int n = curveLevels.front(); n <= curveLevels.back(); ++n) {
            const int rows = (n + 1) / 2;
            const double a = std::numbers::pi / n, b = std::numbers::pi / (2 * rows);
            // The nearest face plane sits on the equator only with an odd row count.
            const double v = (rows % 2 ? 1. : std::cos(b)) * std::tan(a);
            result[n] = {1 - std::cos(b) / std::sqrt(1 + v * v), 1 - std::cos(a)};
        }
        return result;
    }();
    return table;
}

struct Bound {
    double scale, residual;
    double at(Shape shape, int n) const {
        const Gap gap = gaps()[n];
        return scale * (shape == Shape::Sphere ? gap.sphere : gap.cylinder) + residual;
    }
};

Bound project(Shape shape, const DirectX::XMFLOAT4X4& p, int width, int height) {
    const bool cylinder = shape == Shape::Cylinder;
    if ((!cylinder && shape != Shape::Sphere) || width <= 0 || height <= 0)
        throw std::invalid_argument("Curve detail requires a sphere or cylinder and a positive viewport");
    for (const auto& row : p.m)
        for (float value : row)
            if (!std::isfinite(value))
                throw std::invalid_argument("Curve projection must be finite");

    // Each clip coordinate is its center plus a linear form in unit-radius
    // local coordinates. A cylinder's Y coordinate is independent of its disk.
    const auto radial = [cylinder](Axis a) { return Axis{a.x, cylinder ? 0 : a.y, a.z}; };
    const auto extent = [&](Axis a) {
        return guard * ((1 + gridMargin) * length(radial(a)) + (cylinder ? std::abs(a.y) : 0.));
    };
    const Axis z{.5 * p._13, .5 * p._23, .5 * p._33}, w{.5 * p._14, .5 * p._24, .5 * p._34};
    const double cz = p._43, cw = p._44;
    const double nearRadius = extent(z), farRadius = extent(w - z), wRadius = extent(w);
    // Test the whole analytic shape, including float grid uncertainty.
    // A depth plane can erase the entire mesh while the smooth cap is visible.
    if (cz < -nearRadius || cw - cz < -farRadius || cw < -wRadius)
        return {0, 0};
    if (cz <= nearRadius || cw - cz <= farRadius || cw <= wRadius)
        return {0, unbounded};

    const Axis x = radial({.5 * p._11, .5 * p._21, .5 * p._31});
    const Axis y = radial({.5 * p._12, .5 * p._22, .5 * p._32});
    const Axis h = radial(w);
    const double sx = .5 * width, sy = .5 * height, hLength = length(h);
    const double projected = gain(x * sx, y * sy);
    const double minW = cw - wRadius;
    if (hLength == 0) {
        // Orthographic, or a perspective cylinder with a constant W on each disk.
        const double scale = guard * projected / minW;
        return {scale, gridMargin * scale};
    }

    // Cross-multiply the two perspective divides before bounding displacement.
    // The center terms matter off axis, particularly for a deep, narrow object.
    const Axis a = x * cw - h * p._41, b = y * cw - h * p._42;
    double numerator;
    if (cylinder) {
        // The matrix is affine in disk height. Its norm is convex, so the
        // maximum over the full cylinder is attained at one of the two ends.
        const Axis u = x * w.y - h * (.5 * p._21), v = y * w.y - h * (.5 * p._22);
        numerator = std::max(gain((a + u) * sx, (b + v) * sy), gain((a - u) * sx, (b - v) * sy));
    } else
        numerator = gain(a * sx, b * sy);

    const double smoothW = cw - guard * (hLength + (cylinder ? std::abs(w.y) : 0.));
    const double factor = guard / (minW * smoothW);
    // The grid displacement may be tangential as well as radial.
    return {factor * numerator, factor * gridMargin * (numerator + projected * hLength)};
}
} // namespace

CurveDetail curveDetail(Shape shape, const DirectX::XMFLOAT4X4& matrix, int width, int height,
                        float detailPixels) {
    if (!(detailPixels > 0) || !std::isfinite(detailPixels))
        throw std::invalid_argument("Curve pixel budget must be positive and finite");
    const Bound bound = project(shape, matrix, width, height);
    if (!std::isfinite(bound.residual))
        return {curveLevels.back(), false, false, true, unbounded};
    for (int n : curveLevels) {
        const double error = bound.at(shape, n);
        if (error <= detailPixels)
            return {n, true, false, false, error};
    }
    return {curveLevels.back(), false, true, false, bound.at(shape, curveLevels.back())};
}

double curveError(Shape shape, const DirectX::XMFLOAT4X4& matrix, int width, int height, int segments) {
    if (segments < curveLevels.front() || segments > curveLevels.back())
        throw std::invalid_argument("Curve segments must be between 6 and 128");
    return project(shape, matrix, width, height).at(shape, segments);
}
} // namespace meridian
