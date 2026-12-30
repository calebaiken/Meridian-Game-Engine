#include "engine/lens.hpp"
#include "engine/shutter.hpp"
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace meridian {
namespace {
constexpr double pi = std::numbers::pi;
constexpr int maxTimes = int(Exposure{}.times.size());

bool positive(double value) {
    return value > 0 && std::isfinite(value);
}
void validate(Lens lens) {
    if (lens.samples < minLensSamples || lens.samples > maxLensSamples)
        throw std::invalid_argument("Lens samples must be between 2 and 64");
    if (!(lens.apertureMm >= minApertureMm && lens.apertureMm <= maxApertureMm))
        throw std::invalid_argument("Aperture diameter must be between 0 and 250 mm");
    if (!(lens.focusMeters >= minFocusMeters && lens.focusMeters <= maxFocusMeters))
        throw std::invalid_argument("Axial focus distance must be between 0.05 and 3500 m");
}
} // namespace

LensPattern sampleLens(Lens lens, double scaleX, double scaleY, int shutterIndex, int shutterCount) {
    validate(lens);
    if (!positive(scaleX) || !positive(scaleY))
        throw std::invalid_argument("Expected positive finite perspective scales");
    if (shutterCount < 1 || shutterCount > maxTimes || shutterIndex < 0 || shutterIndex >= shutterCount)
        throw std::invalid_argument("Invalid lens shutter index or count");
    LensPattern pattern;
    if (lens.apertureMm == 0)
        return pattern;

    // Regular polygons keep the angular second moment isotropic for n >= 3.
    // Leave a multiple of four after a triangle, two triangles or a pentagon.
    std::array<int, (maxLensSamples + 3) / 4> rings{};
    int count = 0, squares = 0;
    double sumCubes = 0;
    for (int left = lens.samples; left;) {
        const int k = left <= 5 ? left : left % 4 == 0 ? 4 : left % 4 == 1 ? 5 : 3;
        rings[count++] = k;
        squares += k == 4;
        const double weight = double(k) / lens.samples;
        sumCubes += weight * weight * weight;
        left -= k;
    }
    // For a uniform disk, squared normalized radius is uniform on [0,1].
    // Restore the within-stratum variance lost by sampling at each midpoint.
    const double correction = count == 1 ? 1 : 1 / std::sqrt(1 - sumCubes);
    constexpr double turn = pi * (2 - std::numbers::phi) / 2; // Golden fraction of a quarter turn.
    const double interleave = 2 * pi * shutterIndex / shutterCount;
    const double stagger = rings[0] == 3 ? pi / 12 : rings[0] == 5 ? pi / 20 : 0;
    const auto tap = [&](double x, double y) {
        // Translation contributes -scale * offset / Z after perspective divide.
        // A constant NDC shift cancels that term exactly at Z = focus.
        return LensSample{x, y, scaleX * x / lens.focusMeters, scaleY * y / lens.focusMeters};
    };
    pattern.count = 0;
    int square = 0;
    for (int ring = 0; ring < count; ++ring) {
        const int k = rings[ring];
        const double middle = (pattern.count + .5 * k) / lens.samples;
        const double radius = lens.apertureMm / 2000 * std::sqrt(.5 + correction * (middle - .5));
        double angle = turn + interleave / k;
        if (k == 4)
            angle += stagger + square++ * (squares == 2 ? pi / 4 : turn);
        else if (k == 3 && ring == 1)
            angle += pi / 3;

        if (k % 2 == 0) {
            // Two opposed samples, plus the rotated pair for a square.
            const double x = radius * std::cos(angle), y = radius * std::sin(angle);
            pattern.taps[pattern.count++] = tap(x, y);
            pattern.taps[pattern.count++] = tap(-x, -y);
            if (k == 4) {
                pattern.taps[pattern.count++] = tap(-y, x);
                pattern.taps[pattern.count++] = tap(y, -x);
            }
        } else {
            // Sum the stored values in tap order so closure uses exactly
            // the offsets and shifts that the caller receives.
            const int first = pattern.count;
            for (int j = 0; j < k - 1; ++j) {
                const double a = angle + (2 * pi / k) * j;
                pattern.taps[pattern.count++] = tap(radius * std::cos(a), radius * std::sin(a));
            }
            LensSample last;
            for (int j = first; j < pattern.count; ++j) {
                const auto& p = pattern.taps[j];
                last.x -= p.x;
                last.y -= p.y;
                last.shiftX -= p.shiftX;
                last.shiftY -= p.shiftY;
            }
            pattern.taps[pattern.count++] = last;
        }
    }
    for (int i = 0; i < pattern.count; ++i)
        if (!std::isfinite(pattern.taps[i].shiftX) || !std::isfinite(pattern.taps[i].shiftY))
            throw std::overflow_error("Lens projection shift exceeds double precision range");
    return pattern;
}

double blurDiameter(Lens lens, double depthMeters, double scaleY, int height) {
    validate(lens);
    if (!positive(depthMeters) || !positive(scaleY) || height <= 0)
        throw std::invalid_argument("Expected positive depth, perspective scale and viewport height");
    if (lens.apertureMm == 0 || depthMeters == lens.focusMeters)
        return 0;
    // Subtract distances before division to resolve adjacent depths at focus.
    // Combine exponents separately to avoid overflowing intermediate products.
    const double difference = std::abs(lens.focusMeters - depthMeters);
    int a, b, c, d;
    const double pixels = std::frexp(lens.apertureMm, &a) * std::frexp(scaleY, &b) *
                          std::frexp(difference, &c) / std::frexp(depthMeters, &d) *
                          (height / (2000 * lens.focusMeters));
    const double result = std::scalbn(pixels, a + b + c - d);
    if (!std::isfinite(result))
        throw std::overflow_error("Lens blur diameter exceeds double precision range");
    return result;
}
} // namespace meridian
