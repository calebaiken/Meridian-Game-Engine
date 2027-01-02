#include "engine/subpixel.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

using namespace meridian;

namespace {
static_assert(sampleSubpixels(1)[0].x == 0 && sampleSubpixels(1)[0].y == 0);
static_assert(sampleSubpixels(4).size() == 4 && sampleSubpixels(8).size() == 8 &&
              sampleSubpixels(16).size() == 16);

void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

void validate(int n) {
    auto taps = sampleSubpixels(n);
    check(validSubpixelCount(n) && int(taps.size()) == n, "Invalid tap count");
    check(taps.data() == sampleSubpixels(n).data(), "Tap storage changed");
    float x = 0, y = 0;
    unsigned columns = 0, rows = 0;
    for (std::size_t i = 0; i < taps.size(); ++i) {
        auto p = taps[i], q = taps[n == 1 ? i : (i ^ 1u)];
        check(std::abs(p.x) < .5 && std::abs(p.y) < .5, "Tap outside open pixel");
        check(std::round(256 * p.x) == 256 * p.x && std::round(256 * p.y) == 256 * p.y, "Off lattice");
        check(p.x == -q.x && p.y == -q.y, "Missing adjacent opposite tap");
        columns |= 1u << int((p.x + .5) * n);
        rows |= 1u << int((p.y + .5) * n);
        x += p.x;
        y += p.y;
    }
    check(columns == (1u << n) - 1 && columns == rows, "Missing horizontal or vertical stratum");
    check(x == 0 && y == 0, "Nonzero centroid");
}

// Clip the unit pixel against the probe edge and integrate the polygon by
// triangles. This reference does not use the sampler's design objective.
struct Point {
    double x, y;
};
double coverage(Point normal, double t) {
    constexpr Point square[]{{-.5, -.5}, {.5, -.5}, {.5, .5}, {-.5, .5}};
    auto side = [&](Point p) { return p.x * normal.x + p.y * normal.y - t; };
    Point a = square[3], clipped[6];
    int count = 0;
    for (Point b : square) {
        double s = side(a), r = side(b);
        if ((s <= 0) != (r <= 0)) {
            double fraction = s / (s - r);
            clipped[count++] = {a.x + (b.x - a.x) * fraction, a.y + (b.y - a.y) * fraction};
        }
        if (r <= 0)
            clipped[count++] = b;
        a = b;
    }
    double twice = 0;
    for (int i = 1; i + 1 < count; ++i) {
        Point p = clipped[0], q = clipped[i], r = clipped[i + 1];
        twice += (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x);
    }
    return twice * .5;
}

struct Scores {
    double pattern = 0, grid = 0, random = 0, weight = 0, peak = 0, gridPeak = 0;
    double rms(double sum) const { return std::sqrt(sum / weight); }
};

void score(Scores& totals, int n, double angle, bool uniformLines) {
    auto taps = sampleSubpixels(n);
    Point normal{std::cos(angle), std::sin(angle)};
    double width = std::abs(normal.x) + std::abs(normal.y);
    int cols = n == 1 ? 1 : n == 4 ? 2 : 4, rows = n / cols;
    std::array<double, 16> projected{}, grid{};
    for (int i = 0; i < n; ++i) {
        projected[i] = taps[i].x * normal.x + taps[i].y * normal.y;
        grid[i] = ((i % cols + .5) / cols - .5) * normal.x + ((i / cols + .5) / rows - .5) * normal.y;
    }
    // Midpoints avoid tap-aligned dyadic boundaries on axial scans.
    constexpr int bins = 514;
    double pattern = 0, regular = 0, expected = 0;
    for (int j = 0; j < bins; ++j) {
        double t = ((j + .5) / bins - .5) * width;
        double f = coverage(normal, t);
        int hits = 0, gridHits = 0;
        for (int i = 0; i < n; ++i) {
            hits += projected[i] <= t;
            gridHits += grid[i] <= t;
        }
        double d = double(hits) / n - f, g = double(gridHits) / n - f;
        pattern += d * d;
        regular += g * g;
        expected += f * (1 - f) / n; // Exact MSE of n independent uniform points.
    }
    double weight = uniformLines ? width : 1;
    totals.pattern += weight * pattern;
    totals.grid += weight * regular;
    totals.random += weight * expected;
    totals.weight += weight * bins;
    totals.peak = std::max(totals.peak, std::sqrt(pattern / bins));
    totals.gridPeak = std::max(totals.gridPeak, std::sqrt(regular / bins));
}

void measure(int n, double limit) {
    constexpr double pi = std::numbers::pi;
    Scores all, common;
    for (int i = 0; i < 720; ++i)
        score(all, n, i * pi / 720, true);
    for (double slope : {0., std::tan(pi / 180), std::tan(pi / 90), .25, 1. / 3, .5, 2. / 3, .75, 1.}) {
        double a = std::atan(slope);
        for (double theta : {a, pi / 2 - a, -a, pi / 2 + a})
            score(common, n, theta, false);
    }
    double rms = all.rms(all.pattern), grid = all.rms(all.grid), random = all.rms(all.random);
    double typical = common.rms(common.pattern), typicalGrid = common.rms(common.grid);
    std::cout << n << " taps, area RMS " << rms << ", grid " << grid << ", random " << random
              << ", common slopes " << typical << ", grid " << typicalGrid << ", worst direction " << all.peak
              << ", grid " << all.gridPeak << '\n';
    check(rms < limit && rms < 1.045 * grid, "Pooled area error regressed");
    if (n > 1) {
        check(rms < .55 * random, "Insufficient gain over random points");
        check(typical < .93 * typicalGrid, "Common angles regressed");
        check(all.peak < .93 * all.gridPeak, "Worst orientation regressed");
    }
}
} // namespace

int main() try {
    for (int n : {std::numeric_limits<int>::min(), -1, 0, 2, 3, 5, 7, 9, 15, 17, 32,
                  std::numeric_limits<int>::max()}) {
        check(!validSubpixelCount(n), "Invalid count accepted");
        try {
            (void)sampleSubpixels(n);
            throw std::runtime_error("Invalid sample request accepted");
        } catch (const std::invalid_argument&) {
        }
    }
    for (int n : {1, 4, 8, 16})
        validate(n);
    check(coverage({1, 0}, -.25) == .25 && coverage({1, 1}, .5) == .875, "Polygon reference failed");
    measure(1, .25);
    measure(4, .094);
    measure(8, .057);
    measure(16, .034);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
