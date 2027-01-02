#include "engine/physics.hpp"
#include "engine/collision.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <utility>

namespace meridian {
using namespace dynamics;
namespace {
std::optional<Contact> measure(const State& a, const State& b, int dim) {
    // Callers order the states by entity ID so all normal directions match
    // the solver and Runtime. Measuring geometry never applies an impulse.
    for (int i = 0; i < dim; ++i)
        if (std::abs(a.position[i] - b.position[i]) > a.extent[i] + b.extent[i] + contactSlop)
            return {};
    Patch patch;
    if (!manifold(a, b, dim, patch))
        return {};
    return Contact{a.id,
                   b.id,
                   patch.normal.floats(),
                   float(patch.depth),
                   patch.center.floats(),
                   uint32_t(patch.count),
                   0,
                   a.sensor || b.sensor};
}

struct Interval {
    double left, right, angularPadding;
    uint32_t index, nextMobile;
};
struct Point {
    V armA, armB;
    double target = 0, normalMass = 0, tangentMass = 0;
    double normalImpulse = 0, uImpulse = 0, vImpulse = 0;
};
struct Constraint {
    uint32_t a = 0, b = 0;
    int count = 0;
    size_t first = 0;
    V n, u, v, center, ra, rb;
    double depth = 0, initial = 0, mu = 0, target = 0, normalMass = 0;
};
// Tick-local access through stable scene indices. Do not enlarge each
// collision State or retain a scene reference in the reusable workspace.
struct Gravity {
    std::span<const Entity> entities;
    V acceleration;
    bool positive = false, negative = false, neutral = false;
    double scale(const State& a) const { return a.invMass ? entities[a.index].gravityScale : 0.; }
};
V relative(const State& a, const State& b, V ra, V rb) {
    return b.speedAt(rb) - a.speedAt(ra);
}
// Change in relative contact velocity due to a unit world-space impulse.
V response(const State& a, const State& b, V ra, V rb, V direction) {
    return direction * (a.invMass + b.invMass) + cross(a.angularDelta(cross(ra, direction)), ra) +
           cross(b.angularDelta(cross(rb, direction)), rb);
}
void impulse(State& a, State& b, V ra, V rb, V j) {
    a.kick(ra, -j);
    b.kick(rb, j);
}
void resolvePoint(State& a, State& b, const Constraint& c, Point& p) {
    V dv = relative(a, b, p.armA, p.armB);
    double j = std::max(-p.normalImpulse, (p.target - dot(dv, c.n)) * p.normalMass);
    p.normalImpulse += j;
    if (j != 0)
        impulse(a, b, p.armA, p.armB, c.n * j);
    if (!c.mu)
        return;
    // Only a nonzero normal impulse could have changed point velocities.
    if (j != 0)
        dv = relative(a, b, p.armA, p.armB);
    const double u = dot(dv, c.u), v = dot(dv, c.v);
    double ju = p.uImpulse - p.tangentMass * u;
    double jv = p.vImpulse - p.tangentMass * v;
    const double bound = p.normalImpulse * c.mu, size2 = ju * ju + jv * jv;
    if (size2 > bound * bound) {
        double k = bound / std::sqrt(size2);
        ju *= k;
        jv *= k;
    }
    V jt = c.u * (ju - p.uImpulse) + c.v * (jv - p.vImpulse);
    impulse(a, b, p.armA, p.armB, jt);
    p.uImpulse = ju;
    p.vImpulse = jv;
}
void resolve(State& a, State& b, const Constraint& c, Point* points, bool reverse) {
    // First solve the shared mode of the contact patch. An equal load on
    // each vertex is equivalent to a single impulse through its centroid.
    // It supports centered boxes without inducing a spurious first-corner spin.
    if (c.count > 1) {
        double impulsePerPoint = (c.target - dot(relative(a, b, c.ra, c.rb), c.n)) * c.normalMass / c.count;
        if (impulsePerPoint < 0)
            for (int k = 0; k < c.count; ++k)
                impulsePerPoint = std::max(impulsePerPoint, -points[k].normalImpulse);
        if (impulsePerPoint != 0) {
            impulse(a, b, c.ra, c.rb, c.n * (impulsePerPoint * c.count));
            for (int k = 0; k < c.count; ++k)
                points[k].normalImpulse += impulsePerPoint;
        }
    }
    for (int k = 0; k < c.count; ++k)
        resolvePoint(a, b, c, points[reverse ? c.count - k - 1 : k]);
    // Split positional correction from velocity to avoid added kinetic energy.
    const double remaining = c.depth - (dot(b.position - a.position, c.n) - c.initial);
    if (remaining > 1e-10) {
        V shift = c.n * (remaining / (a.invMass + b.invMass));
        a.position -= shift * a.invMass;
        b.position += shift * b.invMass;
    }
}
} // namespace

struct Physics::Workspace {
    std::vector<State> bodies;
    std::vector<Interval> ranges;
    std::vector<Point> points;
    std::vector<Constraint> contacts;
    struct Crossing {
        uint32_t a, b;
        double time;
    };
    std::vector<Crossing> crossings;
    struct Support {
        uint32_t top, base;
        size_t constraint;
        double height, speed = 0, load = 0;
        V firstMoment{};
    };
    std::vector<Support> supports;
    std::vector<size_t> parent;
    int dim = 3, sweep = 0;
    V orderGravity;
    double tick = 0;

    // Sweep sorted intervals along the widest center spread. A stationary
    // interval jumps past other stationary entries. A nonzero horizon expands
    // all bounds by relative translation and the maximum support growth
    // due to rotation before time-of-impact tests.
    template <class F> void pairs(double horizon, F visit) {
        ranges.resize(bodies.size());
        for (uint32_t i = 0; i < bodies.size(); ++i) {
            const State& a = bodies[i];
            const double x = a.position[sweep], radius = a.extent[sweep];
            if (horizon == 0 || a.kind == Body::Static) {
                ranges[i] = {x - radius, x + radius, 0, i, 0};
                continue;
            }
            const double padding = a.sweepPadding(horizon, dim);
            const double end = x + a.velocity[sweep] * horizon, r = radius + padding;
            ranges[i] = {std::min(x, end) - r, std::max(x, end) + r, padding, i, 0};
        }
        const auto earlier = [&](const Interval& x, const Interval& y) {
            if (x.left != y.left)
                return x.left < y.left;
            auto& a = bodies[x.index];
            auto& b = bodies[y.index];
            double h1 = dot(a.position, orderGravity), h2 = dot(b.position, orderGravity);
            if (h1 != h2)
                return h1 > h2;
            return a.id < b.id;
        };
        if (!std::is_sorted(ranges.begin(), ranges.end(), earlier))
            std::sort(ranges.begin(), ranges.end(), earlier);
        auto size = uint32_t(ranges.size()), next = size;
        for (uint32_t i = size; i > 0; --i) {
            ranges[i - 1].nextMobile = next;
            if (bodies[ranges[i - 1].index].kind != Body::Static)
                next = i - 1;
        }
        for (uint32_t i = 0; i < size; ++i) {
            auto& x = ranges[i];
            auto& a = bodies[x.index];
            const bool fixed = a.kind == Body::Static;
            for (uint32_t j = fixed ? x.nextMobile : i + 1; j < size;
                 j = fixed ? ranges[j].nextMobile : j + 1) {
                auto& y = ranges[j];
                if (y.left > x.right + contactSlop)
                    break;
                auto& b = bodies[y.index];
                bool reject = false;
                for (int k = 0; k < dim; ++k)
                    if (k != sweep) {
                        double offset = b.position[k] - a.position[k], span = a.extent[k] + b.extent[k] +
                                                                              contactSlop + x.angularPadding +
                                                                              y.angularPadding;
                        if (std::abs(offset) <= span)
                            continue;
                        if (horizon == 0 ||
                            sign(offset) * (offset + horizon * (b.velocity[k] - a.velocity[k])) > span) {
                            reject = true;
                            break;
                        }
                    }
                if (!reject && collisionAllowed(a, b)) {
                    if (a.id < b.id)
                        visit(x.index, y.index);
                    else
                        visit(y.index, x.index);
                }
            }
        }
    }

    void prepare(uint32_t i, uint32_t j, const Patch& patch, const Gravity& gravity) {
        const State& a = bodies[i];
        const State& b = bodies[j];
        auto& c = contacts.emplace_back();
        c.a = i;
        c.b = j;
        c.count = patch.count;
        c.first = points.size();
        c.n = patch.normal;
        c.center = patch.center;
        c.depth = patch.depth;
        c.initial = dot(b.position - a.position, c.n);
        c.ra = c.center - a.position;
        c.rb = c.center - b.position;
        if (!a.invMass && !b.invMass)
            return;
        c.u = dim == 2 ? V{-c.n.y, c.n.x, 0} : unit(cross(c.n, std::abs(c.n.y) < .9 ? axis(1) : axis(0)));
        c.v = dim == 3 ? cross(c.n, c.u) : V{};
        c.mu = std::sqrt(std::max(0., a.friction * b.friction));
        c.normalMass = 1 / dot(c.n, response(a, b, c.ra, c.rb, c.n));
        const double rebound = std::clamp(std::max(a.restitution, b.restitution), 0., 1.);
        // Match the locked solver. Bound both an individual gravity kick
        // against a support and the relative kick for opposing weights.
        const double sa = gravity.scale(a), sb = gravity.scale(b);
        const double scale = std::max({std::abs(sa), std::abs(sb), std::abs(sa - sb)});
        const double threshold =
            std::max(1e-5, 1.5 * tick * std::abs(dot(gravity.acceleration, c.n)) * scale);
        for (int k = 0; k < c.count; ++k) {
            Point& p = points.emplace_back();
            p.armA = patch.points[k] - a.position;
            p.armB = patch.points[k] - b.position;
            // Use the uncompressed contact arms for round shapes. Projecting
            // both arms onto the overlap midpoint changes the rolling radius.
            if (a.round || b.round) {
                p.armA += c.n * (.5 * c.depth);
                p.armB -= c.n * (.5 * c.depth);
            }
            auto effective = [&](V v) { return response(a, b, p.armA, p.armB, v); };
            double closing = -dot(c.n, relative(a, b, p.armA, p.armB));
            p.target = closing > threshold ? rebound * closing : 0;
            c.target += p.target / c.count;
            p.normalMass = 1 / dot(c.n, effective(c.n));
            if (c.mu > 0) {
                V tu = effective(c.u);
                double x = dot(c.u, tu);
                if (dim == 2)
                    p.tangentMass = 1 / x;
                else {
                    // A scalar projected step makes the sliding impulse
                    // antiparallel to the residual slip at convergence. The
                    // reciprocal largest eigenvalue is invariant under a
                    // change of basis in the contact plane. Projecting a
                    // matrix-preconditioned step onto a circle biases slip.
                    double y = dot(c.v, tu), z = dot(c.v, effective(c.v));
                    p.tangentMass = 2 / (x + z + std::sqrt((x - z) * (x - z) + 4 * y * y));
                }
            }
        }
    }

    // Find nonnegative contact loads whose resultant passes through 'target'.
    // Use barycentric coordinates in a fan of the convex clipped patch. A
    // point beyond a supporting edge must remain free to tip.
    bool pressure(const Constraint& c, V target, std::array<double, 8>& weights) const {
        weights.fill(0);
        if (norm2(cross(c.center - target, c.n)) <= 1e-22) {
            std::fill_n(weights.begin(), c.count, 1. / c.count);
            return true;
        }
        const V fromA = target - bodies[c.a].position;
        const V first = points[c.first].armA;
        const V delta = fromA - first;
        if (c.count == 1) {
            if (norm2(cross(delta, c.n)) > 1e-22)
                return false;
            weights[0] = 1;
            return true;
        }
        const V side = points[c.first + 1].armA - first;
        if (c.count == 2) {
            const V tangent = side - c.n * dot(side, c.n);
            if (norm2(tangent) < 1e-24)
                return false;
            const double u = std::clamp(dot(delta, tangent) / norm2(tangent), 0., 1.);
            if (norm2(cross(delta - side * u, c.n)) > 1e-20)
                return false;
            weights[0] = 1 - u;
            weights[1] = u;
            return true;
        }
        V a = side;
        for (int i = 2; i < c.count; ++i) {
            const V b = points[c.first + i].armA - first;
            const double det = dot(c.n, cross(a, b));
            if (std::abs(det) > 1e-20) {
                const double u = dot(c.n, cross(delta, b)) / det;
                const double v = dot(c.n, cross(a, delta)) / det;
                if (u >= -1e-12 && v >= -1e-12 && u + v <= 1. + 1e-12) {
                    weights[i - 1] = std::clamp(u, 0., 1.);
                    weights[i] = std::clamp(v, 0., 1. - weights[i - 1]);
                    weights[0] = 1 - weights[i - 1] - weights[i];
                    return true;
                }
            }
            a = b;
        }
        return false;
    }
    void seedSupports(const Gravity& gravity, V down, int direction) {
        // Select supporting patches bottom-up. Transfer the load and its
        // first moment down the tree, so a shifted box or a tile boundary
        // does not invent a torque just because its patch centroid moves.
        const double threshold = 1.5 * tick * length(gravity.acceleration);
        std::array<double, 8> weights;
        supports.clear();
        for (size_t k = 0; k < contacts.size(); ++k) {
            auto& c = contacts[k];
            double alignment = dot(c.n, down);
            if (std::abs(alignment) < 1. - 1e-10 || c.target > 0)
                continue;
            uint32_t top = alignment > 0 ? c.a : c.b, base = alignment > 0 ? c.b : c.a;
            auto& body = bodies[top];
            auto& below = bodies[base];
            // A neutral body may pass a load through without adding its
            // own. Opposing weights use the iterative contact response.
            if (!body.invMass || direction * gravity.scale(body) < 0 || !pressure(c, body.position, weights))
                continue;
            if (norm2(body.omega) > 1e-10 || norm2(below.omega) > 1e-10)
                continue;
            supports.push_back({top, base, k, dot(body.position, down)});
        }
        if (supports.empty())
            return;
        std::sort(supports.begin(), supports.end(), [&](const Support& a, const Support& b) {
            if (a.height != b.height)
                return a.height > b.height;
            return a.constraint < b.constraint;
        });
        constexpr size_t none = std::numeric_limits<size_t>::max();
        parent.assign(bodies.size(), none);
        for (size_t k = 0; k < supports.size(); ++k) {
            auto& p = supports[k];
            if (parent[p.top] != none)
                continue;
            auto& a = bodies[p.top];
            auto& b = bodies[p.base];
            if (b.invMass && parent[p.base] == none)
                continue;
            p.speed = b.invMass ? supports[parent[p.base]].speed : dot(b.velocity, down);
            double closing = dot(a.velocity, down) - p.speed;
            if (closing < -1e-9 || closing > threshold * std::abs(gravity.scale(a)))
                continue;
            parent[p.top] = k;
            p.load = std::max(0., closing) / a.invMass;
            p.firstMoment = a.position * p.load;
            auto& c = contacts[p.constraint];
            double depth = c.depth - (dot(bodies[c.b].position - bodies[c.a].position, c.n) - c.initial);
            if (depth > 0)
                a.position -= down * depth;
        }
        for (size_t k = supports.size(); k > 0; --k) {
            auto& p = supports[k - 1];
            if (parent[p.top] != k - 1 || !p.load)
                continue;
            auto& c = contacts[p.constraint];
            const V target = p.firstMoment * (1 / p.load);
            if (!pressure(c, target, weights))
                continue;
            if (parent[p.base] != none) {
                auto& below = supports[parent[p.base]];
                below.load += p.load;
                below.firstMoment += p.firstMoment;
            }
            V ra, rb;
            for (int i = 0; i < c.count; ++i) {
                auto& point = points[c.first + i];
                // A neutral interface can be reached by both directional
                // estimates. Keep its impulse consistent with both kicks.
                point.normalImpulse += p.load * weights[i];
                ra += point.armA * weights[i];
                rb += point.armB * weights[i];
            }
            impulse(bodies[c.a], bodies[c.b], ra, rb, c.n * p.load);
        }
    }

    void solve(std::vector<Contact>& result, int passes, const Gravity& gravity) {
        contacts.clear();
        points.clear();
        pairs(0, [&](uint32_t i, uint32_t j) {
            if (bodies[i].sensor || bodies[j].sensor) {
                if (auto hit = measure(bodies[i], bodies[j], dim))
                    result.push_back(*hit);
                return;
            }
            Patch patch;
            if (manifold(bodies[i], bodies[j], dim, patch))
                prepare(i, j, patch, gravity);
        });
        if (contacts.empty())
            return;
        if (contacts.size() >= 2 && norm2(gravity.acceleration) >= 1e-18) {
            const V down = unit(gravity.acceleration);
            if (gravity.positive)
                seedSupports(gravity, down, 1);
            if (gravity.negative)
                seedSupports(gravity, -down, -1);
        }
        for (int pass = 0; pass < passes; ++pass) {
            for (auto& c : contacts) {
                auto& a = bodies[c.a];
                auto& b = bodies[c.b];
                if (a.invMass || b.invMass)
                    resolve(a, b, c, points.data() + c.first, (pass & 1) != 0);
            }
        }
        for (auto& c : contacts) {
            auto& a = bodies[c.a];
            auto& b = bodies[c.b];
            double normal = 0;
            if (a.invMass || b.invMass)
                for (int k = 0; k < c.count; ++k)
                    normal += points[c.first + k].normalImpulse;
            result.push_back({a.id, b.id, c.n.floats(), float(c.depth), c.center.floats(), uint32_t(c.count),
                              float(normal)});
        }
    }

    void drift(double dt) {
        // Free spin depends on orientation and angular velocity alone.
        // Translation and spin can share one traversal between solves.
        for (auto& a : bodies) {
            if (a.kind == Body::Static)
                continue;
            a.position += a.velocity * dt;
            a.driftSpin(dt, dim);
        }
    }
    bool continuousStep(std::vector<Contact>& result, int passes, double dt, PhysicsStats& stats,
                        const Gravity& gravity) {
        // First resolve touching contacts. Advance both translation and spin
        // to each candidate time, then re-test at the advanced orientation.
        // Only the remaining interval uses the new post-contact velocities.
        solve(result, passes, gravity);
        double remaining = dt;
        while (remaining > 0) {
            double earliest = miss, solidLimit = miss, sensorLimit = miss;
            crossings.clear();
            pairs(remaining, [&](uint32_t i, uint32_t j) {
                const auto& a = bodies[i];
                const auto& b = bodies[j];
                double time;
                if (a.turningBox() || b.turningBox()) {
                    if (stats.angularSweeps < std::numeric_limits<uint32_t>::max())
                        ++stats.angularSweeps;
                    auto outcome = angularImpact(a, b, dim, remaining);
                    if (outcome.limited) {
                        auto& limit =
                            a.sensor || b.sensor || (!a.invMass && !b.invMass) ? sensorLimit : solidLimit;
                        limit = std::min(limit, outcome.time);
                        return;
                    }
                    time = outcome.time;
                } else
                    time = impactTime(a, b, dim, remaining);
                if (time == miss)
                    return;
                if (a.sensor || b.sensor)
                    crossings.push_back({i, j, time});
                else
                    earliest = std::min(earliest, time);
            });
            if (earliest != miss && earliest <= solidLimit && stats.sweepEvents >= 64) {
                stats.sweepLimit = true;
                return false;
            }
            // Observe only the path actually travelled before the next
            // collision. A wall can block or deflect a later crossing.
            // Sensor hits consume neither simulation time nor impact slots.
            const bool hold = solidLimit < earliest && solidLimit < remaining;
            const double travel = std::min({remaining, earliest, solidLimit});
            // A sensor's uncertainty is diagnostic only. For an unresolved
            // solid, advance no further than the time proved safe. An earlier
            // collision invalidates later predictions, including limits.
            stats.angularSweepLimit |= hold || sensorLimit < travel;
            for (const auto& x : crossings) {
                if (x.time >= travel)
                    continue; // The endpoint is checked by solve().
                if (auto hit =
                        measure(poseAt(bodies[x.a], x.time, dim), poseAt(bodies[x.b], x.time, dim), dim))
                    result.push_back(*hit);
            }
            if (hold && travel <= 0)
                return false;
            drift(travel);
            remaining -= travel;
            solve(result, passes, gravity);
            if (hold)
                return false;
            if (earliest != miss)
                ++stats.sweepEvents;
        }
        return true;
    }
};

Physics::Physics() = default;
Physics::~Physics() = default;
Physics::Physics(Physics&&) noexcept = default;
Physics& Physics::operator=(Physics&&) noexcept = default;
Physics::Physics(const Physics& p)
    : contacts(p.contacts), stats(p.stats), remainder_(p.remainder_), clock_(p.clock_) {
}
Physics& Physics::operator=(const Physics& p) {
    if (this != &p) {
        contacts = p.contacts;
        stats = p.stats;
        remainder_ = p.remainder_;
        clock_ = p.clock_;
        proxies_.clear();
        loads_.clear();
        workspace_.reset();
    }
    return *this;
}

std::optional<Contact> Physics::overlap(const Entity& a, const Entity& b, int dim) {
    const State sa(a, 0, dim), sb(b, 0, dim);
    return a.id < b.id ? measure(sa, sb, dim) : measure(sb, sa, dim);
}

void Physics::rigidStep(Scene& scene, int dim, double dt) {
    if (!workspace_)
        workspace_ = std::make_unique<Workspace>();
    auto& w = *workspace_;
    auto& settings = scene.physics;
    w.bodies.clear();
    w.dim = dim;
    w.tick = dt;
    Gravity gravity{scene.entities, xyz(settings.gravity, dim)};
    const double drag = std::exp(-std::max(0.f, settings.damping) * dt);
    const double spinDrag = std::exp(-std::max(0.f, settings.angularDamping) * dt);
    const int limit = std::clamp(settings.maxSubsteps, 1, 128);
    const int passes = std::clamp(settings.iterations, 1, 64);
    double increments = 1;
    V lo, hi;
    bool haveSolid = false;
    for (uint32_t idx = 0; idx < scene.entities.size(); ++idx) {
        const auto& e = scene.entities[idx];
        if (e.body == Body::None || !e.enabled)
            continue;
        State& a = w.bodies.emplace_back(e, idx, dim);
        if (a.invMass) {
            a.velocity = (a.velocity + gravity.acceleration * e.gravityScale * dt) * drag;
            a.omega = a.omega * spinDrag;
        }
        if (a.sensor)
            continue; // Independent motion must not drive solid integration.
        if (a.invMass) {
            gravity.positive |= e.gravityScale > 0;
            gravity.negative |= e.gravityScale < 0;
            gravity.neutral |= e.gravityScale == 0;
        }
        if (!haveSolid) {
            lo = hi = a.position;
            haveSolid = true;
        }
        for (int i = 0; i < dim; ++i) {
            lo[i] = std::min(lo[i], a.position[i]);
            hi[i] = std::max(hi[i], a.position[i]);
        }
        // Static geometry contributes to the sweep axis but never travels.
        if (a.kind == Body::Static)
            continue;
        if (!settings.continuous) {
            const V speed = a.basis.local(a.velocity);
            for (int i = 0; i < dim; ++i)
                increments = std::max(increments, std::abs(speed[i]) * dt / std::max(.9 * a.half[i], 1e-9));
        }
        if (!a.round && norm2(a.omega) > 0) {
            // Bound corner arc length as well as angular change in radians.
            double shortest = std::min(a.half.x, a.half.y);
            if (dim == 3)
                shortest = std::min(shortest, a.half.z);
            double angle = length(a.omega) * dt;
            increments =
                std::max(increments, angle * std::max(5., length(a.half) / std::max(shortest * .75, 1e-9)));
        }
    }
    // Preserve the reference order for a uniform reversal or a wholly
    // weightless world. Mixed signs use the authored axis as a tie break.
    w.orderGravity = gravity.acceleration;
    if (!gravity.positive && gravity.negative)
        w.orderGravity = -w.orderGravity;
    else if (!gravity.positive && gravity.neutral)
        w.orderGravity = {};
    w.sweep = 0;
    for (int i = 1; i < dim; ++i)
        if (hi[i] - lo[i] > hi[w.sweep] - lo[w.sweep])
            w.sweep = i;
    stats.substepLimit = increments > limit;
    stats.substeps = uint32_t(std::ceil(std::min(increments, double(limit))));
    double interval = dt / stats.substeps;
    for (uint32_t i = 0; i < stats.substeps; ++i) {
        if (settings.continuous) {
            if (!w.continuousStep(contacts, passes, interval, stats, gravity))
                break;
        } else {
            w.drift(interval);
            w.solve(contacts, passes, gravity);
        }
    }
    for (const auto& a : w.bodies) {
        stats.spinLimit |= a.spinLimit;
        a.commit(scene.entities[a.index], dim);
    }
}
namespace {
bool kickEntity(Scene& scene, uint32_t id, V linear, V angular, std::optional<Vec3> point, bool spin) {
    auto* e = find(scene, id);
    if (!e || !e->enabled || e->body != Body::Dynamic || !(e->mass > 0) || (spin && !e->rotateBody))
        return false;
    if (!linear.representable() || !angular.representable() || (point && !xyz(*point).representable()))
        return false;
    int dim = scene.dimension == Dimension::Space ? 3 : 2;
    State a(*e, 0, dim);
    if (dim == 2) {
        linear.z = 0;
        angular.x = angular.y = 0;
    }
    a.kick(point ? xyz(*point, dim) - a.position : V{}, linear);
    a.omega += a.angularDelta(angular);
    if (!a.velocity.representable() || !(a.omega * (1 / rad)).representable())
        return false;
    a.writeVelocity(*e, dim);
    return true;
}
} // namespace
bool Physics::applyImpulse(Scene& s, uint32_t id, Vec3 j, std::optional<Vec3> point) const {
    return kickEntity(s, id, xyz(j), {}, point, false);
}
bool Physics::applyForce(Scene& s, uint32_t id, Vec3 force, float seconds, std::optional<Vec3> point) const {
    return seconds > 0 && kickEntity(s, id, xyz(force) * seconds, {}, point, false);
}
bool Physics::applyAngularImpulse(Scene& s, uint32_t id, Vec3 impulse) const {
    return kickEntity(s, id, {}, xyz(impulse), {}, true);
}
bool Physics::applyTorque(Scene& s, uint32_t id, Vec3 torque, float seconds) const {
    return seconds > 0 && kickEntity(s, id, {}, xyz(torque) * seconds, {}, true);
}
} // namespace meridian
