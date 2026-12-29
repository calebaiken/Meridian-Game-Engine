#pragma once
#include "engine/scene.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

// Internal working state for rotation and continuous collision. Keep double
// precision through an entire tick, then commit the scene's float transforms.
namespace meridian::dynamics {
constexpr double rad = std::numbers::pi / 180;
constexpr double contactSlop = 1e-7;
struct V {
    double x = 0, y = 0, z = 0;
    double& operator[](int i) { return i == 0 ? x : i == 1 ? y : z; }
    double operator[](int i) const { return i == 0 ? x : i == 1 ? y : z; }
    V operator-() const { return {-x, -y, -z}; }
    V operator+(V b) const { return {x + b.x, y + b.y, z + b.z}; }
    V operator-(V b) const { return {x - b.x, y - b.y, z - b.z}; }
    V operator*(double scale) const { return {x * scale, y * scale, z * scale}; }
    V& operator+=(V b) { return *this = *this + b; }
    V& operator-=(V b) { return *this = *this - b; }
    bool representable() const {
        constexpr double max = std::numeric_limits<float>::max();
        return std::abs(x) <= max && std::abs(y) <= max && std::abs(z) <= max;
    }
    Vec3 floats() const { return {float(x), float(y), float(z)}; }
};
inline V xyz(Vec3 a, int dim = 3) {
    return {a.x, a.y, dim == 3 ? a.z : 0.0};
}
inline V axis(int i) {
    V a;
    a[i] = 1;
    return a;
}
inline double dot(V a, V b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline V cross(V a, V b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline V hadamard(V a, V b) {
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}
inline double norm2(V a) {
    return dot(a, a);
}
inline double length(V a) {
    return std::sqrt(norm2(a));
}
inline V unit(V a) {
    double n = length(a);
    return n > 1e-18 ? a * (1 / n) : V{1, 0, 0};
}
inline double sign(double a) {
    return a < 0 ? -1.0 : 1.0;
}

struct Basis {
    // Columns are the world directions of the local X, Y and Z axes.
    V a[3]{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    V world(V local) const { return a[0] * local.x + a[1] * local.y + a[2] * local.z; }
    V local(V v) const { return {dot(a[0], v), dot(a[1], v), dot(a[2], v)}; }
    static Basis from(Vec3 euler, int dim) {
        // Same application order as XMMatrixRotationRollPitchYaw in the renderer.
        double x = dim == 3 ? euler.x * rad : 0, y = dim == 3 ? euler.y * rad : 0, z = euler.z * rad;
        double sx = std::sin(x), cx = std::cos(x), sy = std::sin(y), cy = std::cos(y), sz = std::sin(z),
               cz = std::cos(z);
        Basis r;
        r.a[0] = {cy * cz + sy * sx * sz, cx * sz, -sy * cz + cy * sx * sz};
        r.a[1] = {-cy * sz + sy * sx * cz, cx * cz, sy * sz + cy * sx * cz};
        r.a[2] = {sy * cx, -sx, cy * cx};
        return r;
    }
    Vec3 angles(Vec3 previous) const {
        // Pick the nearest equivalent Euler triple, including across a pitch
        // pole and the +/-180 degree branch cut.
        double c = std::hypot(a[2].x, a[2].z);
        double x = std::atan2(-a[2].y, c) / rad;
        double z = c < 1e-10 ? previous.z : std::atan2(a[0].y, a[1].y) / rad;
        double y =
            c < 1e-10 ? std::atan2(-a[0].z, a[0].x) / rad + sign(x) * z : std::atan2(a[2].x, a[2].z) / rad;
        auto change = [&](V v) {
            for (int i = 0; i < 3; ++i)
                v[i] = std::remainder(v[i] - previous[i], 360.0);
            return v;
        };
        V p = change({x, y, z}), q = change({180 - x, y + 180, z + 180});
        auto result = xyz(previous) + (norm2(p) <= norm2(q) ? p : q);
        // Keep the public float pose precise during long-running rotation.
        for (int k = 0; k < 3; ++k)
            if (std::abs(result[k]) > 360)
                result[k] = std::remainder(result[k], 360.);
        return result.floats();
    }
    void turn(V omega, double dt, bool cayley = false) {
        double speed = length(omega);
        if (speed < 1e-18)
            return;
        V n = omega * (1 / speed);
        double theta = cayley ? 2 * std::atan(speed * dt * .5) : speed * dt;
        double c = std::cos(theta), s = std::sin(theta);
        for (V& v : a)
            v = v * c + cross(n, v) * s + n * ((1 - c) * dot(n, v));
    }
};

struct State {
    uint32_t index, id, category, mask;
    Body kind;
    bool round, rotate, sensor, spinLimit = false, turned = false;
    double invMass, friction, restitution, angle = 0;
    V position, velocity, omega, half, extent, inertia, invInertia;
    Basis basis;
    State(const Entity& e, uint32_t idx, int dim)
        : index(idx), id(e.id), category(e.category), mask(e.mask), kind(e.body),
          round(e.collider == Collider::Sphere), rotate(e.rotateBody), sensor(e.sensor),
          invMass(e.body == Body::Dynamic ? 1.0 / std::max(double(e.mass), 1e-8) : 0), friction(e.friction),
          restitution(e.restitution), position(xyz(e.position, dim)),
          velocity(kind == Body::Static ? V{} : xyz(e.velocity, dim)), half(xyz(e.size, dim) * .5) {
        if (round) {
            double r = std::min(half.x, half.y);
            if (dim == 3)
                r = std::min(r, half.z);
            half = {r, r, dim == 3 ? r : 0.};
        }
        if (rotate) {
            basis = Basis::from(e.rotation, dim);
            if (kind != Body::Static) {
                omega = xyz(e.angularVelocity) * rad;
                if (dim == 2)
                    omega.x = omega.y = 0;
            }
            if (invMass > 0) {
                if (round) {
                    // Uniform solid sphere (2/5 m r^2) or disk (1/2 m r^2).
                    double i = (dim == 3 ? .4 : .5) * half.x * half.x / invMass;
                    inertia = {i, i, i};
                } else {
                    for (int k = 0; k < 3; ++k) {
                        double x = half[(k + 1) % 3], y = half[(k + 2) % 3];
                        inertia[k] = (x * x + y * y) / (3 * invMass);
                    }
                }
                for (int k = dim == 2 ? 2 : 0; k < 3; ++k)
                    invInertia[k] = 1 / std::max(1e-30, inertia[k]);
            }
        }
        refreshBounds(dim);
    }
    double radius(V n, int dim) const {
        if (round)
            return half.x;
        double r = 0;
        for (int i = 0; i < dim; ++i)
            r += half[i] * std::abs(dot(basis.a[i], n));
        return r;
    }
    void refreshBounds(int dim) {
        if (round || !rotate)
            extent = half;
        else
            for (int k = 0; k < dim; ++k)
                extent[k] = radius(axis(k), dim);
    }
    V angularDelta(V impulse) const {
        if (!rotate || !invMass)
            return {};
        return basis.world(hadamard(invInertia, basis.local(impulse)));
    }
    V speedAt(V arm) const { return velocity + cross(omega, arm); }
    void kick(V arm, V impulse) {
        if (!invMass)
            return;
        velocity += impulse * invMass;
        if (rotate)
            omega += angularDelta(cross(arm, impulse));
    }
    bool turningBox() const { return !round && norm2(omega) >= 1e-30; }
    bool constantSpin(int dim) const {
        if (dim == 2 || !invMass || round)
            return true;
        const V w = basis.local(omega), l = hadamard(inertia, w);
        return norm2(cross(l, w)) <= 1e-26 * norm2(l) * norm2(w);
    }
    // A rectangular body's torque-free invariants bound its spin throughout
    // a flight. Three times the initial tip speed also covers interpolation
    // within the short implicit midpoint pieces used for a precessing box.
    double sweepPadding(double dt, int dim) const {
        if (!turningBox())
            return 0;
        const double angle = length(omega) * dt * (constantSpin(dim) ? 1. : 3.);
        return length(half) * std::min(1., angle);
    }
    void driftSpin(double dt, int dim) {
        if (!rotate || kind == Body::Static || norm2(omega) < 1e-30)
            return;
        turned = true;
        if (dim == 2) {
            angle += omega.z * dt;
            basis.turn(omega, dt);
        } else if (constantSpin(dim))
            basis.turn(omega, dt);
        else {
            // Split only non-principal free rotation. Each piece starts at
            // the same state in a trial pose and in the committed motion.
            // This makes sampling a prefix of the flight deterministic.
            for (int k = 0; dt > 0 && k < 64; ++k) {
                const double h = std::min(dt, .25 / std::max(length(omega), 1e-18));
                freeSpin(h, 0);
                dt -= h;
            }
            if (dt > 0)
                spinLimit = true;
        }
        refreshBounds(dim);
    }

    // Implicit midpoint for Euler's free-top equation in the principal frame.
    // The matching Cayley rotation preserves the world angular momentum, and
    // the midpoint equation preserves both quadratic invariants on convergence.
    void freeSpin(double dt, int refine) {
        const V w = basis.local(omega), l = hadamard(inertia, w);
        V mid = l;
        const double h = dt * .5;
        for (int it = 0; it < 9; ++it) {
            V wm = hadamard(invInertia, mid);
            V error = mid - l - cross(mid, wm) * h;
            if (norm2(error) <= 1e-25 * norm2(l)) {
                basis.turn(basis.world(wm), dt, true);
                omega = basis.world(hadamard(invInertia, mid * 2 - l));
                return;
            }
            auto jacobian = [&](V v) { return v - (cross(v, wm) + cross(mid, hadamard(invInertia, v))) * h; };
            V x = jacobian(axis(0)), y = jacobian(axis(1)), z = jacobian(axis(2));
            double det = dot(x, cross(y, z));
            if (std::abs(det) < 1e-14)
                break;
            V delta{dot(error, cross(y, z)), dot(error, cross(z, x)), dot(error, cross(x, y))};
            mid -= delta * (1 / det);
        }
        // Very thin shapes and large precession rates can need a shorter solve.
        if (refine < 5) {
            freeSpin(h, refine + 1);
            freeSpin(h, refine + 1);
        } else
            spinLimit = true;
    }
    void writeVelocity(Entity& e, int dim) const {
        for (int i = 0; i < dim; ++i)
            e.velocity[i] = float(velocity[i]);
        if (rotate)
            for (int i = dim == 2 ? 2 : 0; i < 3; ++i)
                e.angularVelocity[i] = float(omega[i] / rad);
    }
    void commit(Entity& e, int dim) const {
        if (kind == Body::Static)
            return;
        for (int i = 0; i < dim; ++i)
            e.position[i] = float(position[i]);
        if (turned) {
            if (dim == 2) {
                double z = e.rotation.z + angle / rad;
                e.rotation.z = float(std::abs(z) > 360 ? std::remainder(z, 360.) : z);
            } else
                e.rotation = basis.angles(e.rotation);
        }
        if (invMass)
            writeVelocity(e, dim);
    }
};
} // namespace meridian::dynamics
