#include "engine/physics.hpp"
#include "engine/rigid_body.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace meridian {
namespace {
constexpr float epsilon = 1e-6f;
constexpr double maxFrame = 0.25;

int dimensions(const Scene& scene) {
    return scene.dimension == Dimension::Space ? 3 : 2;
}
double period(const Scene& scene) {
    return 1.0 / std::clamp(scene.physics.hz, 1, 1000);
}
bool active(const Entity& e) {
    return e.body != Body::None && e.enabled;
}
bool earlierPair(const Contact& a, const Contact& b) {
    return a.a < b.a || (a.a == b.a && a.b < b.b);
}
Vec3 plane(Vec3 v, int dim) {
    if (dim == 2)
        v.z = 0;
    return v;
}
Vec3 difference(Vec3 a, Vec3 b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
float dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
Vec3 scaled(Vec3 v, float k) {
    return {v.x * k, v.y * k, v.z * k};
}
void add(Vec3& p, Vec3 delta, float k) {
    p.x += delta.x * k;
    p.y += delta.y * k;
    p.z += delta.z * k;
}
Vec3 halfSize(const Entity& e, int dim) {
    Vec3 h = scaled(e.size, 0.5f);
    if (e.collider == Collider::Sphere) {
        float r = std::min(h.x, h.y);
        if (dim == 3)
            r = std::min(r, h.z);
        h = {r, r, r};
    }
    return plane(h, dim);
}

struct Surface {
    Vec3 normal{};
    float depth = 0;
};

// A sphere versus a point in relative coordinates. The point can also be a
// second sphere's center if radius is the sum of their radii.
bool radial(Vec3 delta, float radius, Surface& hit) {
    const float d2 = dot(delta, delta);
    if (d2 > (radius + epsilon) * (radius + epsilon))
        return false;
    const float d = std::sqrt(d2);
    hit.normal = d > epsilon ? scaled(delta, 1 / d) : Vec3{1, 0, 0};
    hit.depth = std::max(radius - d, 0.0f);
    return true;
}

bool boxSphere(Vec3 delta, Vec3 half, float radius, int dim, Surface& hit) {
    Vec3 offset{};
    int face = 0;
    float nearest = std::numeric_limits<float>::max();
    for (int i = 0; i < dim; ++i) {
        offset[i] = delta[i] - std::clamp(delta[i], -half[i], half[i]);
        const float distance = half[i] - std::abs(delta[i]);
        if (distance < nearest) {
            nearest = distance;
            face = i;
        }
    }
    if (nearest < -epsilon)
        return radial(offset, radius, hit);
    // Center inside or on the box. Escape by the nearest face, not a zero normal.
    hit.normal[face] = delta[face] >= 0 ? 1.0f : -1.0f;
    hit.depth = std::max(radius + nearest, 0.0f);
    return true;
}

bool boxes(Vec3 delta, Vec3 previous, Vec3 a, Vec3 b, int dim, Surface& hit) {
    int axis = 0, tangent = 0, resting = -1;
    float depth = std::numeric_limits<float>::max();
    for (int i = 0; i < dim; ++i) {
        const float span = a[i] + b[i];
        const float overlap = span - std::abs(delta[i]);
        if (overlap < -epsilon || (overlap <= epsilon && ++tangent > 1))
            return false;
        if (overlap < depth) {
            depth = overlap;
            axis = i;
        }
        // Preserve an existing face contact when crossing a flush tile seam.
        if (std::abs(span - std::abs(previous[i])) <= epsilon && overlap > epsilon)
            resting = i;
    }
    if (resting >= 0) {
        if (depth <= epsilon)
            return false; // No area on the supporting face.
        axis = resting;
    }
    hit.normal[axis] = delta[axis] >= 0 ? 1.0f : -1.0f;
    hit.depth = std::max(a[axis] + b[axis] - std::abs(delta[axis]), 0.0f);
    return true;
}
} // namespace

bool Physics::solvePair(Proxy& a, Proxy& b, int dim, Vec3 gravity, float dt, bool firstPass) {
    Entity& ea = *a.entity;
    Entity& eb = *b.entity;
    const Vec3 delta = plane(difference(eb.position, ea.position), dim);
    for (int i = 0; i < dim; ++i) {
        if (std::abs(delta[i]) > a.half[i] + b.half[i] + epsilon)
            return false;
    }
    if (!collisionAllowed(ea, eb))
        return false;
    if (ea.sensor || eb.sensor) {
        // Observing a pair never anchors an object or requests another pass.
        if (firstPass)
            if (auto contact = overlap(ea, eb, dim))
                contacts.push_back(*contact);
        return false;
    }

    const auto surface = [&](Vec3 offset, Surface& contact) {
        if (ea.collider == Collider::Sphere && eb.collider == Collider::Sphere)
            return radial(offset, a.half.x + b.half.x, contact);
        if (ea.collider == Collider::Sphere) {
            if (!boxSphere(scaled(offset, -1), b.half, a.half.x, dim, contact))
                return false;
            contact.normal = scaled(contact.normal, -1);
            return true;
        }
        if (eb.collider == Collider::Sphere)
            return boxSphere(offset, a.half, b.half.x, dim, contact);
        return boxes(offset, difference(b.previous, a.previous), a.half, b.half, dim, contact);
    };
    Surface hit;
    if (!surface(delta, hit))
        return false;

    const Vec3 n = hit.normal;
    const Vec3 va = a.fixed ? Vec3{} : ea.velocity;
    const Vec3 vb = b.fixed ? Vec3{} : eb.velocity;
    const Vec3 relative = plane(difference(vb, va), dim);
    const float closing = -dot(relative, n);
    // A resting contact can see either body's gravity kick against a
    // support, or both kicks closing the gap under opposed accelerations.
    const float sa = a.inverseMass ? ea.gravityScale : 0.f;
    const float sb = b.inverseMass ? eb.gravityScale : 0.f;
    const float scale = std::max({std::abs(sa), std::abs(sb), std::abs(sa - sb)});
    float restitution = closing > 1.5f * std::abs(dot(gravity, n)) * scale * dt
                            ? std::clamp(std::max(ea.restitution, eb.restitution), 0.0f, 1.0f)
                            : 0.0f;
    float invA = a.inverseMass, invB = b.inverseMass;
    // Hold an anchored body fixed in the normal direction. Its reaction
    // impulse belongs to its supporting contact, even though its velocity
    // does not change. Tangential friction still uses the original masses.
    std::size_t* anchor = nullptr;
    std::size_t below = 0;
    uint8_t pressure = 0;
    for (int i = 0; i < dim; ++i) {
        if (std::abs(n[i]) != 1 || gravity[i] == 0)
            continue;
        // The sweep can visit an upper layer before its support. A heavy
        // layer's gravity kick can exceed the local cutoff of a light or
        // weightless layer. Pass it on only through an existing interface
        // whose normal motion came entirely from this tick's gravity.
        const auto bit = uint8_t(1u << i);
        Surface previous;
        if (closing > epsilon && ((a.gravityMotion | b.gravityMotion) & bit) &&
            (va[i] == 0 || (a.gravityMotion & bit)) && (vb[i] == 0 || (b.gravityMotion & bit)) &&
            surface(plane(difference(b.previous, a.previous), dim), previous) && previous.normal[i] == n[i]) {
            pressure = bit;
            restitution = 0;
        }
        // With opposing weights neither body is a guaranteed base. Let
        // the ordinary two-mass solve decide whether the pair lifts off.
        if ((sa < 0 && sb > 0) || (sa > 0 && sb < 0))
            break;
        bool above = gravity[i] * n[i] > 0;
        if (sa < 0 || sb < 0)
            above = !above;
        else if (!sa && !sb)
            above = !b.inverseMass || b.support[i];
        Proxy& top = above ? a : b;
        const Proxy& bottom = above ? b : a;
        if (top.inverseMass && (!bottom.inverseMass || bottom.support[i])) {
            // A neutral body can transmit load to either side, but its
            // existing contact can carry only compression, never tension.
            if (bottom.inverseMass && !bottom.entity->gravityScale) {
                const Contact& support = contacts[bottom.support[i] - 1];
                float towardBase = support.a == bottom.entity->id ? support.normal[i] : -support.normal[i];
                if (towardBase != (above ? n[i] : -n[i]))
                    break;
            }
            (above ? invB : invA) = 0;
            below = bottom.support[i];
            if (!top.support[i] && !restitution && closing >= -epsilon)
                anchor = &top.support[i];
        }
        break;
    }
    const bool report = firstPass || hit.depth > epsilon || closing > epsilon || anchor;
    if (report) {
        if (ea.id < eb.id)
            contacts.push_back({ea.id, eb.id, n, hit.depth});
        else
            contacts.push_back({eb.id, ea.id, scaled(n, -1), hit.depth});
        if (anchor)
            *anchor = contacts.size();
        if (below && (anchor || closing > epsilon))
            loads_.push_back({contacts.size() - 1, below - 1});
        auto& point = contacts.back().point;
        if (ea.collider == Collider::Sphere) {
            point = plane(ea.position, dim);
            add(point, n, a.half.x - .5f * hit.depth);
        } else if (eb.collider == Collider::Sphere) {
            point = plane(eb.position, dim);
            add(point, n, .5f * hit.depth - b.half.x);
        } else {
            for (int i = 0; i < dim; ++i)
                point[i] = .5f * (std::max(ea.position[i] - a.half[i], eb.position[i] - b.half[i]) +
                                  std::min(ea.position[i] + a.half[i], eb.position[i] + b.half[i]));
        }
    }
    if (a.inverseMass + b.inverseMass == 0)
        return false;

    const float inv = invA + invB;
    if (hit.depth > epsilon) {
        add(ea.position, n, -hit.depth * invA / inv);
        add(eb.position, n, hit.depth * invB / inv);
    }
    if (closing <= epsilon)
        return hit.depth > epsilon;
    const float impulse = (1 + restitution) * closing / inv;
    if (report)
        contacts.back().normalImpulse = impulse;
    add(ea.velocity, n, -impulse * invA);
    add(eb.velocity, n, impulse * invB);
    Vec3 tangent = relative;
    add(tangent, n, closing);
    const float speed = std::sqrt(dot(tangent, tangent));
    if (speed > epsilon) {
        const float mu = std::sqrt(std::max(0.0f, ea.friction * eb.friction));
        const float factor = std::min(mu * impulse / speed, 1 / (a.inverseMass + b.inverseMass));
        add(ea.velocity, tangent, factor * a.inverseMass);
        add(eb.velocity, tangent, -factor * b.inverseMass);
    }
    // Only a resting normal load can pass this mark on. An independent
    // impact or friction changing another component clears that axis.
    if (a.gravityMotion || b.gravityMotion) {
        for (int i = 0; i < dim; ++i) {
            const auto bit = uint8_t(1u << i);
            const auto carry = pressure & bit;
            if (a.inverseMass && va[i] != ea.velocity[i])
                a.gravityMotion = uint8_t((a.gravityMotion & ~bit) | carry);
            if (b.inverseMass && vb[i] != eb.velocity[i])
                b.gravityMotion = uint8_t((b.gravityMotion & ~bit) | carry);
        }
    }
    return true;
}

void Physics::solve(const PhysicsSettings& settings, int dim, int axis, float dt) {
    // Sweep along the widest center spread. A static interval can skip directly
    // to the next mobile interval, even in a scene with thousands of tiles.
    const auto count = proxies_.size();
    const int passes = std::clamp(settings.iterations, 1, 64);
    loads_.clear();
    for (int pass = 0; pass < passes; ++pass) {
        // Drift prepared the first bounds. Subsequent passes can only
        // displace mobile bodies through contact resolution.
        if (pass)
            for (auto& p : proxies_)
                if (!p.fixed)
                    p.updateBounds(axis);
        const auto earlier = [](const Proxy& a, const Proxy& b) {
            if (a.left != b.left)
                return a.left < b.left;
            if (a.entity->position.y != b.entity->position.y)
                return a.entity->position.y < b.entity->position.y;
            return a.entity->id < b.entity->id;
        };
        // Most resting contacts change velocities or depth without changing
        // interval order. Keep the same deterministic tie breaks on every pass.
        const bool reorder = !std::is_sorted(proxies_.begin(), proxies_.end(), earlier);
        if (reorder)
            std::sort(proxies_.begin(), proxies_.end(), earlier);
        // Links depend only on body kinds and the current interval order.
        if (!pass || reorder) {
            auto next = count;
            for (auto i = count; i > 0; --i) {
                proxies_[i - 1].nextMoving = next;
                if (!proxies_[i - 1].fixed)
                    next = i - 1;
            }
        }
        bool changed = false;
        for (std::size_t i = 0; i < count; ++i) {
            auto& a = proxies_[i];
            if (a.fixed && a.nextMoving == count)
                break; // Only static-static pairs remain.
            for (auto j = a.fixed ? a.nextMoving : i + 1; j < count;
                 j = a.fixed ? proxies_[j].nextMoving : j + 1) {
                auto& b = proxies_[j];
                if (b.left > a.right + epsilon)
                    break;
                if (solvePair(a, b, dim, settings.gravity, dt, pass == 0))
                    changed = true;
            }
        }
        if (!changed)
            break;
    }
    // Each link refers to an earlier lower contact. Reverse order therefore
    // transports the full load through any supported chain in one pass.
    for (auto it = loads_.rbegin(); it != loads_.rend(); ++it)
        contacts[it->lower].normalImpulse += contacts[it->upper].normalImpulse;
}

void Physics::reset() {
    contacts.clear();
    stats = {};
    proxies_.clear();
    loads_.clear();
    remainder_ = 0;
    clock_ = {};
}

int Physics::advance(Scene& scene, double seconds) {
    if (!std::isfinite(seconds) || seconds <= 0)
        return 0;
    const double dt = period(scene);
    remainder_ += std::min(seconds, maxFrame);
    const int ticks = static_cast<int>(std::floor(remainder_ / dt + 1e-9));
    remainder_ = std::max(0.0, remainder_ - ticks * dt);
    for (int i = 0; i < ticks; ++i)
        step(scene);
    return ticks;
}

void Physics::step(Scene& scene) {
    // One field kick for both solvers. The time base advances even while
    // there are no fields, independently of the contact substep count.
    const auto fields = scene.fields.empty() ? FieldStats{} : applyFields(scene, time(), period(scene));
    contacts.clear();
    stats = {};
    stats.fields = fields;
    proxies_.clear();
    // A small set of active bodies can be scattered throughout a large
    // visual scene. Remember those addresses for this tick only, so loading
    // the proxies doesn't need a second scan of the entire entity array.
    std::array<Entity*, 64> sparse;
    std::size_t activeCount = 0;
    bool rigid = scene.physics.continuous, mobile = false, customGravity = false;
    for (auto& e : scene.entities) {
        if (!active(e))
            continue;
        if (activeCount < sparse.size())
            sparse[activeCount] = &e;
        ++activeCount;
        mobile |= e.body != Body::Static;
        customGravity |= e.body == Body::Dynamic && !e.sensor && e.gravityScale != 1;
        rigid |= e.rotateBody && !e.sensor;
        if (rigid && mobile)
            break;
    }
    // Neither solver generates static-static pairs. Kinematic bodies remain
    // mobile even at rest. Queries use live transforms independently.
    if (!mobile) {
        stats.substeps = 1;
        clock_.advance(scene.physics.hz);
        return;
    }
    const int dim = dimensions(scene);
    if (rigid) {
        rigidStep(scene, dim, period(scene));
        finishContacts();
        clock_.advance(scene.physics.hz);
        return;
    }
    const auto capacity = proxies_.capacity();
    if (activeCount > capacity) {
        // Allocate the exact active count on first use. Preserve amortized
        // growth when a host enables additional bodies one at a time.
        const auto increment = std::min(capacity / 2, proxies_.max_size() - capacity);
        proxies_.reserve(std::max(activeCount, capacity + increment));
    }
    const int maxSubsteps = std::clamp(scene.physics.maxSubsteps, 1, 128);
    const float dt = static_cast<float>(period(scene));
    const float drag = std::exp(-std::max(0.0f, scene.physics.damping) * dt);
    Vec3 lo{}, hi{};
    int substeps = 1;
    bool haveSolid = false, hasWeight = false;
    const auto prepare = [&](Entity& e) {
        const Vec3 half = halfSize(e, dim);
        const bool dynamic = e.body == Body::Dynamic;
        // Sensors follow the solid world's time partition. Moving one
        // must not change the broad-phase axis or substep count.
        if (!e.sensor) {
            hasWeight |= dynamic && e.gravityScale != 0;
            if (!haveSolid) {
                lo = hi = e.position;
                haveSolid = true;
            }
            for (int i = 0; i < dim; ++i) {
                lo[i] = std::min(lo[i], e.position[i]);
                hi[i] = std::max(hi[i], e.position[i]);
            }
        }
        proxies_.push_back({&e, half, e.position, dynamic ? 1 / std::max(e.mass, epsilon) : 0,
                            e.body == Body::Static, e.sensor && e.rotateBody});
        if (e.body == Body::Static)
            return;
        for (int i = 0; i < dim; ++i) {
            if (dynamic) {
                if (customGravity && e.velocity[i] == 0 && e.gravityScale != 0 &&
                    scene.physics.gravity[i] != 0)
                    proxies_.back().gravityMotion |= uint8_t(1u << i);
                e.velocity[i] = (e.velocity[i] + scene.physics.gravity[i] * e.gravityScale * dt) * drag;
            }
            if (e.sensor)
                continue;
            const float travel = std::abs(e.velocity[i]) * dt / std::max(0.9f * half[i], epsilon);
            stats.substepLimit |= travel > maxSubsteps;
            substeps = std::max(substeps, static_cast<int>(std::ceil(std::min(travel, float(maxSubsteps)))));
        }
    };
    if (activeCount <= sparse.size()) {
        for (std::size_t i = 0; i < activeCount; ++i)
            prepare(*sparse[i]);
    } else {
        for (auto& e : scene.entities)
            if (active(e))
                prepare(e);
    }
    int axis = 0;
    for (int i = 1; i < dim; ++i)
        if (hi[i] - lo[i] > hi[axis] - lo[axis])
            axis = i;
    stats.substeps = substeps;
    PhysicsSettings contactSettings = scene.physics;
    if (!hasWeight)
        contactSettings.gravity = {}; // A fully neutral world has no preferred support axis.
    for (int s = 0; s < substeps; ++s) {
        for (auto& p : proxies_) {
            if (p.fixed && s)
                continue;
            if (!p.fixed) {
                p.previous = p.entity->position;
                p.support = {};
                add(p.entity->position, plane(p.entity->velocity, dim), dt / float(substeps));
            }
            if (p.rotatingSensor) {
                // A rotated trigger alone need not switch the rest of the
                // scene to the rigid solver. Integrate its independent spin.
                dynamics::State a(*p.entity, 0, dim);
                if (a.invMass && !s)
                    a.omega = a.omega * std::exp(-std::max(0.f, scene.physics.angularDamping) * double(dt));
                a.driftSpin(double(dt) / substeps, dim);
                a.commit(*p.entity, dim);
                p.half = a.extent.floats();
                stats.spinLimit |= a.spinLimit;
            }
            p.updateBounds(axis);
        }
        solve(contactSettings, dim, axis, dt);
    }
    proxies_.clear();
    finishContacts();
    clock_.advance(scene.physics.hz);
}

void Physics::finishContacts() {
    std::sort(contacts.begin(), contacts.end(), [](const Contact& a, const Contact& b) {
        if (a.a != b.a)
            return a.a < b.a;
        if (a.b != b.b)
            return a.b < b.b;
        return a.depth > b.depth;
    });
    size_t distinct = 0;
    for (const auto& hit : contacts) {
        if (distinct && contacts[distinct - 1].a == hit.a && contacts[distinct - 1].b == hit.b)
            contacts[distinct - 1].normalImpulse += hit.normalImpulse;
        else
            contacts[distinct++] = hit;
    }
    contacts.resize(distinct);
}

namespace {
using dynamics::V;
using dynamics::xyz;

bool validCast(Vec3 origin, double magnitude, float maxDistance) {
    return magnitude > 0 && std::isfinite(magnitude) && maxDistance >= 0 && xyz(origin).representable();
}

// Preserve authored quarter turns exactly. A tiny trigonometric residual
// would turn motion along a face into a crossing far down that face. Keep
// the regular Euler calculation for every other angle, even adjacent floats.
dynamics::Basis castFrame(Vec3 rotation, int dim) {
    const auto trig = [](double degrees) -> std::array<double, 2> {
        const double angle = std::abs(degrees) > 180 ? std::remainder(degrees, 360.) : degrees;
        if (angle == 0)
            return {0, 1};
        if (std::abs(angle) == 90)
            return {dynamics::sign(angle), 0};
        if (std::abs(angle) == 180)
            return {0, -1};
        const double radians = degrees * dynamics::rad;
        return {std::sin(radians), std::cos(radians)};
    };
    // Same local axes and Z, X, Y order as dynamics::Basis::from.
    const auto [sx, cx] = trig(dim == 3 ? rotation.x : 0);
    const auto [sy, cy] = trig(dim == 3 ? rotation.y : 0);
    const auto [sz, cz] = trig(rotation.z);
    dynamics::Basis frame;
    frame.a[0] = {cy * cz + sy * sx * sz, cx * sz, -sy * cz + cy * sx * sz};
    frame.a[1] = {-cy * sz + sy * sx * cz, cx * cz, sy * sz + cy * sx * cz};
    frame.a[2] = {sy * cx, -sx, cy * cx};
    return frame;
}

// Remove common factors from the binary32 significands before evaluating
// the discriminant. Exactly collinear inputs then differ at most by powers
// of two. Divide each component directly so this reduction is exact.
V reducedDirection(V raw) {
    if (!raw.representable())
        return {};
    uint32_t factor = 0;
    for (int i = 0; i < 3 && factor != 1; ++i) {
        int exponent;
        const double mantissa = std::frexp(std::abs(raw[i]), &exponent);
        factor = std::gcd(factor, uint32_t(mantissa * 0x1p24));
    }
    if (factor > 1)
        for (int i = 0; i < 3; ++i)
            raw[i] /= factor;
    return raw;
}

V closestPoint(V p, V half, int dim) {
    V q;
    for (int i = 0; i < dim; ++i)
        q[i] = std::clamp(p[i], -half[i], half[i]);
    return q;
}

// Near tangency, the two terms of the discriminant can round to the
// opposite order. Recover the low parts of products and sums only there.
// The threshold selects a calculation, never an extra collision margin.
constexpr double cancellation = 16 * std::numeric_limits<double>::epsilon();
double additionError(double a, double b) {
    const double sum = a + b;
    return std::abs(a) >= std::abs(b) ? (a - sum) + b : (b - sum) + a;
}
double squaredLengthError(V v) {
    const double x = v.x * v.x, y = v.y * v.y, z = v.z * v.z;
    return std::fma(v.x, v.x, -x) + std::fma(v.y, v.y, -y) + std::fma(v.z, v.z, -z) + additionError(x, y) +
           additionError(x + y, z);
}
double radialGap(double radius, V offset) {
    const double r2 = radius * radius;
    const double gap = r2 - norm2(offset);
    if (std::abs(gap) > cancellation * r2)
        return gap;
    return gap + std::fma(radius, radius, -r2) - squaredLengthError(offset);
}
double grazingGap(V offset, V rate, V perpendicular, double radius, double speed2) {
    const double r2 = radius * radius;
    double gap = std::fma(r2, speed2, -norm2(perpendicular)) + std::fma(radius, radius, -r2) * speed2 +
                 squaredLengthError(rate) * r2 - squaredLengthError(perpendicular);
    // For each cross product component c with residual e, the leading
    // correction to c squared is 2ce.
    for (int i = 0; i < 3; ++i) {
        const int j = (i + 1) % 3, k = (i + 2) % 3;
        const double a = offset[j] * rate[k], b = offset[k] * rate[j];
        const double error =
            std::fma(offset[j], rate[k], -a) - std::fma(offset[k], rate[j], -b) + additionError(a, -b);
        gap -= 2 * perpendicular[i] * error;
    }
    return gap;
}

// Distance to a box is piecewise quadratic along a line. Each time the
// center crosses a face plane, a different face, edge or corner can be
// nearest. Unlike a solver impact, a query includes exact touches without
// a resting-contact tolerance. A sphere target is a box of zero extent.
std::optional<double> roundedEntry(V p, V v, V half, double radius, int dim, double lo, double hi) {
    std::array<double, 8> times{lo, hi};
    int count = 2;
    for (int i = 0; i < dim; ++i) {
        if (v[i] == 0 || half[i] == 0)
            continue;
        for (double side : {-half[i], half[i]}) {
            const double t = (side - p[i]) / v[i];
            if (t > lo && t < hi)
                times[count++] = t;
        }
    }
    std::sort(times.begin(), times.begin() + count);
    for (int k = 1; k < count; ++k) {
        const double a = times[k - 1], b = times[k];
        if (a == b)
            continue;
        const V mid = p + v * (.5 * (a + b));
        V offset, rate;
        int movingAxes = 0, axis = 0;
        for (int i = 0; i < dim; ++i) {
            if (half[i] == 0 || std::abs(mid[i]) > half[i]) {
                offset[i] = p[i] - dynamics::sign(mid[i]) * half[i];
                rate[i] = v[i];
                if (v[i] != 0) {
                    ++movingAxes;
                    axis = i;
                }
            }
        }
        if (!movingAxes)
            continue;
        double enter;
        if (movingAxes == 1) {
            // A face or an axial pass. Solve the remaining coordinate
            // directly to retain small gaps and inclusive range endpoints.
            const double position = offset[axis];
            offset[axis] = 0;
            const double gap = radialGap(radius, offset);
            if (gap < 0)
                continue;
            enter = (-std::copysign(std::sqrt(gap), rate[axis]) - position) / rate[axis];
        } else {
            // Use the cross product for perpendicular distance. Keeping the
            // common speed factor avoids dividing away exact grazing contacts.
            const double speed2 = norm2(rate);
            const V perpendicular = cross(offset, rate);
            const double scaledRadius2 = radius * radius * speed2;
            double gap = scaledRadius2 - norm2(perpendicular);
            if (std::abs(gap) <= cancellation * scaledRadius2)
                gap = grazingGap(offset, rate, perpendicular, radius, speed2);
            if (gap < 0)
                continue;
            enter = (-dot(offset, rate) - std::sqrt(gap)) / speed2;
        }
        if (enter >= a && enter <= b)
            return enter;
    }
    return {};
}

using CastResult = std::optional<SphereCastHit>;

// Per-entity geometry lives for one visit. Compute a rotated frame only
// when the first probe needs it and share it with the rest of this block.
struct CastTarget {
    const Entity& entity;
    int dim;
    V position, half;
    std::optional<dynamics::Basis> orientation;

    CastTarget(const Entity& e, int dimensionCount)
        : entity(e), dim(dimensionCount), position(xyz(e.position, dim)), half(xyz(halfSize(e, dim))) {}

    const dynamics::Basis& frame() {
        static constexpr dynamics::Basis identity{};
        if (!entity.rotateBody || entity.collider == Collider::Sphere)
            return identity;
        if (!orientation)
            orientation = castFrame(entity.rotation, dim);
        return *orientation;
    }
};

// Keep the nearest distance in double until every candidate has been
// visited. Distinct targets can produce the same public float distance.
struct PreparedCast {
    V start, raw;
    double magnitude, limit, scale = 0, sign = 0;
    int major = 0;

    bool prepare(const SphereCastQuery& query, int dim) {
        start = xyz(query.origin, dim);
        raw = xyz(query.direction, dim);
        if (query.radius == 0) {
            magnitude = std::hypot(raw.x, raw.y, raw.z);
            if (!validCast(query.origin, magnitude, query.maxDistance))
                return false;
            // Keep the reciprocal in double for directions below the normal float range.
            raw = raw * (1 / magnitude);
            limit = query.maxDistance;
            return true;
        }

        raw = reducedDirection(raw);
        // A reduced binary32 heading has ample exponent range for a direct
        // square in binary64. Scaling the norm by the largest component can
        // round exact lengths such as sqrt(220² + 21²) above the endpoint.
        magnitude = dynamics::length(raw);
        if (!validCast(query.origin, magnitude, query.maxDistance) || !(query.radius > 0) ||
            !std::isfinite(query.radius))
            return false;
        // Parameterize by metres along the dominant world axis. Multiplying
        // local lengths by scale lets the quadratic use the original direction
        // without rounding its components during normalization.
        major = 0;
        for (int i = 1; i < dim; ++i)
            if (std::abs(raw[i]) > std::abs(raw[major]))
                major = i;
        scale = std::abs(raw[major]);
        sign = dynamics::sign(raw[major]);
        limit = std::min(query.maxDistance, std::numeric_limits<float>::max());
        return true;
    }

    void traceRay(CastTarget& target, Vec3 origin, CastResult& nearest);
    void traceSphere(CastTarget& body, Vec3 origin, float radius, CastResult& nearest);
};

void PreparedCast::traceRay(CastTarget& target, Vec3 origin, CastResult& nearest) {
    const auto& e = target.entity;
    const int dim = target.dim;
    const V ray = raw;
    const V delta = start - target.position;
    const V half = target.half;
    V normal = -ray; // Origin inside the volume.
    double distance = 0;
    if (e.collider == Collider::Sphere) {
        const double r2 = half.x * half.x;
        if (dynamics::norm2(delta) > r2) {
            const double projection = -dynamics::dot(delta, ray);
            if (projection < 0)
                return;
            // Subtract projected vectors before squaring to retain accuracy
            // for distant spheres and nearly tangent rays.
            const double disc = r2 - dynamics::norm2(delta + ray * projection);
            if (disc < 0)
                return;
            distance = projection - std::sqrt(disc);
            normal = (delta + ray * distance) * (1 / half.x);
        }
    } else {
        const auto& frame = target.frame();
        const V local = frame.local(delta), unitRay = frame.local(ray);
        double far = limit;
        for (int i = 0; i < dim; ++i) {
            // Even a shallow ray can cross the slab within its range.
            if (unitRay[i] == 0) {
                if (std::abs(local[i]) > half[i]) {
                    far = -1;
                    break;
                }
                continue;
            }
            const double nearA = (-half[i] - local[i]) / unitRay[i],
                         nearB = (half[i] - local[i]) / unitRay[i];
            if (std::min(nearA, nearB) > distance) {
                distance = std::min(nearA, nearB);
                normal = frame.a[i] * -dynamics::sign(unitRay[i]);
            }
            far = std::min(far, std::max(nearA, nearB));
            if (far < distance)
                break;
        }
        if (far < distance)
            return;
    }
    if (distance > limit || (nearest && distance == limit && e.id > nearest->id))
        return;
    limit = distance;
    const Vec3 point = (xyz(origin) + ray * distance).floats();
    const float travel = float(distance);
    nearest = SphereCastHit{e.id, point, point, normal.floats(), travel, e.sensor, travel == 0};
}

void PreparedCast::traceSphere(CastTarget& body, Vec3 origin, float radius, CastResult& nearest) {
    const auto& e = body.entity;
    const int dim = body.dim;
    const bool sphere = e.collider == Collider::Sphere;
    const V size = body.half, half = sphere ? V{} : size * scale;
    const double targetRadius = sphere ? size.x : 0, reach = targetRadius + radius;
    const V target = body.position;
    V relative = start - target;
    // Rebase long casts on the plane through the target perpendicular
    // to the dominant world axis. Products of raw float coordinates
    // fit in doubles, preserving small offsets even on distant rays.
    const double span = 2 * (sphere ? reach : size.x + size.y + size.z + reach);
    double base = 0;
    if (std::abs(relative[major]) > span) {
        base = -relative[major] * sign;
        if (base < 0 || base > limit + span)
            return;
        for (int i = 0; i < dim; ++i) {
            const auto intercept = [&](V x) { return x[i] * raw[major] - x[major] * raw[i]; };
            relative[i] = (intercept(start) - intercept(target)) * sign;
        }
    } else
        relative = relative * scale;
    // Every other coordinate changes by at most the travel along the
    // dominant axis. Reject distant lines before constructing the basis.
    const double bound = (base ? span : 2 * span) * scale;
    if (std::abs(relative.x) > bound || std::abs(relative.y) > bound || std::abs(relative.z) > bound)
        return;
    const auto& frame = body.frame();
    V p = frame.local(relative);
    const V v = frame.local(raw);
    V point = closestPoint(p, half, dim);
    const double r = reach * scale;
    const bool initial = base == 0 && radialGap(r, p - point) >= 0;
    double distance = 0;
    if (!initial) {
        const auto time = roundedEntry(p, v, half, r, dim, base ? -span : 0, base ? span : 2 * span);
        if (!time)
            return;
        // Keep a rational heading such as 24:7 exact through the
        // multiply. Rounding 25/24 first can push a hit past its limit.
        distance = (base + *time) * magnitude / scale;
        p += v * *time;
        point = closestPoint(p, half, dim);
    }
    if (distance > limit || (nearest && distance == limit && e.id > nearest->id))
        return;
    const double separation = length(p - point);
    V normal;
    if (separation > 0)
        normal = (p - point) * (1 / separation);
    else if (sphere)
        normal = -v * (1 / magnitude);
    else {
        // Inside the box. Break equal-depth ties by local axis order.
        int face = 0;
        for (int i = 1; i < dim; ++i)
            if (half[i] - std::abs(p[i]) < half[face] - std::abs(p[face]))
                face = i;
        normal[face] = dynamics::sign(p[face]);
        point[face] = normal[face] * half[face];
    }
    V center = initial ? start : target + frame.world(p) * (1 / scale);
    V surface = target + frame.world(point * (1 / scale) + normal * targetRadius);
    if (dim == 2)
        center.z = surface.z = origin.z;
    if (!center.representable() || !surface.representable())
        return;
    limit = distance;
    nearest = SphereCastHit{
        e.id,     center.floats(), surface.floats(), frame.world(normal).floats(), float(distance),
        e.sensor, initial};
}

template <bool ray> CastResult castOne(const Scene& scene, const SphereCastQuery& query) {
    const int dim = dimensions(scene);
    PreparedCast cast;
    if (!cast.prepare(query, dim))
        return {};
    CastResult nearest;
    for (const auto& e : scene.entities) {
        if (!active(e) || !query.filter.accepts(e, e.sensor))
            continue;
        CastTarget target(e, dim);
        if constexpr (ray)
            cast.traceRay(target, query.origin, nearest);
        else
            cast.traceSphere(target, query.origin, query.radius, nearest);
    }
    return nearest;
}
} // namespace

std::optional<RayHit> Physics::raycast(const Scene& scene, Vec3 origin, Vec3 direction,
                                       float maxDistance) const {
    return raycast(scene, origin, direction, maxDistance, {});
}

std::optional<RayHit> Physics::raycast(const Scene& scene, Vec3 origin, Vec3 direction, float maxDistance,
                                       QueryFilter filter) const {
    const auto hit = castOne<true>(scene, {origin, direction, maxDistance, 0, filter});
    if (!hit)
        return {};
    return RayHit{hit->id, hit->point, hit->normal, hit->distance, hit->sensor};
}

std::optional<SphereCastHit> Physics::sphereCast(const Scene& scene, Vec3 origin, Vec3 direction,
                                                 float maxDistance, float radius, QueryFilter filter) const {
    const SphereCastQuery query{origin, direction, maxDistance, radius, filter};
    return radius == 0 ? castOne<true>(scene, query) : castOne<false>(scene, query);
}

void Physics::sphereCastBatch(const Scene& scene, std::span<const SphereCastQuery> queries,
                              std::span<std::optional<SphereCastHit>> hits) const {
    if (queries.size() != hits.size())
        throw std::invalid_argument("sphereCastBatch requires one output per query");
    if (queries.size() <= 1) {
        if (!queries.empty()) {
            const auto& q = queries.front();
            hits.front() = sphereCast(scene, q.origin, q.direction, q.maxDistance, q.radius, q.filter);
        }
        return;
    }

    // Group rays and spheres separately within bounded stack storage. The
    // slot index preserves caller order while invalid probes drop out.
    constexpr std::size_t blockSize = 32;
    std::array<PreparedCast, blockSize> block;
    std::array<std::size_t, blockSize> slots;
    const int dim = dimensions(scene);
    while (!queries.empty()) {
        const auto count = std::min(queries.size(), blockSize);
        std::size_t rayEnd = 0, sphereBegin = count;
        for (std::size_t i = 0; i < count; ++i) {
            hits[i].reset();
            const auto& query = queries[i];
            const bool ray = query.radius == 0;
            // At most i packed slots so far, hence rayEnd < sphereBegin.
            const std::size_t slot = ray ? rayEnd : sphereBegin - 1;
            if (!block[slot].prepare(query, dim))
                continue;
            slots[slot] = i;
            if (ray)
                ++rayEnd;
            else
                --sphereBegin;
        }
        if (rayEnd || sphereBegin < count) {
            for (const auto& e : scene.entities) {
                if (!active(e))
                    continue;
                CastTarget target(e, dim);
                for (std::size_t k = 0; k < rayEnd; ++k) {
                    const auto i = slots[k];
                    if (queries[i].filter.accepts(e, e.sensor))
                        block[k].traceRay(target, queries[i].origin, hits[i]);
                }
                for (std::size_t k = sphereBegin; k < count; ++k) {
                    const auto i = slots[k];
                    if (queries[i].filter.accepts(e, e.sensor))
                        block[k].traceSphere(target, queries[i].origin, queries[i].radius, hits[i]);
                }
            }
        }
        queries = queries.subspan(count);
        hits = hits.subspan(count);
    }
}

std::vector<Contact> Physics::overlaps(const Scene& scene, uint32_t id, QueryFilter filter) const {
    const auto& entities = scene.entities;
    const auto subject =
        std::find_if(entities.begin(), entities.end(), [=](const Entity& e) { return e.id == id; });
    if (subject == entities.end() || !active(*subject))
        return {};
    std::vector<Contact> found;
    for (const auto& e : entities) {
        if (e.id == id || !filter.accepts(e, subject->sensor || e.sensor) || !collisionAllowed(*subject, e))
            continue;
        if (auto hit = overlap(*subject, e, dimensions(scene)))
            found.push_back(*hit);
    }
    std::sort(found.begin(), found.end(), earlierPair);
    return found;
}

std::vector<Contact> Physics::contactsFor(const Scene& scene, uint32_t id, QueryFilter filter) const {
    if (contacts.empty())
        return {};
    // Look up each candidate in the already sorted tick result. Read current
    // category and mask settings from the scene without retaining pointers.
    std::vector<Contact> found;
    for (const auto& e : scene.entities) {
        if (e.id == id || e.id == filter.ignore)
            continue;
        const Contact key{std::min(id, e.id), std::max(id, e.id), {}, 0};
        auto it = std::lower_bound(contacts.begin(), contacts.end(), key, earlierPair);
        if (it != contacts.end() && it->a == key.a && it->b == key.b && filter.accepts(e, it->sensor))
            found.push_back(*it);
    }
    std::sort(found.begin(), found.end(), earlierPair);
    return found;
}
} // namespace meridian
