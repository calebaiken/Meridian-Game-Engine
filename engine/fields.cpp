#include "engine/fields.hpp"
#include "engine/rigid_body.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace meridian {
namespace {
using dynamics::V;
using dynamics::xyz;

int axes(Dimension dimension) {
    switch (dimension) {
    case Dimension::Space:
        return 3;
    case Dimension::Flat:
    case Dimension::Layered:
        return 2;
    default:
        throw std::invalid_argument("Invalid field dimension");
    }
}

void checkTick(double time, double dt) {
    if (!(time >= 0 && std::isfinite(time) && dt > 0 && dt <= 1))
        throw std::invalid_argument("Fields require finite nonnegative time and a tick in (0, 1] seconds");
}

void checkField(const ForceField& f, int dim) {
    if (!f.id || f.id > 0x7fffffffu || f.mask > 0x7fffffffu)
        throw std::invalid_argument("Invalid field ID or layer mask");
    for (int i = 0; i < 3; ++i)
        if (!(std::abs(f.center[i]) <= 1e6f && std::abs(f.direction[i]) <= 1e6f))
            throw std::invalid_argument("Invalid field center or direction");
    if (!(f.radius >= .0001f && f.radius <= 1e6f && f.feather >= 0 && f.feather <= f.radius &&
          f.softening >= .0001f && f.softening <= 1e6f))
        throw std::invalid_argument("Invalid field radius, feather or softening");
    if (!(std::abs(f.strength) <= 1e12f && f.accelerationLimit > 0 &&
          f.accelerationLimit <= maxFieldAcceleration && f.response > 0 && f.response <= 1000 &&
          f.speedLimit > 0 && f.speedLimit <= 1e6f))
        throw std::invalid_argument("Invalid field strength, acceleration limit, response or speed limit");
    if (!(f.start >= 0 && f.start <= 1e6f && f.rise >= 0 && f.rise <= 1e6f && f.propagationSpeed >= 0 &&
          f.propagationSpeed <= 1e9f))
        throw std::invalid_argument("Invalid field start, rise or propagation speed");
    switch (f.kind) {
    case FieldKind::InverseSquare:
    case FieldKind::Radial:
        break;
    case FieldKind::Vortex:
        if (dim == 2)
            break; // Planar spin always uses the positive Z axis.
        [[fallthrough]];
    case FieldKind::Directional:
        if (norm2(xyz(f.direction, dim)) == 0)
            throw std::invalid_argument("Field direction vanishes in the simulation plane or space");
        break;
    default:
        throw std::invalid_argument("Invalid field kind");
    }
}

// Sorting a bounded array makes the summation order independent of document
// order. Validate every ID before touching velocities, even for disabled fields.
using Order = std::array<const ForceField*, maxFields>;
void checkedOrder(Order& order, std::span<const ForceField> fields, int dim) {
    if (fields.size() > maxFields)
        throw std::invalid_argument("A scene can contain at most 64 fields");
    for (std::size_t i = 0; i < fields.size(); ++i) {
        checkField(fields[i], dim);
        order[i] = &fields[i];
    }
    const auto end = order.begin() + fields.size();
    std::sort(order.begin(), end, [](auto a, auto b) { return a->id < b->id; });
    for (std::size_t i = 1; i < fields.size(); ++i)
        if (order[i - 1]->id == order[i]->id)
            throw std::invalid_argument("Duplicate field ID");
}

double smooth(double u) {
    return u * u * (3 - 2 * u);
}

// Exact integral of a delayed smoothstep at a fixed sample point. Integrate
// just the ramp by Simpson's rule (exact for a cubic), then add the plateau.
// Using durations avoids subtracting almost equal antiderivatives.
double temporalWeight(const ForceField& f, double distance, double time, double dt) {
    const double onset = f.start + (f.propagationSpeed > 0 ? distance / f.propagationSpeed : 0);
    if (time < onset && time + dt <= onset)
        return 0;
    const double elapsed = time - onset;
    if (elapsed >= f.rise)
        return 1;
    const double available = std::max(0., dt + std::min(elapsed, 0.));
    if (f.rise == 0)
        return available / dt;
    const double offset = std::max(0., elapsed);
    const double ramp = std::min(available, f.rise - offset);
    const double u = offset / f.rise, v = (offset + ramp) / f.rise;
    const double mean = (smooth(u) + 4 * smooth(.5 * (u + v)) + smooth(v)) / 6;
    return std::clamp(((available - ramp) + mean * ramp) / dt, 0., 1.);
}

// A normalized diagonal can round just above unit length. Apply the bound
// even there, but do not report a clip solely due to double roundoff.
bool clipped(double squared, double bound) {
    return squared - bound > 32 * std::numeric_limits<double>::epsilon() * bound;
}

bool cap(V& value, double limit) {
    const double squared = norm2(value), bound = limit * limit;
    if (squared <= bound)
        return false;
    value = value * (limit / std::sqrt(squared));
    return clipped(squared, bound);
}

// One stack-resident batch per fixed tick, shared by all dynamic bodies.
struct Batch {
    struct Source {
        const ForceField* field;
        V axis;
    };
    std::array<Source, maxFields> sources;
    std::size_t count = 0;
    uint32_t mask = 0;
    int dim;
    double time, dt;

    Batch(std::span<const ForceField> fields, int dimensions, double tickStart, double tickLength)
        : dim(dimensions), time(tickStart), dt(tickLength) {
        Order order;
        checkedOrder(order, fields, dim);
        for (std::size_t i = 0; i < fields.size(); ++i) {
            const auto& f = *order[i];
            if (!f.enabled || !f.mask || (f.strength == 0 && f.kind != FieldKind::Vortex) ||
                (time < f.start && time + dt <= f.start))
                continue;
            V axis{0, 0, 1};
            if (f.kind == FieldKind::Directional || (dim == 3 && f.kind == FieldKind::Vortex)) {
                axis = xyz(f.direction, dim);
                axis = axis * (1 / length(axis));
            }
            sources[count++] = {&f, axis};
            mask |= f.mask;
        }
    }

    bool eligible(const Entity& target) const {
        return target.enabled && target.body == Body::Dynamic && (target.category & mask);
    }

    void checkTarget(const Entity& target) const {
        if (eligible(target) &&
            (!xyz(target.position).representable() || !xyz(target.velocity).representable()))
            throw std::invalid_argument("Field target has a non-finite position or velocity");
    }

    void checkTargets(const Scene& scene) const {
        if (count)
            for (const auto& e : scene.entities)
                checkTarget(e);
    }

    FieldSample sample(const Entity& target) const {
        FieldSample result;
        const V position = xyz(target.position, dim), velocity = xyz(target.velocity, dim);
        V acceleration{};
        double relaxation = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const auto& f = *sources[i].field;
            if (!(target.category & f.mask))
                continue;
            const V r = position - xyz(f.center, dim);
            const double d2 = norm2(r);
            if (d2 >= double(f.radius) * f.radius)
                continue;
            const double d = std::sqrt(d2);
            double weight = temporalWeight(f, d, time, dt);
            if (f.feather > 0 && d > double(f.radius) - f.feather)
                weight *= smooth(std::clamp((f.radius - d) / f.feather, 0., 1.));
            if (!(weight > 0))
                continue;
            ++result.contributions;
            V a;
            switch (f.kind) {
            case FieldKind::InverseSquare: {
                const double s2 = d2 + double(f.softening) * f.softening;
                a = r * (-f.strength / (s2 * std::sqrt(s2)));
                break;
            }
            case FieldKind::Radial:
                a = r * (-f.strength / std::max(d, double(f.softening)));
                break;
            case FieldKind::Directional:
                a = sources[i].axis * f.strength;
                break;
            case FieldKind::Vortex: {
                V flow = cross(sources[i].axis, r) * f.strength;
                cap(flow, f.speedLimit);
                const V slip = flow - velocity;
                double rate = f.response;
                const double squared = norm2(slip) * rate * rate;
                const double bound = double(f.accelerationLimit) * f.accelerationLimit;
                if (squared > bound) {
                    rate = f.accelerationLimit / length(slip);
                    result.limited += clipped(squared, bound);
                }
                rate *= weight;
                acceleration += slip * rate;
                relaxation += rate;
                continue;
            }
            }
            result.limited += cap(a, f.accelerationLimit);
            acceleration += a * weight;
        }
        if (!result.contributions)
            return result;
        result.aggregateLimit = cap(acceleration, maxFieldAcceleration);
        // All vortices see the same initial velocity. Solve the combined
        // constant-rate relaxation once to avoid unstable sequential kicks.
        const double x = relaxation * dt;
        const double gain = x > 0 ? -std::expm1(-x) / relaxation : dt;
        result.deltaVelocity = (acceleration * gain).floats();
        return result;
    }
};
} // namespace

void validateFields(std::span<const ForceField> fields, Dimension dimension) {
    Order order;
    checkedOrder(order, fields, axes(dimension));
}

void preflightFields(const Scene& scene, double time, double dt) {
    checkTick(time, dt);
    Batch(scene.fields, axes(scene.dimension), time, dt).checkTargets(scene);
}

FieldSample sampleFields(std::span<const ForceField> fields, Dimension dimension, const Entity& target,
                         double time, double dt) {
    checkTick(time, dt);
    const int dim = axes(dimension);
    if (fields.empty())
        return {};
    const Batch batch(fields, dim, time, dt);
    batch.checkTarget(target);
    return batch.eligible(target) ? batch.sample(target) : FieldSample{};
}

FieldStats applyFields(Scene& scene, double time, double dt) {
    checkTick(time, dt);
    const int dim = axes(scene.dimension);
    if (scene.fields.empty())
        return {};
    const Batch batch(scene.fields, dim, time, dt);
    if (!batch.count)
        return {};
    // Fail before changing any velocities if the host supplied bad data.
    batch.checkTargets(scene);
    FieldStats stats;
    for (auto& e : scene.entities) {
        if (!batch.eligible(e))
            continue;
        const auto sample = batch.sample(e);
        if (!sample.contributions)
            continue;
        ++stats.bodies;
        stats.contributions += sample.contributions;
        stats.limited += sample.limited;
        stats.aggregateLimits += sample.aggregateLimit;
        for (int i = 0; i < dim; ++i)
            e.velocity[i] += sample.deltaVelocity[i];
    }
    return stats;
}
} // namespace meridian
