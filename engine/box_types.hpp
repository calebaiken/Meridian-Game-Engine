#pragma once
#include <compare>

namespace meridian {
enum class BoxFace { NegativeX, PositiveX, NegativeY, PositiveY, NegativeZ, PositiveZ };

struct BoxTaper {
    BoxFace face = BoxFace::PositiveY;
    float scale = 1;
    auto operator<=>(const BoxTaper&) const = default;
};

struct BoxBevel {
    float radius = 0; // Metres before applying the taper. Zero retains sharp corners.
    int segments = 3; // Steps over each 45-degree half of a rounded edge.
    auto operator<=>(const BoxBevel&) const = default;
};

inline constexpr float maxBevelFraction = .49f;
inline constexpr float maxBevelRadius = 49'000.f;
inline constexpr int maxBevelSegments = 8;
constexpr bool validBoxBevel(BoxBevel bevel) {
    return bevel.radius >= 0 && bevel.radius <= maxBevelRadius && bevel.segments >= 1 &&
           bevel.segments <= maxBevelSegments;
}

inline constexpr float minimumBoxScale = .05f;
constexpr bool validBoxTaper(BoxTaper taper) {
    return taper.face >= BoxFace::NegativeX && taper.face <= BoxFace::PositiveZ &&
           taper.scale >= minimumBoxScale && taper.scale <= 1;
}
} // namespace meridian
