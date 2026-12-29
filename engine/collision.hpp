#pragma once
#include "engine/rigid_body.hpp"
#include <array>

namespace meridian::dynamics {
struct Patch {
    V normal, center;
    double depth = 0;
    int count = 0;
    std::array<V, 8> points;
    void push(V p) {
        for (int i = 0; i < count; ++i)
            if (norm2(points[i] - p) < 1e-22)
                return;
        if (count == points.size())
            return;
        points[count++] = p;
        center += (p - center) * (1.0 / count);
    }
};
inline bool balls(const State& a, const State& b, Patch& contact) {
    V delta = b.position - a.position;
    double d2 = norm2(delta), r = a.half.x + b.half.x;
    if (d2 > (r + contactSlop) * (r + contactSlop))
        return false;
    contact.normal = d2 > 1e-24 ? unit(delta) : unit(a.velocity - b.velocity);
    contact.depth = std::max(0., r - std::sqrt(d2));
    contact.push(a.position + contact.normal * (a.half.x - .5 * contact.depth));
    return true;
}
inline bool boxBall(const State& box, const State& ball, int dim, Patch& contact) {
    V p = box.basis.local(ball.position - box.position), diff;
    double radius = ball.half.x, nearFace = std::numeric_limits<double>::max();
    int face = 0;
    for (int k = 0; k < dim; ++k) {
        diff[k] = p[k] - std::clamp(p[k], -box.half[k], box.half[k]);
        double gap = box.half[k] - std::abs(p[k]);
        if (gap < nearFace) {
            nearFace = gap;
            face = k;
        }
    }
    double d = length(diff);
    if (d > radius + contactSlop)
        return false;
    if (d > 1e-14) {
        contact.normal = box.basis.world(diff * (1 / d));
        contact.depth = std::max(0., radius - d);
    } else {
        contact.normal = box.basis.a[face] * sign(p[face]);
        contact.depth = radius + nearFace;
    }
    contact.push(ball.position - contact.normal * (radius - .5 * contact.depth));
    return true;
}

// Enumerate the 4 planar or 15 spatial separating axes, skipping redundant
// nearly parallel cross products. A missing edge index identifies a face.
template <class F> bool axes(const State& a, const State& b, int dim, F test) {
    for (int i = 0; i < dim; ++i)
        if (!test(a.basis.a[i], i, -1))
            return false;
    for (int j = 0; j < dim; ++j)
        if (!test(b.basis.a[j], -1, j))
            return false;
    if (dim == 3)
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) {
                V n = cross(a.basis.a[i], b.basis.a[j]);
                double d = norm2(n);
                if (d > 1e-18 && !test(n * (1 / std::sqrt(d)), i, j))
                    return false;
            }
    return true;
}
inline V extreme(const State& a, V direction, int dim, int skip = -1) {
    V result = a.position;
    for (int i = 0; i < dim; ++i)
        if (i != skip)
            result += a.basis.a[i] * (a.half[i] * sign(dot(a.basis.a[i], direction)));
    return result;
}
inline V edgeContact(const State& a, const State& b, V n, int i, int j) {
    V a0 = extreme(a, n, 3, i), b0 = extreme(b, -n, 3, j);
    const V u = a.basis.a[i], v = b.basis.a[j], d = b0 - a0;
    double c = dot(u, v), du = dot(d, u), dv = dot(d, v);
    // Closest points on the two supporting line segments.
    double s = std::clamp((du - c * dv) / std::max(norm2(cross(u, v)), 1e-18), -a.half[i], a.half[i]);
    double t = std::clamp(c * s - dv, -b.half[j], b.half[j]);
    s = std::clamp(du + c * t, -a.half[i], a.half[i]);
    return (a0 + u * s + b0 + v * t) * .5;
}
inline void faceContact(const State& ref, const State& incident, int dim, int face, V n, Patch& out) {
    int other = 0;
    for (int i = 1; i < dim; ++i)
        if (std::abs(dot(n, incident.basis.a[i])) > std::abs(dot(n, incident.basis.a[other])))
            other = i;
    V outward = incident.basis.a[other] * -sign(dot(n, incident.basis.a[other]));
    V center = incident.position + outward * incident.half[other];
    int tangent = (other + 1) % dim, bitangent = (other + 2) % dim;
    V u = incident.basis.a[tangent] * incident.half[tangent];
    V v = dim == 3 ? incident.basis.a[bitangent] * incident.half[bitangent] : V{};
    // Clip the incident segment/rectangle against the sides of the reference
    // face. The intersection of two rectangles has at most eight vertices.
    std::array<V, 12> points{center - u - v, center + u - v, center + u + v, center - u + v};
    int count = dim == 3 ? 4 : 2;
    for (int k = 0; k < dim && count; ++k) {
        if (k == face)
            continue;
        for (double side : {-1., 1.}) {
            if (!count)
                break;
            V direction = ref.basis.a[k] * side;
            auto distance = [&](V p) { return dot(direction, p - ref.position) - ref.half[k] - contactSlop; };
            std::array<V, 12> next;
            int size = 0;
            V last = points[count - 1];
            double start = distance(last);
            for (int q = 0; q < count; ++q) {
                V p = points[q];
                double end = distance(p);
                if ((start <= 0) != (end <= 0))
                    next[size++] = last + (p - last) * (start / (start - end));
                if (end <= 0)
                    next[size++] = p;
                last = p;
                start = end;
            }
            count = size;
            points = next;
        }
    }
    for (int i = 0; i < count; ++i) {
        double depth = ref.half[face] - dot(points[i] - ref.position, n);
        if (depth >= -contactSlop)
            out.push(points[i] + n * (.5 * depth));
    }
    if (!out.count)
        out.push(extreme(incident, -n, dim) + n * (out.depth * .5));
}
inline bool boxes(const State& a, const State& b, int dim, Patch& out) {
    const V delta = b.position - a.position;
    int iBest = -1, jBest = -1;
    double best = std::numeric_limits<double>::max(), closing = 0;
    bool overlap = axes(a, b, dim, [&](V direction, int i, int j) {
        double gap = dot(direction, delta);
        double depth = a.radius(direction, dim) + b.radius(direction, dim) - std::abs(gap);
        if (depth < -contactSlop)
            return false;
        // At a tangency shared by several axes, prefer the persistent face.
        // The next tile's side can be closing while the floor remains flush.
        bool tied = depth <= contactSlop && best <= contactSlop;
        double approach = depth <= contactSlop ? dot(a.velocity - b.velocity, direction) * sign(gap) : 0;
        if (tied ? approach < closing - 1e-10 : depth < best - 1e-10) {
            best = depth;
            closing = approach;
            out.normal = direction * sign(gap);
            iBest = i;
            jBest = j;
        }
        return true;
    });
    if (!overlap)
        return false;
    out.depth = std::max(0., best);
    if (iBest < 0)
        faceContact(b, a, dim, jBest, -out.normal, out);
    else if (jBest < 0)
        faceContact(a, b, dim, iBest, out.normal, out);
    else
        out.push(edgeContact(a, b, out.normal, iBest, jBest));
    return true;
}
inline bool manifold(const State& a, const State& b, int dim, Patch& out) {
    if (!a.round && !b.round)
        return boxes(a, b, dim, out);
    if (a.round && b.round)
        return balls(a, b, out);
    if (b.round)
        return boxBall(a, b, dim, out);
    if (!boxBall(b, a, dim, out))
        return false;
    out.normal = -out.normal;
    return true;
}

// Continuous translation at fixed orientation. Existing contacts are solved
// before advancing. Return infinity for misses and pairs already touching.
constexpr double miss = std::numeric_limits<double>::infinity();
inline double radialTime(V p, V v, double radius, double lo, double hi) {
    double speed2 = norm2(v);
    if (speed2 <= 1e-28)
        return miss;
    double closest = -dot(p, v) / speed2;
    double disc = radius * radius - norm2(p + v * closest);
    if (disc < 0)
        return miss;
    double first = closest - std::sqrt(disc / speed2);
    return first >= lo - 1e-14 && first <= hi + 1e-14 ? std::clamp(first, lo, hi) : miss;
}
inline double sweptBoxBall(const State& box, const State& ball, int dim, double dt) {
    V p = box.basis.local(ball.position - box.position);
    V v = box.basis.local(ball.velocity - box.velocity);
    double radius = ball.half.x;
    std::array<double, 8> times{0, dt};
    int count = 2;
    V initial;
    for (int i = 0; i < dim; ++i) {
        initial[i] = p[i] - std::clamp(p[i], -box.half[i], box.half[i]);
        if (std::abs(v[i]) < 1e-14)
            continue;
        for (double side : {-1., 1.}) {
            double t = (box.half[i] * side - p[i]) / v[i];
            if (t > 0 && t < dt)
                times[count++] = t;
        }
    }
    if (norm2(initial) <= (radius + contactSlop) * (radius + contactSlop))
        return miss;
    std::sort(times.begin(), times.begin() + count);
    // At each slab boundary the nearest box feature changes. On each open
    // interval squared distance is quadratic, including rounded corners.
    for (int k = 1; k < count; ++k) {
        double lo = times[k - 1], hi = times[k];
        if (lo >= hi)
            continue;
        V q = p + v * (.5 * (lo + hi)), d, w;
        for (int i = 0; i < dim; ++i)
            if (std::abs(q[i]) > box.half[i]) {
                d[i] = p[i] - sign(q[i]) * box.half[i];
                w[i] = v[i];
            }
        double time = radialTime(d, w, radius, lo, hi);
        if (time != miss)
            return time;
    }
    return miss;
}
inline double impactTime(const State& a, const State& b, int dim, double dt) {
    const V p = b.position - a.position, v = b.velocity - a.velocity;
    if (a.round && b.round) {
        double r = a.half.x + b.half.x;
        if (norm2(p) <= (r + contactSlop) * (r + contactSlop))
            return miss;
        return radialTime(p, v, r, 0, dt);
    }
    if (b.round)
        return sweptBoxBall(a, b, dim, dt);
    if (a.round)
        return sweptBoxBall(b, a, dim, dt);
    double enter = 0, exit = miss, gap = 0;
    bool crossing = axes(a, b, dim, [&](V n, int, int) {
        double span = a.radius(n, dim) + b.radius(n, dim), offset = dot(p, n), rate = dot(v, n);
        gap = std::max(gap, std::abs(offset) - span);
        // A grazing trajectory can touch a separating plane for the entire
        // sweep. Its tangential entry at a tile boundary is not an impact.
        if (std::abs(rate) * dt <= 1e-12)
            return std::abs(offset) < span - contactSlop;
        double x = (-span - offset) / rate, y = (span - offset) / rate;
        enter = std::max(enter, std::min(x, y));
        exit = std::min(exit, std::max(x, y));
        return enter <= dt && enter < exit;
    });
    return crossing && gap > contactSlop ? enter : miss;
}
} // namespace meridian::dynamics
