#pragma once
#include <compare>

namespace meridian {
enum class BoxFace { NegativeX, PositiveX, NegativeY, PositiveY, NegativeZ, PositiveZ };

struct BoxTaper {
    BoxFace face = BoxFace::PositiveY;
    float scale = 1;
    auto operator<=>(const BoxTaper&) const = default;
};

inline constexpr float minimumBoxScale = .05f;
constexpr bool validBoxTaper(BoxTaper taper) {
    return taper.face >= BoxFace::NegativeX && taper.face <= BoxFace::PositiveZ &&
           taper.scale >= minimumBoxScale && taper.scale <= 1;
}
} // namespace meridian
