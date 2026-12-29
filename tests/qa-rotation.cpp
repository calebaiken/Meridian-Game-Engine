// Public-API oracle for angular CCD. No solver basis, SAT or sweep routines
// are used to compute the expected contact angles, normals or impulses.
#include "engine/runtime.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace meridian;
constexpr double rad = std::numbers::pi / 180;
constexpr double dt = 1. / 120;
constexpr double speed = 7200 * rad;
int checks = 0, failures = 0;
double peakNormal = 0, peakPoint = 0, peakImpulse = 0;
std::string label;

void check(bool ok, std::string_view what) {
    ++checks;
    if (!ok) {
        ++failures;
        std::cerr << "FAIL " << label << ' ' << what << '\n';
    }
}
void error(double value, double tolerance, std::string_view what) {
    check(value <= tolerance, what);
    if (!(value <= tolerance))
        std::cerr << "  error " << value << " exceeds " << tolerance << '\n';
}
struct Vector {
    double x, y, z;
    Vector operator+(Vector b) const { return {x + b.x, y + b.y, z + b.z}; }
    Vector operator-(Vector b) const { return {x - b.x, y - b.y, z - b.z}; }
    Vector operator*(double a) const { return {x * a, y * a, z * a}; }
    Vec3 save() const { return {float(x), float(y), float(z)}; }
};
Vector read(Vec3 p) {
    return {p.x, p.y, p.z};
}
double length(Vector p) {
    return std::hypot(p.x, p.y, p.z);
}
bool identical(Vec3 a, Vec3 b) {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

// The 3D fixture tilts the XY sweep plane about X. Its rotation axis then
// points along (0, -sin(pitch), cos(pitch)). Distances in that plane are unchanged.
Vector inPlane(double x, double y, double pitch) {
    return {x, y * std::cos(pitch), y * std::sin(pitch)};
}
Scene fixture(Dimension mode, bool sensor, int direction = 1, double pitch = 0) {
    Scene s;
    s.dimension = mode;
    s.physics.continuous = true;
    s.physics.maxSubsteps = 1;
    s.physics.gravity = {};
    s.physics.damping = s.physics.angularDamping = 0;
    Entity blade;
    blade.id = 10;
    blade.body = Body::Kinematic;
    blade.category = 1;
    blade.mask = 2;
    blade.sensor = sensor;
    blade.rotateBody = true;
    blade.size = {4, .02f, .4f};
    blade.rotation = {float(pitch / rad), 0, float(-30 * direction)};
    blade.angularVelocity = {0, float(-7200 * direction * std::sin(pitch)),
                             float(7200 * direction * std::cos(pitch))};
    Entity target;
    target.id = 20;
    target.body = Body::Dynamic;
    target.category = 2;
    target.mask = 1;
    target.mass = 2;
    target.collider = Collider::Sphere;
    target.size = {.1f, .1f, .1f};
    target.position = {1.5f, 0, mode == Dimension::Space ? 0.f : 17.f};
    target.friction = blade.friction = 0;
    target.restitution = blade.restitution = 1;
    s.entities = {blade, target};
    return s;
}
void geometry(const Contact& hit, Vector normal, Vector point, double normalTolerance = 1e-5) {
    const auto n = length(read(hit.normal) - normal);
    const auto p = length(read(hit.point) - point);
    peakNormal = std::max(peakNormal, n);
    peakPoint = std::max(peakPoint, p);
    error(n, normalTolerance, "first contact normal");
    error(p, 8e-6, "first contact point");
    error(std::abs(hit.depth), 2e-6, "first contact depth");
}

void faceStrike(Dimension mode, bool sensor, bool box, int d, bool reverseIDs, double pitch = 0) {
    auto s = fixture(mode, sensor, d, pitch);
    auto& blade = s.entities[0];
    auto& target = s.entities[1];
    if (reverseIDs)
        std::swap(blade.id, target.id);
    // Translating the experiment at a common speed must not change angular
    // time of impact. Also use the reversed scene order for these runs.
    const Vector drift = reverseIDs ? Vector{6, -4, mode == Dimension::Space ? 3. : 0.} : Vector{};
    blade.velocity = target.velocity = drift.save();
    if (box) {
        target.collider = Collider::Box;
        target.size = {.08f, .12f, .2f};
        target.position.x = 1.4f;
        target.position.y = .35f;
    }
    const auto initial = read(target.position);
    // At entry the leading plane n(theta).p = h touches the ball, or the
    // target box's lower-right (forward) or upper-left (reverse) vertex.
    const double x = initial.x + (box ? d * .5 * target.size.x : 0);
    const double y = initial.y - (box ? d * .5 * target.size.y : 0);
    const double radius = box ? 0 : .5 * target.size.x;
    const double h = .5 * blade.size.y;
    const double theta = std::atan2(y, x) - d * std::asin((h + radius) / std::hypot(x, y));
    const double time = (theta - blade.rotation.z * rad) / (d * speed);
    const auto normal = inPlane(-d * std::sin(theta), d * std::cos(theta), pitch);
    const auto point = inPlane(x, y, pitch) - normal * radius + drift * time;
    // Both test targets have locked spin. The elastic normal velocity jump
    // is twice the prescribed contact speed of the infinite-mass blade.
    const double jump = sensor ? 0 : 2 * speed * (x * std::cos(theta) + y * std::sin(theta));
    const double impulse = target.mass * jump;
    if (reverseIDs)
        std::reverse(s.entities.begin(), s.entities.end());
    validate(s);
    Runtime run;
    std::vector<ContactEvent> events;
    run.onContact = [&](Scene&, const ContactEvent& e) { events.push_back(e); };
    const uint32_t targetID = reverseIDs ? 10 : 20;
    check(time > 0 && time < dt && run.physics.overlaps(s, targetID).empty(), "separated initial pose");
    run.step(s);
    const auto& p = run.physics;
    check(p.contacts.size() == 1, "swept contact between separated endpoints");
    if (p.contacts.size() == 1) {
        const auto& hit = p.contacts.front();
        check(hit.a == 10 && hit.b == 20 && hit.sensor == sensor, "stable IDs and interaction type");
        geometry(hit, normal * (reverseIDs ? -1 : 1), point);
        const double e = std::abs(hit.normalImpulse - impulse);
        peakImpulse = std::max(e, peakImpulse);
        error(e, sensor ? 0 : .003, "elastic impulse or zero sensor load");
    }
    const auto& moved = *find(s, targetID);
    error(length(read(moved.velocity) - (drift + normal * jump)), sensor ? 1e-6 : .003, "target velocity");
    const auto end = initial + drift * dt + normal * (jump * (dt - time));
    error(length(read(moved.position) - end), 2e-5, "remaining motion after impact");
    check(p.overlaps(s, targetID).empty(), "separated final pose");
    check(!p.stats.sweepLimit && !p.stats.spinLimit && p.stats.substeps == 1, "single motion increment");
    check(p.stats.angularSweeps > 0 && !p.stats.angularSweepLimit, "rotating pair classified");
    if (sensor) {
        check(!p.stats.sweepEvents && run.sensorCount() == 1, "sensor crossing spends no impact slots");
        run.step(s);
        check(events.size() == 2 && events[0].phase == ContactPhase::Enter && events[0].tick == 0 &&
                  events[1].phase == ContactPhase::Exit && events[1].tick == 1 && events[1].contact.sensor,
              "transient angular trigger lifecycle");
    }
}

void rim(Dimension mode, bool touches) {
    auto s = fixture(mode, true);
    auto& a = s.entities[0];
    auto& b = s.entities[1];
    const double l = .5 * a.size.x, h = .5 * a.size.y, r = .5 * b.size.x;
    const double corner = std::hypot(l, h);
    b.position.x = float(corner + r + (touches ? -.0002 : .0002));
    const double d = b.position.x;
    Physics p;
    p.step(s);
    check(!p.stats.angularSweepLimit, "tip sweep classified");
    check(p.contacts.size() == (touches ? 1u : 0u), "radial guard 0.2 mm either side of the tip sweep");
    if (touches && p.contacts.size() == 1) {
        // The leading corner traces a circle. Intersect it with the target
        // sphere projected into the rotation plane using the cosine rule.
        const double gamma = std::acos((d * d + corner * corner - r * r) / (2 * d * corner));
        const Vector q{corner * std::cos(gamma), -corner * std::sin(gamma), 0};
        const Vector n = (Vector{d, 0, 0} - q) * (1 / r);
        geometry(p.contacts[0], n, q, 1e-4);
    }
}

void edge3D(bool touches) {
    auto s = fixture(Dimension::Space, true);
    auto& a = s.entities[0];
    auto& b = s.entities[1];
    const double z = .5 * a.size.z, h = .5 * a.size.y, r = .5 * b.size.x;
    b.position.z = float(z + r + (touches ? -.0002 : .0002));
    const double dz = b.position.z - z;
    Physics p;
    p.step(s);
    check(!p.stats.angularSweepLimit, "upper edge sweep classified");
    check(p.contacts.size() == (touches ? 1u : 0u), "3D axial gap 0.2 mm either side of the top edge");
    if (touches && p.contacts.size() == 1) {
        const double rho = std::sqrt(r * r - dz * dz);
        const double theta = -std::asin((h + rho) / b.position.x);
        const Vector n{-std::sin(theta) * rho / r, std::cos(theta) * rho / r, dz / r};
        geometry(p.contacts[0], n, read(b.position) - n * r, 1e-4);
    }
}

void mixedMotion(Dimension mode) {
    auto s = fixture(mode, true);
    auto& a = s.entities[0];
    auto& b = s.entities[1];
    b.position.x = 1;
    b.position.y = .4f;
    a.velocity = {-3, 5, 0};
    b.velocity = {9, -3, 0};
    const double gap = .5 * (double(a.size.y) + b.size.x);
    auto center = [&](double t) { return Vector{1 + 9 * t, double(.4f) - 3 * t, 0}; };
    auto normal = [](double t) {
        const double theta = -30 * rad + speed * t;
        return Vector{-std::sin(theta), std::cos(theta), 0};
    };
    auto separation = [&](double t) {
        const auto x = center(t) - read(a.velocity) * t, n = normal(t);
        return x.x * n.x + x.y * n.y - gap;
    };
    // The projected center stays on the long face. Throughout +/-30 degrees
    // the tangent projection exceeds cos(30 deg) - .4 sin(30 deg), so
    // angular closing exceeds 83 m/s against <15 m/s relative translation.
    // The signed gap is strictly decreasing and brackets one first entry.
    double lo = 0, hi = dt;
    check(separation(lo) > 0 && separation(hi) < -2 * gap, "bracket a full crossing");
    for (int k = 0; k < 64; ++k) {
        const double mid = .5 * (lo + hi);
        (separation(mid) > 0 ? lo : hi) = mid;
    }
    const auto point = center(hi) - normal(hi) * (.5 * b.size.x);
    Physics p;
    p.step(s);
    check(!p.stats.angularSweepLimit, "mixed motion classified");
    check(p.contacts.size() == 1 && p.contacts.front().sensor, "relative motion and rotation crossing");
    if (p.contacts.size() == 1)
        geometry(p.contacts[0], normal(hi), point);
}

void controls(Dimension mode) {
    Physics p;
    auto initial = fixture(mode, true);
    initial.entities[0].rotation.z = 0;
    p.step(initial);
    check(p.contacts.size() == 1 && p.contacts[0].sensor && p.contacts[0].normalImpulse == 0 &&
              std::abs(p.contacts[0].depth - .06) < 1e-6 && p.overlaps(initial, 20).empty(),
          "initial embedding retained after separation");
    for (bool sensor : {false, true}) {
        for (int side : {0, 1}) {
            auto excluded = fixture(mode, sensor);
            excluded.entities[side].mask = 0;
            p.step(excluded);
            check(p.contacts.empty() && !p.stats.sweepEvents && !p.stats.angularSweeps &&
                      length(read(excluded.entities[1].velocity)) == 0,
                  "either rejected mask excludes sweep and response");
        }
    }
    auto discrete = fixture(mode, true);
    discrete.physics.continuous = false;
    p.step(discrete);
    check(p.contacts.empty(), "discrete reference samples only separated endpoints");
}

void initialTangencyAndReentry(Dimension mode) {
    auto s = fixture(mode, false);
    s.physics.maxSubsteps = 16;
    auto& bar = s.entities[0];
    auto& ball = s.entities[1];
    bar.size = {4, 1, 1};
    bar.rotation.z = 0;
    bar.angularVelocity.z = float(18 / rad);
    ball.size = {.125f, .125f, .125f};
    ball.position.x = .75f;
    ball.position.y = .5625f;
    ball.velocity = {240, 32, 0};
    validate(s);
    const double w = bar.angularVelocity.z * rad;
    const auto start = read(ball.position), v = read(ball.velocity);
    auto gap = [&](double t) {
        const auto x = start + v * t;
        return x.y * std::cos(w * t) - x.x * std::sin(w * t) - .5625;
    };
    // Exact initial tangency with 18.5 m/s separating speed. After a gap
    // wider than 19 mm, the same face catches the ball before it clears the
    // tip. Bracket only the descending root on the interior of that face.
    double lo = .002, hi = .0045;
    check(gap(0) == 0 && gap(lo) > .019 && gap(hi) < 0, "initial tangency opens before re-entry");
    for (int k = 0; k < 64; ++k) {
        const double mid = .5 * (lo + hi);
        (gap(mid) > 0 ? lo : hi) = mid;
    }
    const auto at = start + v * hi;
    const double c = std::cos(w * hi), sn = std::sin(w * hi);
    const double tangent = at.x * c + at.y * sn;
    const double jump = 2 * (w * tangent + v.x * sn - v.y * c);
    const auto after = v + Vector{-sn, c, 0} * jump;
    Physics p;
    p.step(s);
    check(p.stats.substeps == 1 && !p.stats.substepLimit && !p.stats.angularSweepLimit && !p.stats.sweepLimit,
          "ordinary motion budget resolves re-entry");
    check(p.contacts.size() == 1, "same pair merged across two encounters");
    if (!p.contacts.empty())
        error(std::abs(p.contacts[0].normalImpulse - ball.mass * jump), .003, "later impact impulse");
    error(length(read(ball.velocity) - after), .003, "velocity after re-entry");
    error(length(read(ball.position) - (at + after * (dt - hi))), 2e-5, "remaining re-entry travel");
}

void noInfluence(Dimension mode) {
    auto watched = fixture(mode, true);
    // A free asymmetric box makes an extra split of the integration interval
    // observable, even if the triggering body never receives a false impulse.
    Entity free;
    free.id = 30;
    free.position = {10, 4, -2};
    free.body = Body::Dynamic;
    free.rotateBody = true;
    free.size = {1, 2, 3};
    free.rotation = {37, -13, 16};
    free.angularVelocity = {-151, 270, 135};
    free.velocity = {2.3f, -.8f, 1.9f};
    watched.entities.push_back(free);
    auto blind = watched;
    blind.entities.erase(blind.entities.begin());
    Physics observed, reference;
    observed.step(watched);
    reference.step(blind);
    check(observed.contacts.size() == 1 && observed.contacts[0].sensor &&
              observed.contacts[0].normalImpulse == 0 && observed.stats.sweepEvents == 0,
          "trigger reports one crossing without pressure");
    for (size_t i = 0; i < blind.entities.size(); ++i) {
        const auto& x = blind.entities[i];
        const auto& y = watched.entities[i + 1];
        check(identical(x.position, y.position) && identical(x.rotation, y.rotation) &&
                  identical(x.velocity, y.velocity) && identical(x.angularVelocity, y.angularVelocity),
              "observation preserves complete target and free-top state");
    }
}

} // namespace

int main() {
    for (auto mode : {Dimension::Flat, Dimension::Layered, Dimension::Space}) {
        const std::string dim = mode == Dimension::Flat ? "2D" : mode == Dimension::Layered ? "2.5D" : "3D";
        label = dim;
        controls(mode);
        initialTangencyAndReentry(mode);
        noInfluence(mode);
        mixedMotion(mode);
        for (bool sensor : {false, true})
            for (bool box : {false, true})
                for (int sign : {1, -1})
                    for (bool reverse : {false, true}) {
                        label = dim + (sensor ? " trigger" : " solid") + (box ? " box" : " sphere") +
                                (sign == 1 ? " forward" : " reverse") + (reverse ? " moving" : "");
                        faceStrike(mode, sensor, box, sign, reverse);
                    }
        for (bool touches : {false, true}) {
            label = dim + (touches ? " tip hit" : " tip miss");
            rim(mode, touches);
        }
    }
    for (bool sensor : {false, true}) {
        label = sensor ? "3D tilted trigger" : "3D tilted solid";
        faceStrike(Dimension::Space, sensor, false, 1, false, 30 * rad);
        faceStrike(Dimension::Space, sensor, false, -1, true, 30 * rad);
    }
    for (bool touches : {false, true}) {
        label = touches ? "3D upper edge hit" : "3D upper edge miss";
        edge3D(touches);
    }
    std::cout << "Peak angular contact errors, normal " << peakNormal << ", point " << peakPoint
              << " m, normal impulse " << peakImpulse << " N s\n";
    std::cout << checks << " rotation checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
