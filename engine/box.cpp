#include "engine/box.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace meridian {
namespace {
struct Profile {
    int axis;
    float scale;
    double sign;
    double slope;
    double width;

    Vec3 corner(Vec3 position) const {
        // Move all UV copies and the editor outline by the same operation.
        if (sign * position[axis] > 0)
            for (int i = 0; i < 3; ++i)
                if (i != axis)
                    position[i] *= scale;
        return position;
    }
};

Profile profile(BoxTaper taper) {
    const int face = static_cast<int>(taper.face);
    if (!validBoxTaper(taper))
        throw std::invalid_argument("Box taper requires a valid face and a scale from 0.05 to 1");
    const double sign = face % 2 ? 1. : -1.;
    // At axial coordinate a, the transverse half-width is width - slope*a.
    return {face / 2, taper.scale, sign, sign * (1. - taper.scale) * .5, (1. + taper.scale) * .25};
}

// Each addition leaves its exact rounding residual in the lower components.
// The largest component supplies the sign even after severe cancellation.
// At most one component per input term is needed. Keep precise FP semantics.
template <int Capacity> struct Sum {
    double components[Capacity];
    int count = 0;

    void add(double term) {
        if (term == 0)
            return;
        int kept = 0;
        for (int i = 0; i < count; ++i) {
            const double next = components[i];
            const double total = term + next;
            const double part = total - term;
            const double residual = (term - (total - part)) + (next - part);
            if (residual != 0)
                components[kept++] = residual;
            term = total;
        }
        if (term != 0)
            components[kept++] = term;
        count = kept;
    }
    double value() const { return count ? components[count - 1] : 0.; }
};

struct Crossing {
    // Each product of a binary32 coordinate and a taper coefficient fits
    // exactly in binary64. Retain the terms for resolving close crossings.
    double gap[3], motion[2];
    int face;
    double time = 0;
    double rate() const { return motion[0] + motion[1]; }
};

// Compare gapA/rateA with gapB/rateB. The threshold only chooses a method,
// never a geometric tolerance. A distant box can have equal rounded times
// on opposite faces. An almost parallel ray can miss by less than one ULP.
double order(const Crossing& a, const Crossing& b) {
    const double difference = a.time - b.time;
    constexpr double rounding = 8 * std::numeric_limits<double>::epsilon();
    if (std::abs(difference) > rounding * std::max(std::abs(a.time), std::abs(b.time)))
        return difference;
    if (a.time == 0 && b.time == 0)
        return 0;
    Sum<24> determinant; // Two products of 3 by 2 terms, each with one residual.
    auto product = [&](const Crossing& numerator, const Crossing& denominator, double sign) {
        for (double x : numerator.gap)
            for (double y : denominator.motion) {
                if (x == 0 || y == 0)
                    continue;
                const double p = x * y;
                determinant.add(sign * p);
                determinant.add(sign * std::fma(x, y, -p));
            }
    };
    product(a, b, 1);
    product(b, a, -1);
    return (a.rate() < 0) == (b.rate() < 0) ? determinant.value() : -determinant.value();
}
} // namespace

Mesh taperedBox(BoxTaper taper) {
    const auto p = profile(taper);
    auto mesh = primitive(Shape::Box, 0);
    if (taper.scale == 1)
        return mesh;
    for (auto& v : mesh.vertices) {
        v.position = p.corner(v.position);
        if (v.normal[p.axis] == 0)
            v.normal[p.axis] = float(p.slope);
        v.tangent = {}; // generateTangents accumulates into the input frame.
    }
    generateTangents(mesh);
    return mesh;
}

std::array<Vec3, 4> boxFaceCorners(BoxTaper taper, BoxFace face) {
    const auto p = profile(taper);
    constexpr float h = .5f;
    // Centered UV coordinates follow the charts in primitive(Shape::Box, 0).
    const auto at = [&](float u, float v) {
        switch (face) {
        case BoxFace::NegativeX:
            return p.corner({-h, -v, -u});
        case BoxFace::PositiveX:
            return p.corner({h, -v, u});
        case BoxFace::NegativeY:
            return p.corner({u, -h, v});
        case BoxFace::PositiveY:
            return p.corner({u, h, -v});
        case BoxFace::NegativeZ:
            return p.corner({u, -v, -h});
        case BoxFace::PositiveZ:
            return p.corner({-u, -v, h});
        }
        throw std::invalid_argument("Invalid box face");
    };
    return {at(-h, -h), at(h, -h), at(h, h), at(-h, h)};
}

std::optional<BoxFace> boxFaceHit(BoxTaper taper, Vec3 origin, Vec3 direction) {
    double parameter;
    return boxFaceHit(taper, origin, direction, parameter);
}

std::optional<BoxFace> boxFaceHit(BoxTaper taper, Vec3 origin, Vec3 direction, double& parameter) {
    const auto p = profile(taper);
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(origin[i]) || !std::isfinite(direction[i]))
            return {};
    if (direction == Vec3{})
        return {};

    // Clip the original ray. Translating its origin before testing a plane
    // can erase a tiny drift away from an otherwise coplanar boundary.
    std::optional<Crossing> enter, leave;
    int coplanar = 6;
    for (int face = 0; face < 6; ++face) {
        const int i = face / 2;
        const double sign = face % 2 ? 1. : -1.;
        const double slope = i == p.axis ? 0. : p.slope;
        const double width = i == p.axis ? .5 : p.width;
        Crossing plane{{width, -sign * origin[i], -slope * origin[p.axis]},
                       {sign * direction[i], slope * direction[p.axis]},
                       face};
        Sum<3> gap;
        for (double term : plane.gap)
            gap.add(term);
        const double slack = gap.value(), rate = plane.rate();
        if (rate == 0) {
            if (slack < 0)
                return {};
            if (slack == 0)
                coplanar = std::min(coplanar, face);
            continue;
        }
        plane.time = slack / rate;
        if (rate < 0) {
            if (!enter || order(plane, *enter) > 0)
                enter = plane;
        } else if (!leave || order(plane, *leave) < 0)
            leave = plane;
    }
    if (!enter || !leave || leave->time < 0)
        return {};
    const auto separation = order(*enter, *leave);
    if (separation > 0)
        return {};

    if (enter->time < 0 && leave->time > 0 && coplanar < 6) {
        parameter = 0;
        return static_cast<BoxFace>(coplanar);
    }
    const auto& hit = enter->time >= 0 ? *enter : *leave;
    const int face = separation == 0 ? std::min(enter->face, leave->face) : hit.face;
    parameter = std::abs(hit.time);
    return static_cast<BoxFace>(std::min(face, coplanar));
}
} // namespace meridian
