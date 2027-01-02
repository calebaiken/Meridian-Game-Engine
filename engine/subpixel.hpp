#pragma once
#include <array>
#include <cstddef>
#include <span>
#include <stdexcept>

namespace meridian {
// Sample positions relative to the internal pixel center. Positive X is
// right, positive Y is down. Each tap has weight 1 / sample count.
struct SubpixelSample {
    float x = 0, y = 0;
};

[[nodiscard]] constexpr bool validSubpixelCount(int count) noexcept {
    return count == 1 || count == 4 || count == 8 || count == 16;
}

namespace subpixel_detail {
// One point per axis stratum. Adjacent antipodes cancel exactly on the
// 1/256 pixel lattice. The sets are independent, not progressive prefixes.
using Point = std::array<int, 2>;
template <std::size_t N> consteval auto pattern(std::array<Point, N> points) {
    std::array<SubpixelSample, 2 * N> taps{};
    for (std::size_t i = 0; i < N; ++i) {
        const float x = float(points[i][0]) / 256, y = float(points[i][1]) / 256;
        taps[2 * i] = {x, y};
        taps[2 * i + 1] = {-x, -y};
    }
    return taps;
}

inline constexpr std::array<SubpixelSample, 1> center{};
inline constexpr auto four = pattern(std::array{Point{34, 83}, Point{83, -34}});
inline constexpr auto eight =
    pattern(std::array{Point{18, 100}, Point{39, -6}, Point{87, -81}, Point{106, 57}});
inline constexpr auto sixteen =
    pattern(std::array{Point{12, 89}, Point{26, -39}, Point{39, 26}, Point{55, -104}, Point{77, 113},
                       Point{89, -12}, Point{104, 55}, Point{113, -77}});
} // namespace subpixel_detail

[[nodiscard]] constexpr std::span<const SubpixelSample> sampleSubpixels(int count) {
    switch (count) {
    case 1:
        return subpixel_detail::center;
    case 4:
        return subpixel_detail::four;
    case 8:
        return subpixel_detail::eight;
    case 16:
        return subpixel_detail::sixteen;
    default:
        throw std::invalid_argument("Subpixel sample count must be 1, 4, 8 or 16");
    }
}
} // namespace meridian
