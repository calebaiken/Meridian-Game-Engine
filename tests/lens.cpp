#include "engine/lens.hpp"
#include <cmath>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace meridian;
int checks = 0;
void check(bool ok, const char* reason) {
    ++checks;
    if (!ok)
        throw std::runtime_error(reason);
}
template <class Error = std::invalid_argument> void reject(auto&& operation) {
    try {
        operation();
    } catch (const Error&) {
        ++checks;
        return;
    }
    throw std::runtime_error("Expected rejection");
}

void patterns() {
    constexpr double sx = 1.125, sy = 2;
    int total = 0;
    for (int n = 2; n <= 64; ++n) {
        const Lens lens{n, 250, .05};
        for (int times = 1; times <= 32; ++times) {
            LensSample previous{};
            for (int t = 0; t < times; ++t) {
                const auto p = sampleLens(lens, sx, sy, t, times);
                check(p.count == n, "wrong aperture count");
                check(p.taps[0].x != previous.x || p.taps[0].y != previous.y, "reused shutter pattern");
                previous = p.taps[0];
                LensSample sum;
                double xx = 0, yy = 0, xy = 0, fourth = 0;
                for (int i = 0; i < n; ++i) {
                    const auto& s = p.taps[i];
                    sum.x += s.x;
                    sum.y += s.y;
                    sum.shiftX += s.shiftX;
                    sum.shiftY += s.shiftY;
                    const double x = s.x / .125, y = s.y / .125, rr = x * x + y * y;
                    check(rr > 0 && rr < 1, "tap escaped pupil or collapsed at center");
                    check(std::abs(s.shiftX * lens.focusMeters - sx * s.x) < 1e-14 &&
                              std::abs(s.shiftY * lens.focusMeters - sy * s.y) < 1e-14,
                          "projection shift misses focus");
                    xx += x * x;
                    yy += y * y;
                    xy += x * y;
                    fourth += rr * rr;
                    ++total;
                }
                check(sum.x == 0 && sum.y == 0 && sum.shiftX == 0 && sum.shiftY == 0, "centroid drift");
                check(std::abs((xx + yy) / n - .5) < 1e-13, "wrong mean squared radius");
                if (n >= 3)
                    check(std::abs(xx - yy) + std::abs(xy) < 1e-12, "anisotropic second moment");
                if (n >= 6)
                    check(std::abs(fourth / n - 1. / 3) < 1e-13, "wrong fourth radial moment");
            }
        }
    }
    check(total == 1097712, "incomplete aperture sweep");
}

void projection() {
    const auto sharp = sampleLens({}, 1, 1, 31, 32);
    const auto& center = sharp.taps[0];
    check(sharp.count == 1 && center.x == 0 && center.y == 0 && center.shiftX == 0 && center.shiftY == 0 &&
              blurDiameter({}, 2, 1, 1080) == 0,
          "disabled lens changed the view");

    // 50 mm pupil, 5 m focus, 1080 px focal length. A point at 2.5 m
    // blurs twice as widely as a point at 10 m and moves the opposite way.
    const Lens lens{8, 50, 5};
    constexpr double sx = 1.125, sy = 2;
    const auto pattern = sampleLens(lens, sx, sy);
    for (double z : {2.5, 5., 10.}) {
        const double d = blurDiameter(lens, z, sy, 1080);
        check(std::abs(d - (z < 5 ? 10.8 : z == 5 ? 0 : 5.4)) < 1e-13, "incorrect physical diameter");
        double moment = 0;
        for (int i = 0; i < pattern.count; ++i) {
            const auto& s = pattern.taps[i];
            // Project a point off both axes. For LH row vectors the two
            // offsets multiply Z in clip space and Y flips at the viewport.
            const double px = 960 * ((sx * (.6 - s.x) + z * s.shiftX) / z - sx * .6 / z);
            const double py = -540 * ((sy * (-.4 - s.y) + z * s.shiftY) / z + sy * .4 / z);
            if (z == lens.focusMeters)
                check(std::hypot(px, py) < 1e-12, "focus plane moved");
            else
                check((px * s.x - py * s.y) * (z - lens.focusMeters) > 0, "wrong near or far shift sign");
            moment += px * px + py * py;
        }
        check(std::abs(moment / pattern.count - d * d / 8) < 1e-11, "diameter disagrees with tap spread");
    }
    const auto replay = sampleLens(lens, sx, sy);
    for (int i = 0; i < pattern.count; ++i) {
        const auto& a = pattern.taps[i];
        const auto& b = replay.taps[i];
        check(a.x == b.x && a.y == b.y && a.shiftX == b.shiftX && a.shiftY == b.shiftY, "replay drift");
    }
}

void extremes() {
    constexpr double high = std::numeric_limits<double>::max(), low = std::numeric_limits<double>::min();
    for (double focus : {.05, 3.5, 3500.}) {
        const Lens lens{64, 50, focus};
        check(blurDiameter(lens, focus, 2, 1080) == 0, "focus is not exact");
        for (double depth : {std::nextafter(focus, 0.), std::nextafter(focus, high)}) {
            const double expected = 54 * std::abs(depth - focus) / depth / focus;
            const double d = blurDiameter(lens, depth, 2, 1080);
            check(d > 0 && std::abs(d / expected - 1) < 1e-14, "lost adjacent depth");
        }
    }
    check(std::abs(blurDiameter({8, 50, 5}, high, 2, 1080) - 10.8) < 1e-13, "far depth overflowed");
    check(blurDiameter({8, 10, 1}, low, low, 2000) == 10, "canceling exponents lost scale");
    reject<std::overflow_error>([&] { (void)sampleLens({2, 250, .05}, high, high); });
    reject<std::overflow_error>([&] { (void)blurDiameter({8, 250, .05}, low, high, 2000); });
}

void invalid() {
    constexpr auto inf = std::numeric_limits<double>::infinity();
    constexpr auto nan = std::numeric_limits<double>::quiet_NaN();
    for (Lens lens : {Lens{1}, Lens{65}, Lens{8, -1}, Lens{8, 251}, Lens{8, nan}, Lens{8, inf},
                      Lens{8, 0, .049}, Lens{8, 0, 3501}, Lens{8, 0, nan}, Lens{8, 0, inf}}) {
        reject([&] { (void)sampleLens(lens, 1, 1); });
        reject([&] { (void)blurDiameter(lens, 1, 1, 1); });
    }
    for (double bad : {-1., 0., nan, inf}) {
        reject([&] { (void)sampleLens({}, bad, 1); });
        reject([&] { (void)sampleLens({}, 1, bad); });
        reject([&] { (void)blurDiameter({}, bad, 1, 1); });
        reject([&] { (void)blurDiameter({}, 1, bad, 1); });
    }
    reject([] { (void)sampleLens({}, 1, 1, -1, 3); });
    reject([] { (void)sampleLens({}, 1, 1, 3, 3); });
    reject([] { (void)sampleLens({}, 1, 1, 0, 0); });
    reject([] { (void)sampleLens({}, 1, 1, 0, 33); });
    reject([] { (void)blurDiameter({}, 1, 1, 0); });
}
} // namespace

int main() {
    try {
        patterns();
        projection();
        extremes();
        invalid();
        std::cout << checks << " lens checks passed across 1,097,712 aperture samples\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Lens test failed. " << e.what() << '\n';
        return 1;
    }
}
