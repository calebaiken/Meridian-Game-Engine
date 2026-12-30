// Independent CPU optics checks. Construct rays and intersect their focus
// plane in world space. No renderer, image filter or hardware is involved.
#include "engine/lens.hpp"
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

namespace {
using namespace meridian;
constexpr double infinity = std::numeric_limits<double>::infinity();
constexpr double nanValue = std::numeric_limits<double>::quiet_NaN();
constexpr double epsilon = std::numeric_limits<double>::epsilon();
std::uint64_t checks = 0, patterns = 0, taps = 0, rays = 0;
int failures = 0, n = 0, shutterIndex = 0, shutters = 1;
double maxProjectionError = 0, maxFocusError = 0, maxAnisotropy = 0, maxCdfUnits = 0, maxAngularMoment = 0;

void check(bool ok, std::string_view why, double observed = 0, double expected = 0) {
    ++checks;
    if (!ok && ++failures <= 12)
        std::cerr << "Lens samples " << n << " shutter " << shutterIndex << '/' << shutters << " failed "
                  << why << " measured " << std::setprecision(16) << observed << " expected " << expected
                  << '\n';
}
void nearValue(double a, double b, std::string_view why, double tolerance = 1e-12) {
    check(std::isfinite(a) && std::abs(a - b) <= tolerance, why, a, b);
}
template <class F> void rejects(F f, std::string_view why) {
    try {
        f();
        check(false, why);
    } catch (const std::invalid_argument&) {
        check(true, why);
    }
}

struct V {
    double x, y, z;
};
struct Pixel {
    double x, y;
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
double distance(Pixel a, Pixel b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}
struct CameraFrame {
    V eye, right, up, forward;
};
constexpr CameraFrame poses[]{
    {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}},
    // Orthogonal directions with every component nonzero, including roll.
    {{7, -3, 5}, {2. / 3, -2. / 3, 1. / 3}, {1. / 3, 2. / 3, 2. / 3}, {-2. / 3, -1. / 3, 2. / 3}},
    {{-3, 4, 2}, {1, 0, 0}, {0, 0, 1}, {0, -1, 0}}};
struct Film {
    int width, height;
    double fov;
    double focal() const { return (.5 * height) / std::tan(fov * std::numbers::pi / 360); }
    double sx() const { return 2 * focal() / width; }
    double sy() const { return 2 * focal() / height; }
};
constexpr Film films[]{{1920, 1080, 45}, {811, 1543, 75}, {512, 512, 90}, {4096, 1716, 5}, {720, 720, 145}};

// A displaced pupil at L sees P along the line L+t(P-L). Intersect it
// with the plane whose normal is forward and whose center is E+F*forward.
// F is axial distance. Off-axis points on that plane have greater range.
Pixel intersection(const CameraFrame& c, const Film& film, V p, double focus, double x, double y) {
    const V origin = c.eye + c.right * x + c.up * y;
    const V line = p - origin;
    const V center = c.eye + c.forward * focus;
    const double t = dot(center - origin, c.forward) / dot(line, c.forward);
    const V plane = origin + line * t - center;
    const double pixels = film.focal() / focus;
    return {.5 * film.width + pixels * dot(plane, c.right), .5 * film.height - pixels * dot(plane, c.up)};
}

// Evaluate the two returned row-vector shear terms with a translated
// view and D3D homogeneous divide. Positive camera Y points up on screen.
Pixel projected(const CameraFrame& c, const Film& film, V p, const LensSample& tap) {
    const V d = p - c.eye;
    const double z = dot(d, c.forward);
    const double clipX = (dot(d, c.right) - tap.x) * film.sx() + z * tap.shiftX;
    const double clipY = (dot(d, c.up) - tap.y) * film.sy() + z * tap.shiftY;
    return {.5 * film.width * (1 + clipX / z), .5 * film.height * (1 - clipY / z)};
}
void optics() {
    // The circle of confusion diameter describes the continuous rim,
    // independent of whether the finite quadrature ever samples that rim.
    for (const auto& c : poses)
        for (const auto& film : films)
            for (Lens lens : {Lens{2, 125, .05}, Lens{7, 35, 1}, Lens{16, 250, 3.5}, Lens{33, .25, 25},
                              Lens{64, 250, 3500}}) {
                n = lens.samples;
                shutters = 3;
                shutterIndex = 1;
                const double f = lens.focusMeters, r = lens.apertureMm / 2000;
                const auto pattern = sampleLens(lens, film.sx(), film.sy(), shutterIndex, shutters);
                check(pattern.count == n, "active lens tap count", pattern.count, n);
                for (const double z : {std::max(.0251, .5 * f), f, std::min(3999., 2 * f)}) {
                    const double diameter = blurDiameter(lens, z, film.sy(), film.height);
                    for (Pixel xy : {Pixel{0, 0}, Pixel{.83, -.61}, Pixel{-.9, .75}}) {
                        const V p = c.eye + c.forward * z + c.right * (xy.x * z / film.sx()) +
                                    c.up * (xy.y * z / film.sy());
                        const Pixel central{(.5 + .5 * xy.x) * film.width, (.5 - .5 * xy.y) * film.height};
                        const auto rim = [&](double x, double y) {
                            return intersection(c, film, p, f, x * r, y * r);
                        };
                        const double dx = distance(rim(1, 0), rim(-1, 0));
                        const double dy = distance(rim(0, -1), rim(0, 1));
                        nearValue(diameter, dx, "horizontal rim diameter in pixels", 3e-7);
                        nearValue(diameter, dy, "vertical rim diameter in pixels", 3e-7);
                        if (z == f)
                            check(diameter == 0, "exact zero diameter on focus plane", diameter);
                        Pixel mean{};
                        for (int i = 0; i < n; ++i) {
                            const auto& tap = pattern.taps[i];
                            const auto actual = projected(c, film, p, tap);
                            const auto reference = intersection(c, film, p, f, tap.x, tap.y);
                            const double error = distance(actual, reference);
                            maxProjectionError = std::max(maxProjectionError, error);
                            ++rays;
                            check(error <= 3e-7, "ray-plane intersection in pixels", error);
                            const double shift = distance(actual, central);
                            nearValue(shift, diameter * .5 * std::hypot(tap.x, tap.y) / r,
                                      "sample displacement scales with pupil radius", 3e-7);
                            if (z == f) {
                                maxFocusError = std::max(maxFocusError, shift);
                                check(shift <= 3e-7, "entire axial plane remains sharp", shift);
                            } else if (tap.x || tap.y) {
                                const double signedShift =
                                    (actual.x - central.x) * tap.x - (actual.y - central.y) * tap.y;
                                check(z < f ? signedShift < 0 : signedShift > 0,
                                      "opposite parallax across focus", signedShift);
                            }
                            mean.x += actual.x / n;
                            mean.y += actual.y / n;
                        }
                        nearValue(distance(mean, central), 0, "pinhole centroid for each shutter tap", 3e-7);
                    }
                }
            }
}

void diameters() {
    // 90 degree vertical field of view and 1000 rows give 500 pixels per
    // unit slope. A 100 mm pupil focused at 2 m spans 25 px at 1 m or in
    // the far limit, 12.5 px at 4 m and 75 px at 0.5 m.
    for (int count : {2, 3, 32, 63, 64}) {
        n = count;
        const Lens lens{n, 100, 2};
        for (auto [z, d] : {Pixel{.5, 75}, Pixel{1, 25}, Pixel{2, 0}, Pixel{4, 12.5}, Pixel{1e16, 25}}) {
            nearValue(blurDiameter(lens, z, 1, 1000), d, "absolute pupil diameter");
            nearValue(blurDiameter(lens, z, 2, 1000), 2 * d, "projection scaling");
            nearValue(blurDiameter(lens, z, 1, 2000), 2 * d, "film resolution scaling");
            nearValue(blurDiameter({n, 50, 2}, z, 1, 1000), .5 * d, "diameter versus radius convention");
        }
    }
    for (double f : {.05, .1, 3.5, 250., 3500.}) {
        for (double d : {std::nextafter(f, 0.), std::nextafter(f, infinity)}) {
            // Subtracting rounded reciprocals loses the entire signal
            // e.g. just beyond 3.5 m in binary64.
            const double reference = 75 * std::abs(f - d) / (d * f);
            const auto measured = blurDiameter({8, 125, f}, d, 2, 600);
            nearValue(measured, reference, "adjacent-depth support", 32 * epsilon * reference);
        }
    }
    // These are arithmetic controls. An intermediate depth*focus can
    // overflow even though the camera's limiting angular support is finite.
    n = 8;
    const double farDepth = std::numeric_limits<double>::max();
    const double tiny = std::numeric_limits<double>::min();
    nearValue(blurDiameter({n, 125, 3500}, farDepth, 1, 1000), 1. / 56, "finite asymptote at largest depth",
              1e-15);
    nearValue(blurDiameter({n, 125, 1}, tiny, tiny, 16), 1, "tiny axial depth and projection scale cancel");
}

bool same(LensSample a, LensSample b) {
    return a.x == b.x && a.y == b.y && a.shiftX == b.shiftX && a.shiftY == b.shiftY;
}
bool samePoint(LensSample a, LensSample b) {
    return a.x == b.x && a.y == b.y;
}
// Compare sets, ignoring ordering and differences as small as a millionth
// of the pupil radius. Repeated rotations of a symmetric ring can be aliases.
bool distinctPattern(const LensPattern& pattern, const LensPattern& prior, double radius) {
    for (int i = 0; i < pattern.count; ++i) {
        const auto a = pattern.taps[i];
        if (std::none_of(prior.taps.begin(), prior.taps.begin() + prior.count, [&](auto b) {
                const double dx = a.x - b.x, dy = a.y - b.y;
                return dx * dx + dy * dy <= 1e-12 * radius * radius;
            }))
            return true;
    }
    return false;
}
void disk(const LensPattern& pattern, const LensPattern& repeated, Lens lens, double sx, double sy) {
    ++patterns;
    taps += n;
    if (pattern.count != n || repeated.count != n)
        throw std::runtime_error("Unexpected disk sample count");
    const double radius = lens.apertureMm / 2000;
    std::array<double, 64> radial{};
    std::array<Pixel, 4> angular{};
    int offCenter = 0;
    bool distinct = true;
    double xx = 0, yy = 0, xy = 0, fourth = 0;
    LensSample sum{};
    for (int i = 0; i < n; ++i) {
        const auto a = pattern.taps[i];
        check(same(a, repeated.taps[i]), "repeatable sample and shift");
        sum.x += a.x;
        sum.y += a.y;
        sum.shiftX += a.shiftX;
        sum.shiftY += a.shiftY;
        for (int j = 0; j < i; ++j)
            distinct &= !samePoint(a, pattern.taps[j]);
        const double x = a.x / radius, y = a.y / radius;
        const double q = x * x + y * y;
        if (!(q <= 1 + 32 * epsilon) || !std::isfinite(a.shiftX) || !std::isfinite(a.shiftY))
            throw std::runtime_error("Outside aperture or nonfinite projection");
        // Back-project the center pixel from the pupil to the optical
        // axis at the focus distance, including every shutter phase.
        const double focusX = a.x - lens.focusMeters * a.shiftX / sx;
        const double focusY = a.y - lens.focusMeters * a.shiftY / sy;
        const double miss = std::max(std::abs(focusX), std::abs(focusY)) / radius;
        check(miss <= 64 * epsilon, "center ray miss in pupil radii", miss);
        radial[i] = q;
        xx += x * x;
        yy += y * y;
        xy += x * y;
        fourth += q * q;
        if (q > 0) {
            ++offCenter;
            const double r = std::sqrt(q), c = x / r, s = y / r;
            double re = 1, im = 0;
            for (auto& moment : angular) {
                const double aReal = re * c - im * s;
                im = re * s + im * c;
                re = aReal;
                moment.x += re;
                moment.y += im;
            }
        }
    }
    check(distinct && offCenter >= n - 1, "distinct equal-weight samples");
    check(same(sum, {}), "exact sequential zero centroid in eye and projection");
    // Equal area on a unit disk means q=r^2 is uniform in [0,1].
    // Compare both one-sided empirical CDF limits, including repeated radii.
    std::sort(radial.begin(), radial.begin() + n);
    double discrepancy = 0;
    for (int i = 0; i < n; ++i) {
        const double ideal = n * radial[i];
        discrepancy = std::max({discrepancy, ideal - i, (i + 1) - ideal});
    }
    maxCdfUnits = std::max(discrepancy, maxCdfUnits);
    if (n >= 8)
        check(discrepancy <= 3 + 1e-12, "radial CDF within three samples", discrepancy, 3);
    nearValue((xx + yy) / n, .5, "mean squared radius", 1. / n + 1e-12);
    nearValue(fourth / n, 1. / 3, "fourth radial moment", 1. / n + 1e-12);
    // At two taps any zero-centroid pattern is a line. Test angular
    // quality only when enough samples exist to represent an area.
    if (n == 2)
        nearValue(xx * yy - xy * xy, 0, "two taps are necessarily rank one", 1e-14);
    if (n >= 32) {
        const double anisotropy = std::hypot(xx - yy, 2 * xy);
        const double ratio = (xx + yy + anisotropy) / (xx + yy - anisotropy);
        maxAnisotropy = std::max(maxAnisotropy, ratio);
        check(ratio >= 1 && ratio <= 1.30, "covariance eigenvalue ratio", ratio, 1.30);
        for (const auto& moment : angular) {
            const double bias = std::hypot(moment.x, moment.y) / offCenter;
            maxAngularMoment = std::max(maxAngularMoment, bias);
            check(bias < .18, "angular Fourier moments 1 through 4", bias, .18);
        }
    }
}
void distribution() {
    constexpr double sx = .8125, sy = 1.375;
    for (n = 2; n <= 64; ++n) {
        const Lens lens{n, 100, 3.5};
        for (shutters = 1; shutters <= 32; ++shutters) {
            std::array<LensPattern, 32> history{};
            for (shutterIndex = 0; shutterIndex < shutters; ++shutterIndex) {
                auto p = sampleLens(lens, sx, sy, shutterIndex, shutters);
                const auto again = sampleLens(lens, sx, sy, shutterIndex, shutters);
                disk(p, again, lens, sx, sy);
                for (int j = 0; j < shutterIndex; ++j)
                    check(distinctPattern(p, history[j], .05), "distinct pupil set from earlier shutter", j);
                history[shutterIndex] = p;
            }
        }
    }
    shutterIndex = 0;
    shutters = 1;
    for (int count : {2, 7, 9, 32, 63, 64}) {
        n = count;
        const auto a = sampleLens({n, 50, 4}, sx, sy);
        const auto b = sampleLens({n, 100, 4}, sx, sy);
        const auto c = sampleLens({n, 50, 8}, 2 * sx, sy);
        for (int i = 0; i < n; ++i) {
            const auto p = a.taps[i], q = b.taps[i], r = c.taps[i];
            nearValue(q.x, 2 * p.x, "pupil X scales linearly with aperture");
            nearValue(q.y, 2 * p.y, "pupil Y scales linearly with aperture");
            nearValue(q.shiftX, 2 * p.shiftX, "shear X scales linearly with aperture");
            nearValue(q.shiftY, 2 * p.shiftY, "shear Y scales linearly with aperture");
            check(samePoint(r, p), "focus and FOV do not change the pupil distribution");
            nearValue(r.shiftX, p.shiftX, "horizontal scale cancels doubled focus");
            nearValue(2 * r.shiftY, p.shiftY, "unchanged vertical FOV with doubled focus");
        }
    }
}

void limits() {
    const auto defaults = sampleLens({}, 1, 1);
    check(defaults.count == 1 && same(defaults.taps[0], {}), "pinhole by default");
    for (int count : {2, 3, 63, 64}) {
        n = count;
        for (double focus : {.05, 3500.}) {
            const Lens off{n, 0, focus};
            const auto p = sampleLens(off, 1, 1, 31, 32);
            check(p.count == 1 && same(p.taps[0], {}), "disabled lens has one pinhole tap");
            check(blurDiameter(off, .026, 1, 1000) == 0, "disabled lens has no blur");
        }
    }
    const auto badLens = [](Lens lens) {
        rejects([&] { (void)sampleLens(lens, 1, 1); }, "invalid lens accepted for sampling");
        rejects([&] { (void)blurDiameter(lens, 1, 1, 100); }, "invalid lens accepted for support");
    };
    for (int count : {-1, 0, 1, 65})
        badLens({count, 0, 1});
    for (double aperture : {-.001, std::nextafter(250., infinity), -infinity, infinity, nanValue})
        badLens({8, aperture, 2});
    for (double f :
         {0., std::nextafter(.05, 0.), std::nextafter(3500., infinity), -infinity, infinity, nanValue})
        badLens({2, 0, f});
    n = 8;
    for (Lens lens : {Lens{n, 30, 2}, Lens{n, 0, 2}}) {
        for (double bad : {0., -1., infinity, -infinity, nanValue}) {
            rejects([&] { (void)sampleLens(lens, bad, 1); }, "invalid horizontal projection");
            rejects([&] { (void)sampleLens(lens, 1, bad); }, "invalid vertical projection");
            rejects([&] { (void)blurDiameter(lens, bad, 1, 500); }, "invalid axial depth");
            rejects([&] { (void)blurDiameter(lens, 1, bad, 500); }, "invalid projection for blur");
        }
        for (int h : {0, -1})
            rejects([&] { (void)blurDiameter(lens, 1, 1, h); }, "invalid film height");
        for (auto [i, total] :
             {std::array{0, 0}, std::array{0, 33}, std::array{-1, 2}, std::array{1, 1}, std::array{32, 32}})
            rejects([&] { (void)sampleLens(lens, 1, 1, i, total); }, "invalid shutter coordinates");
    }
}

void precisionWitness() {
    // Illustrate why adding an aperture offset to a binary32 world eye
    // before forming the view can break focus. This is a hypothetical
    // transform, not a claim about the renderer or a GPU measurement.
    const Film film{1920, 1080, 45};
    const auto p = sampleLens({64, 5, 1}, film.sx(), film.sy());
    if (p.count != 64)
        throw std::runtime_error("Precision control requires 64 taps");
    constexpr float eye = 100000.f;
    int lost = 0;
    double residual = 0;
    for (int i = 0; i < p.count; ++i) {
        const auto t = p.taps[i];
        if (float(eye + t.x) == eye && float(eye + t.y) == eye) {
            ++lost;
            residual = std::max(residual, .5 * std::hypot(film.width * t.shiftX, film.height * t.shiftY));
        }
    }
    std::cout << "Binary32 world-eye control lost " << lost << " of " << p.count
              << " displacements, largest uncorrected focus residual " << residual << " px\n";
}
} // namespace

int main() {
    try {
        limits();
        diameters();
        optics();
        distribution();
        precisionWitness();
        std::cout << std::setprecision(10) << checks << " lens QA checks, " << failures << " failures, "
                  << rays << " rays, " << patterns << " pupil patterns and " << taps << " taps\n"
                  << "Largest projection and focus errors in pixels " << maxProjectionError << " and "
                  << maxFocusError << "\nLargest radial CDF error in sample units " << maxCdfUnits
                  << ", covariance ratio " << maxAnisotropy << ", angular moment " << maxAngularMoment
                  << '\n';
        return failures ? 1 : 0;
    } catch (const std::exception& e) {
        std::cerr << "Lens QA interrupted at " << n << " samples and shutter " << shutterIndex << '/'
                  << shutters << ". " << e.what() << '\n';
        return 1;
    }
}
