// Geometry-only reference for fixed subpixel quadrature. Coordinates are
// internal pixel units, centered at zero, with +Y down. No GPU or image files.
#include "engine/subpixel.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numbers>
#include <span>
#include <stdexcept>

namespace {
using namespace meridian;
using Pattern = std::span<const SubpixelSample>;
constexpr double pi = std::numbers::pi;
constexpr int orientationCount = 4096;

void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
void contract() {
    for (int count : {std::numeric_limits<int>::min(), -16, -1, 0, 2, 3, 5, 6, 7, 9, 10, 11, 12, 13, 14, 15,
                      17, 32, std::numeric_limits<int>::max()}) {
        check(!validSubpixelCount(count), "Unexpected valid count");
        try {
            (void)sampleSubpixels(count);
        } catch (const std::invalid_argument&) {
            continue;
        }
        throw std::runtime_error("Expected rejection of unsupported count");
    }
}

Pattern checkedPattern(int n) {
    check(validSubpixelCount(n), "Unsupported reference count");
    const auto taps = sampleSubpixels(n);
    check(taps.size() == std::size_t(n), "Wrong number of taps");
    std::array<SubpixelSample, 16> saved{};
    std::copy(taps.begin(), taps.end(), saved.begin());
    (void)sampleSubpixels(n == 4 ? 16 : 4);
    const auto repeated = sampleSubpixels(n);
    check(repeated.size() == taps.size(), "Unstable sample count");
    std::array<bool, 16> xs{}, ys{};
    double sx = 0, sy = 0;
    for (std::size_t i = 0; i < taps.size(); ++i) {
        const auto [x, y] = saved[i];
        check(x == repeated[i].x && y == repeated[i].y, "Nondeterministic tap order");
        check(std::abs(x) < .5 && std::abs(y) < .5, "Offset outside pixel interior");
        check(std::round(256 * x) == 256 * x && std::round(256 * y) == 256 * y,
              "Off the 1/256 pixel lattice");
        const int ix = int((.5 + x) * n), iy = int((.5 + y) * n);
        check(!xs[ix] && !ys[iy], "Duplicate projected stratum");
        xs[ix] = ys[iy] = true;
        sx += x;
        sy += y;
        check(std::any_of(taps.begin(), taps.end(), [=](auto q) { return q.x == -x && q.y == -y; }),
              "No antipodal sample");
    }
    check(sx == 0 && sy == 0, "Centroid drift");
    return taps;
}

// Project a uniform point in the unit pixel onto a unit normal. The CDF
// is the convolution of two boxes of widths |nx| and |ny|. For a>=b
// each tail is triangular and the middle is flat in density.
struct Projection {
    double a, b;
    std::array<double, 16> z{};
    int count;

    Projection(Pattern taps, double nx, double ny)
        : a(std::max(std::abs(nx), std::abs(ny))), b(std::min(std::abs(nx), std::abs(ny))),
          count(int(taps.size())) {
        for (int i = 0; i < count; ++i)
            z[i] = nx * taps[i].x + ny * taps[i].y;
        std::sort(z.begin(), z.begin() + count);
    }

    double area(double d) const {
        const double u = (a + b) * .5 - std::abs(d);
        if (u <= 0)
            return d < 0 ? 0 : 1;
        const double tail = u < b ? u * u / (2 * a * b) : .5 - std::abs(d) / a;
        return d < 0 ? tail : 1 - tail;
    }

    double strip(double lo, double hi) const {
        int hits = 0;
        for (int i = 0; i < count; ++i)
            hits += z[i] >= lo && z[i] < hi;
        return double(hits) / count;
    }
};

struct Sweep {
    double error2 = 0, peak = 0, gap = 0, normal = 0, emptyAngle = 0, missedEighth = 0;
};

void aligned(Pattern taps) {
    const auto n = double(taps.size());
    const Projection horizontal(taps, 0, 1), vertical(taps, 1, 0);
    for (std::size_t i = 0; i < taps.size(); ++i) {
        const double lo = double(i) / n - .5, hi = lo + 1 / n;
        check(horizontal.strip(lo, hi) == 1 / n && vertical.strip(lo, hi) == 1 / n, "Aligned strip count");
        check(horizontal.area(hi) - horizontal.area(lo) == 1 / n, "Square edge area");
    }
    // Each of these half-planes cuts a right triangle with legs .5.
    const double k = std::sqrt(.5);
    for (double x : {k, -k}) {
        const Projection diagonal(taps, x, k);
        check(std::abs(diagonal.area(-k / 2) - .125) < 1e-14, "Diagonal area");
    }
}

Sweep sweep(Pattern taps) {
    constexpr int steps = orientationCount;
    Sweep s;
    const int n = int(taps.size());
    for (int j = 0; j < steps; ++j) {
        const double theta = j * pi / steps;
        Projection p(taps, std::cos(theta), std::sin(theta));
        // Integrated squared error over uniformly distributed true
        // coverage u=F(d). On each tap interval the estimator is constant.
        double mse = 1. / (12 * n * n);
        double prior = 0;
        for (int i = 0; i <= n; ++i) {
            const double f = i < n ? p.area(p.z[i]) : 1;
            if (i < n) {
                const double delta = f - (i + .5) / n;
                mse += delta * delta / n;
                // The supremum occurs on either side of a jump. At ties
                // the first and last ranked taps include both limits.
                const double peak = std::abs(delta) + .5 / n;
                if (peak > s.peak) {
                    s.peak = peak;
                    s.normal = 180. * j / steps;
                }
            }
            // Area of the largest strip that can slip between two taps.
            if (f - prior > s.gap) {
                s.gap = f - prior;
                s.emptyAngle = 180. * j / steps;
            }
            prior = f;
            // Also record the most centrally placed 1/8-pixel strip in
            // each gap. Require strict room for a tie-free witness.
            const double left = i ? p.z[i - 1] : -2., right = i < n ? p.z[i] : 2.;
            constexpr double r = .0625;
            if (right - left > 2 * r + 1e-9) {
                const double d = std::clamp(0., left + r + 1e-10, right - r - 1e-10);
                check(p.strip(d - r, d + r) == 0, "Strip witness hit a tap");
                s.missedEighth = std::max(s.missedEighth, p.area(d + r) - p.area(d - r));
            }
        }
        s.error2 += mse / steps;
    }
    return s;
}

// Four pixels of vertical smoothstep motion over 24 frame intervals.
// Integrate over 129 pixel columns on an infinite straight segment.
// Measure changes of *error*, excluding the physical change of coverage.
struct Line {
    int angle;
    double width;
};
struct Error {
    double spatial, temporal;
};
Error line(Pattern taps, Line spec) {
    const double angle = spec.angle * pi / 180;
    const double xComponent = std::sin(angle), yComponent = std::cos(angle);
    Projection p(taps, -xComponent, yComponent);
    double e2 = 0, change2 = 0;
    int count = 0, pairs = 0;
    for (int x = -64; x <= 64; ++x) {
        const int base = int(std::floor(x * xComponent / yComponent));
        for (int y = base - 3; y <= base + 7; ++y) {
            bool wasPartial = false;
            double prior = 0;
            for (int step = 0; step <= 24; ++step) {
                const double t = step / 24., motion = 4 * t * t * (3 - 2 * t);
                const double d = x * xComponent + (motion - y) * yComponent;
                const double lo = d - spec.width / 2, hi = d + spec.width / 2;
                const double area = p.area(hi) - p.area(lo);
                const double e = p.strip(lo, hi) - area;
                const bool partial = area > 0 && area < 1;
                if (partial) {
                    e2 += e * e;
                    ++count;
                }
                if (step && (partial || wasPartial)) {
                    change2 += (e - prior) * (e - prior);
                    ++pairs;
                }
                wasPartial = partial;
                prior = e;
            }
        }
    }
    check(count > 5000 && pairs > 5000, "Insufficient partial-coverage witnesses");
    return {std::sqrt(e2 / count), std::sqrt(change2 / pairs)};
}

struct Limits {
    int taps;
    double rms, peak, gap, spatial, temporal;
};

void characterize(Limits limit) {
    const auto taps = checkedPattern(limit.taps);
    aligned(taps);
    // In a repeated pixel pattern, a +45 degree line through pixel centers
    // sees all distances |x-y-k|/sqrt(2), k integral. Any narrower stripe
    // than twice the minimum is invisible over its entire length.
    double diagonalWidth = 1;
    for (const auto& tap : taps) {
        const double difference = tap.x - tap.y;
        diagonalWidth =
            std::min(diagonalWidth, std::sqrt(2.) * std::abs(difference - std::round(difference)));
    }
    const auto s = sweep(taps);
    const double rms = std::sqrt(s.error2);
    // At angular distance h each projection moves by <=h/sqrt(2), as
    // does its sorted rank. A change of half-plane membership is bounded
    // by a threshold displacement sqrt(2)*h. The density is <=sqrt(2).
    // Thus each ranked CDF changes by <=2h and a gap by <=4h.
    const double guard = pi / orientationCount + 1e-12;
    std::cout << limit.taps << " taps   area RMS " << rms << "   peak " << s.peak << " at " << s.normal
              << " deg   all-angle bound " << s.peak + guard << "   empty strip " << s.gap << " at "
              << s.emptyAngle << " deg   all-angle bound " << s.gap + 2 * guard << "   missed 1/8 px witness "
              << s.missedEighth << "   invisible centered diagonal below " << diagonalWidth << " px\n";
    double spatial = 0, temporal = 0;
    for (int angle : {7, -17, 36})
        for (double width : {.5, .875, 1.5}) {
            const auto e = line(taps, {angle, width});
            std::cout << "  " << angle << " deg   width " << width << "   spatial RMS " << e.spatial
                      << "   temporal RMS " << e.temporal << '\n';
            spatial = std::max(spatial, e.spatial);
            temporal = std::max(temporal, e.temporal);
        }
    if (limit.taps == 1) {
        check(std::abs(rms - std::sqrt(1. / 12)) < 1e-12 && s.peak == .5 && s.gap == .5,
              "Center-only analytic reference");
    }
    check(rms + guard <= limit.rms, "Rotation-averaged coverage error");
    check(s.peak + guard <= limit.peak, "Excessive worst-angle step");
    check(s.gap + 2 * guard <= limit.gap, "Excessive unsampled strip");
    check(spatial <= limit.spatial, "Excessive thin-line coverage error");
    check(temporal <= limit.temporal, "Excessive moving-line error");
}
} // namespace

int main() {
    try {
        contract();
        std::cout << std::fixed << std::setprecision(6);
        constexpr Limits limits[] = {{1, .29, .51, .51, .37, .42},
                                     {4, .115, .34, .65, .135, .195},
                                     {8, .076, .24, .455, .10, .14},
                                     {16, .046, .16, .285, .065, .095}};
        for (auto limit : limits)
            characterize(limit);
        std::cout << "Subpixel CPU QA passed, " << orientationCount
                  << " normals and nine moving lines per pattern\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Subpixel CPU QA failed. " << e.what() << '\n';
        return 1;
    }
}
