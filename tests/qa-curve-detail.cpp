// CPU geometric witnesses for the pixel error claimed by curveDetail.
// The reference uses primitive's indexed triangles, not an idealized polygon
// generator. No device, shader rounding, lateral clipping or raster sampling.
#include "engine/assets.hpp"
#include "engine/curve_detail.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
using namespace meridian;
using M = DirectX::XMFLOAT4X4;
constexpr double pi = std::numbers::pi;
constexpr std::array levels{6, 8, 12, 16, 20, 24, 32, 40, 48, 64, 96, 128};
int checks = 0, failures = 0, meshes = 0, directions = 0;
std::uint64_t pairs = 0;
double largestFraction = 0;
Shape shape{};
int count = 0;
std::string_view pass;
void expect(bool ok, std::string_view what, double measured = 0, double expected = 0) {
    ++checks;
    if (!ok && ++failures <= 12)
        std::cerr << pass << ' ' << (shape == Shape::Sphere ? "sphere" : "cylinder") << " n=" << count
                  << " failed " << what << " measured " << std::setprecision(15) << measured << " expected "
                  << expected << '\n';
}
template <class F> void rejects(F f, std::string_view what) {
    try {
        f();
        expect(false, what);
    } catch (const std::invalid_argument&) {
        expect(true, what);
    }
}
struct V {
    double x, y, z;
};
V operator+(V a, V b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
V operator-(V a, V b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
V operator*(V a, double f) {
    return {a.x * f, a.y * f, a.z * f};
}
double dot(V a, V b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
double norm(V a) {
    return std::sqrt(dot(a, a));
}
V rotate(V v, double angle) {
    const V a = V{1, 2, 3} * (1 / std::sqrt(14.));
    const V cross{a.y * v.z - a.z * v.y, a.z * v.x - a.x * v.z, a.x * v.y - a.y * v.x};
    return v * std::cos(angle) + cross * std::sin(angle) + a * ((1 - std::cos(angle)) * dot(a, v));
}
struct View {
    std::string_view name;
    M m;
    int width, height;
};
// D3D row-vector matrices. Build these independently of the renderer.
// The lens is the vertical span in orthographic mode or tan(FOV / 2).
View view(std::string_view name, int w, int h, V size, V center, double angle, bool ortho, double lens,
          double nearZ = .025, double farZ = 4000) {
    M m{};
    const V rows[]{rotate({size.x, 0, 0}, angle), rotate({0, size.y, 0}, angle),
                   rotate({0, 0, size.z}, angle), center};
    const double yScale = (ortho ? 2. : 1.) / lens;
    const double zScale = (ortho ? 1. : farZ) / (farZ - nearZ);
    for (int i = 0; i < 4; ++i) {
        m.m[i][0] = float(rows[i].x * yScale * h / w);
        m.m[i][1] = float(rows[i].y * yScale);
        m.m[i][2] = float((rows[i].z - (i == 3 ? nearZ : 0.)) * zScale);
        m.m[i][3] = float(ortho ? (i == 3 ? 1. : 0.) : rows[i].z);
    }
    return {name, m, w, h};
}
View polar() {
    M m{};
    m._11 = m._32 = m._44 = 1;
    m._23 = -.125f;
    m._43 = .5f;
    return {"polar orthographic", m, 1024, 1024};
}
struct Point {
    double x, y;
};
struct Projector {
    V x, y, w;
    double w0;
    explicit Projector(const View& v) {
        const auto& m = v.m;
        w = {m._14, m._24, m._34};
        w0 = m._44;
        // Measure relative to the projected center. A screen translation
        // cancels from both the paired distances and the support gap.
        x = (V{m._11, m._21, m._31} - w * (m._41 / w0)) * (.5 * v.width);
        y = (V{m._12, m._22, m._32} - w * (m._42 / w0)) * (-.5 * v.height);
        if (!(w0 > support(w)))
            throw std::logic_error("A geometric witness crosses the eye plane");
    }
    Point pixel(V p) const {
        const double d = w0 + dot(p, w);
        return {dot(p, x) / d, dot(p, y) / d};
    }
    static double support(V n) {
        return .5 * (shape == Shape::Sphere ? norm(n) : std::hypot(n.x, n.z) + std::abs(n.y));
    }
    // Maximize (a.p)/(w0+w.p) over the continuous primitive. A proposed
    // bound t holds iff support(a - t*w) <= t*w0. This scalar bisection
    // involves neither the mesh detail ladder nor a sagitta approximation.
    double silhouette(Point direction) const {
        const V a = x * direction.x + y * direction.y;
        double lo = 0, hi = support(a) / (w0 - support(w));
        for (int i = 0; i < 60; ++i) {
            const double mid = (lo + hi) * .5;
            if (support(a - w * mid) > mid * w0)
                lo = mid;
            else
                hi = mid;
        }
        return (lo + hi) * .5;
    }
};

struct Pair {
    V triangle, analytic;
};
struct Surface {
    std::vector<V> vertices;
    std::vector<Pair> probes;
    explicit Surface(const Mesh& m) {
        ++meshes;
        const int triangles = shape == Shape::Sphere ? 2 * count * ((count + 1) / 2 - 1) : 4 * count;
        expect(m.indices.size() == std::size_t(3 * triangles), "triangle count", double(m.indices.size() / 3),
               triangles);
        std::vector<bool> referenced(m.vertices.size());
        auto vertex = [&](std::size_t i) {
            const auto index = m.indices.at(i);
            const auto p = m.vertices.at(index).position;
            const V v{p.x, p.y, p.z};
            if (!referenced[index]) {
                referenced[index] = true;
                vertices.push_back(v);
            }
            return v;
        };
        constexpr double weights[][3]{
            {.5, .5, 0}, {.5, 0, .5}, {0, .5, .5}, {1. / 3, 1. / 3, 1. / 3}, {.125, .625, .25}};
        probes.reserve(std::size_t(triangles) * 5);
        for (std::size_t i = 0; i < m.indices.size(); i += 3) {
            const V a = vertex(i), b = vertex(i + 1), c = vertex(i + 2);
            const bool cap = shape == Shape::Cylinder && a.y == b.y && b.y == c.y;
            auto rim = [](V p) { return p.x != 0 || p.z != 0; };
            for (const auto& k : weights) {
                const auto p = a * k[0] + b * k[1] + c * k[2];
                V q{};
                if (shape == Shape::Sphere) {
                    q = p * (.5 / norm(p));
                } else {
                    const double r = cap ? .5 * (k[0] * rim(a) + k[1] * rim(b) + k[2] * rim(c)) : .5;
                    const double d = std::hypot(p.x, p.z);
                    q = d > 0 ? V{r * p.x / d, p.y, r * p.z / d} : V{0, p.y, 0};
                }
                if (!std::isfinite(norm(q - p)))
                    throw std::logic_error("Invalid radial projection");
                probes.push_back({p, q});
            }
        }
    }
};

void measure(const Surface& s, const View& v, bool polarView) {
    pass = v.name;
    const Projector p(v);
    const double bound = curveError(shape, v.m, v.width, v.height, count);
    expect(bound > 0 && std::isfinite(bound), "positive finite error on an interior surface", bound);
    double worst = 0;
    for (const auto& pair : s.probes) {
        const auto a = p.pixel(pair.triangle), b = p.pixel(pair.analytic);
        const double dx = a.x - b.x, dy = a.y - b.y;
        worst = std::max(worst, dx * dx + dy * dy);
    }
    worst = std::sqrt(worst);
    pairs += s.probes.size();
    std::vector<Point> projected;
    projected.reserve(s.vertices.size());
    for (auto a : s.vertices)
        projected.push_back(p.pixel(a));
    // For positive homogeneous weights the projected triangle is the
    // convex hull of its three projected vertices. Only indexed vertices
    // may contribute to support, including at UV seams and the poles.
    double gap = 0;
    for (int k = 0; k < 32; ++k) {
        const double angle = pi / count + 2 * pi * k / 32.;
        const Point dir{std::cos(angle), std::sin(angle)};
        double mesh = -std::numeric_limits<double>::infinity();
        for (auto a : projected)
            mesh = std::max(mesh, a.x * dir.x + a.y * dir.y);
        const double exact = p.silhouette(dir);
        ++directions;
        gap = std::max(gap, std::abs(exact - mesh));
        if (polarView && k == 0) {
            // Looking down the Y axis, an odd number of sphere bands
            // omits the equator. At n=6 this costs 25% of the radius.
            const int bands = (count + 1) / 2;
            const double ring = shape == Shape::Sphere && bands % 2 ? std::cos(pi / (2 * bands)) : 1.;
            const double radius = .25 * v.width;
            const double expected = radius * (1 - ring * std::cos(pi / count));
            expect(std::abs(exact - radius) < 1e-9, "analytic polar radius", exact, radius);
            expect(std::abs((exact - mesh) - expected) < radius * 6e-7, "polar support from actual rings",
                   exact - mesh, expected);
        }
    }
    // Allow only roundoff in this double-precision measurement. The mesh
    // itself was generated in float and its errors count against the bound.
    const double slack = 1e-9 * std::max(1., bound);
    expect(worst <= bound + slack, "projected triangle to analytic surface", worst, bound);
    expect(gap <= bound + slack, "directional silhouette witness", gap, bound);
    if (bound > 0)
        largestFraction = std::max(largestFraction, std::max(worst, gap) / bound);
}

void thresholds(const View& v) {
    pass = v.name;
    std::array<double, levels.size()> errors{};
    for (std::size_t i = 0; i < levels.size(); ++i) {
        count = levels[i];
        errors[i] = curveError(shape, v.m, v.width, v.height, count);
        expect(errors[i] > 0 && std::isfinite(errors[i]) && (!i || errors[i] < errors[i - 1]),
               "decreasing ladder", errors[i], i ? errors[i - 1] : 0);
    }
    const auto verify = [&](float target) {
        const auto found = std::find_if(errors.begin(), errors.end(), [&](double e) { return e <= target; });
        const bool fits = found != errors.end();
        const std::size_t i = fits ? std::size_t(found - errors.begin()) : errors.size() - 1;
        count = levels[i];
        const auto d = curveDetail(shape, v.m, v.width, v.height, target);
        expect(d.segments == count, "first sufficient level or cap", d.segments, count);
        expect(d.guaranteed == fits && d.saturated != fits && !d.clipped, "finite budget classification",
               d.errorPixels, target);
        expect(d.errorPixels == errors[i], "reported pass error", d.errorPixels, errors[i]);
    };
    for (double e : errors) {
        const float f = float(e);
        verify(std::nextafter(f, 0.f));
        verify(f);
        verify(std::nextafter(f, std::numeric_limits<float>::infinity()));
    }
    for (float budget : {.025f, .25f, .5f, 1.f, 4.f, 16.f})
        verify(budget);
}

void geometry() {
    const View top = polar();
    const V unit{1, 1, 1};
    const View camera = view("wide camera", 2560, 1080, unit, {0, 0, 6}, 0, false, .625);
    const View sun = view("sun shadow", 1024, 1024, {4, .125, 2}, {0, 0, 12}, 1.125, true, 10, .02, 80);
    const View spot = view("spot shadow", 192, 192, {.05, 2, .5}, {.75, .125, 2}, .625, false, .4, .01, 10);
    const View cube = view("point shadow", 512, 512, unit, {-.375, .75, 2}, -.8, false, 1, .012, 12);
    auto highSun = sun;
    highSun.name = "large sun shadow";
    highSun.width = highSun.height = 4096;
    const std::array passes{
        camera,
        sun,
        highSun,
        spot,
        cube,
        view("rotated thin sheet", 1536, 1024, {18, .0001, 4.125}, {2.4, -.3, 28}, .875, true, 22),
        view("tall spindle", 900, 1600, {.001, 12, .003}, {1, -3, 12}, 1.27, false, .8),
        view("off axis needle", 3840, 2160, {.0004, .5, 4}, {25, 2, 2.125}, 0, false, .7),
        view("near camera", 1280, 720, unit, {0, 0, .53125}, 0, false, 1),
        view("oblique ellipse", 1000, 1500, {5, .25, 3}, {1.75, 1, 6}, -.43, false, .55),
        view("distant fleck", 800, 600, {.004, .003, .002}, {0, 0, 500}, .35, false, .7),
        view("large translation", 1600, 900, {3, 1, 2}, {100000, -99999, 10}, .85, true, 4)};
    thresholds(top);
    for (const auto& v : passes)
        thresholds(v);
    for (count = 6; count <= 128; ++count) {
        pass = "primitive";
        const Surface s(primitive(shape, count));
        measure(s, top, true);
        if (std::find(levels.begin(), levels.end(), count) != levels.end() || count == 7 || count == 13 ||
            count == 63 || count == 127) {
            for (const auto& v : passes)
                measure(s, v, false);
        }
    }
    pass = "combined passes";
    const auto select = [](const View& v) { return curveDetail(shape, v.m, v.width, v.height, 1.f); };
    count = 32;
    const auto fixed = [&](const View& v) { return curveError(shape, v.m, v.width, v.height, count); };
    expect(fixed(highSun) == 4 * fixed(sun), "shadow texels scale with map edge", fixed(highSun),
           4 * fixed(sun));
    // Coverage in the camera may be tiny while the same object fills a
    // light's map. Test selection for the same local geometry in both.
    const auto distant = view("far camera", 1600, 900, unit, {0, 0, 100}, 0, false, 1);
    const auto close = view("close shadow", 1024, 1024, unit, {0, 0, 1}, 0, true, 1);
    const auto mainDetail = select(distant), lightDetail = select(close);
    expect(mainDetail.guaranteed && lightDetail.guaranteed && lightDetail.segments > mainDetail.segments,
           "independent shadow pass needs a finer level", lightDetail.segments, mainDetail.segments);
    const int chosen = std::max(mainDetail.segments, lightDetail.segments);
    for (const auto& v : {distant, close})
        expect(curveError(shape, v.m, v.width, v.height, chosen) <= 1, "combined choice covers both passes");
}

enum class Outcome { Interior, Clipped, Empty };
void depth() {
    using enum Outcome;
    const auto verify = [](std::string_view name, const M& m, Outcome expected) {
        pass = name;
        const auto d = curveDetail(shape, m, 800, 600, .5f);
        if (expected == Clipped) {
            expect(!d.guaranteed && !d.saturated && d.clipped && d.segments == 128 &&
                       std::isinf(d.errorPixels) && d.errorPixels > 0,
                   "clip fallback", d.errorPixels);
        } else if (expected == Empty) {
            expect(d.guaranteed && !d.saturated && !d.clipped && d.segments == 6 && d.errorPixels == 0,
                   "discarded depth slab", d.errorPixels);
        } else {
            expect(!d.clipped && d.guaranteed != d.saturated && std::isfinite(d.errorPixels) &&
                       d.errorPixels > 0,
                   "interior depth range", d.errorPixels);
        }
        for (int n : {6, 37, 128}) {
            count = n;
            const double e = curveError(shape, m, 800, 600, n);
            expect(expected == Empty     ? e == 0
                   : expected == Clipped ? std::isinf(e) && e > 0
                                         : std::isfinite(e) && e > 0,
                   "error follows depth classification", e);
        }
    };
    auto m = polar().m;
    m._23 = 0;
    m._33 = .5f;
    // Depth range is exactly center +/- 1/4 before float-grid padding.
    for (float center : {-.25f, 0.f, .25f, .75f, 1.f, 1.25f}) {
        m._43 = center;
        verify("depth tangent or crossing", m, Clipped);
    }
    for (float center : {-.375f, 1.375f}) {
        m._43 = center;
        verify("wholly outside", m, Empty);
    }
    m._43 = std::nextafter(.25f, 1.f);
    verify("one float above tangency", m, Clipped);
    m._43 = .2501f;
    verify("safe near clearance", m, Interior);
    m._43 = .5f;
    m._41 = 10000;
    verify("no lateral scissor", m, Interior);
    m._41 = 0;
    m._13 = m._23 = .6f;
    m._33 = 0;
    // Sphere support is sqrt(.6^2+.6^2)/2. A cylinder reaches .6
    // because the Y coordinate is independent of its XZ disk.
    verify("oblique depth", m, shape == Shape::Sphere ? Interior : Clipped);
    verify("zero homogeneous divide", M{}, Clipped);
    m._13 = m._23 = 0;
    m._33 = 2;
    m._43 = -.25f;
    m._44 = -.5f;
    verify("all negative w", m, Empty);
    const V unit{1, 1, 1};
    verify("eye within shape", view("", 800, 600, unit, {0, 0, .125}, 0, false, .6).m, Clipped);
    verify("far slice", view("", 800, 600, unit, {0, 0, 9.75}, 0, false, .6, .01, 10).m, Clipped);
    verify("past far", view("", 800, 600, unit, {0, 0, 11}, 0, false, .6, .01, 10).m, Empty);
}

void invalid() {
    pass = "invalid arguments";
    const auto m = polar().m;
    auto rejectBoth = [](Shape type, const M& matrix, int w, int h) {
        rejects([&] { (void)curveError(type, matrix, w, h, 12); }, "bad bound input");
        rejects([&] { (void)curveDetail(type, matrix, w, h, 1.f); }, "bad selector input");
    };
    for (auto type : {Shape::Box, Shape::Model, Shape::Plane, Shape::Sprite, Shape(-1)})
        rejectBoth(type, m, 10, 10);
    rejectBoth(shape, m, 0, 10);
    rejectBoth(shape, m, 10, -1);
    for (float bad : {std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(),
                      std::numeric_limits<float>::quiet_NaN()}) {
        for (int i = 0; i < 16; ++i) {
            M malformed = m;
            malformed.m[i / 4][i % 4] = bad;
            rejectBoth(shape, malformed, 800, 600);
        }
        rejects([&] { (void)curveDetail(shape, m, 800, 600, bad); }, "nonfinite budget");
    }
    for (float bad : {0.f, -.5f})
        rejects([&] { (void)curveDetail(shape, m, 800, 600, bad); }, "nonpositive budget");
    for (int n : {-1, 5, 129, 100000})
        rejects([&] { (void)curveError(shape, m, 800, 600, n); }, "segment range");
}
} // namespace

int main() {
    try {
        expect(curveLevels == levels, "shared segment ladder");
        for (auto type : {Shape::Sphere, Shape::Cylinder}) {
            shape = type;
            invalid();
            depth();
            geometry();
        }
        std::cout << checks << " curve detail QA checks, " << meshes << " native meshes, " << pairs
                  << " projected point pairs, " << directions
                  << " silhouette directions, largest measured error / bound " << std::setprecision(10)
                  << largestFraction << ", " << failures << " failures\n";
        return failures ? 1 : 0;
    } catch (const std::exception& e) {
        std::cerr << "Curve detail QA interrupted in " << pass << " at n=" << count << ". " << e.what()
                  << '\n';
        return 1;
    }
}
