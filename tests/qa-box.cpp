// Independent local-space geometry and picking checks. No graphics device.
#include "engine/box.hpp"
#include "engine/assets.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <limits>
#include <new>
#include <optional>
#include <stdexcept>
#include <string_view>

// Ordinary C++ allocations on the calling thread, local to this executable.
namespace {
thread_local std::size_t allocations = 0;
}
void* operator new(std::size_t size) {
    ++allocations;
    if (auto* memory = std::malloc(size ? size : 1))
        return memory;
    throw std::bad_alloc{};
}
void* operator new[](std::size_t size) {
    return ::operator new(size);
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete[](void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}

namespace {
using namespace meridian;
using enum BoxFace;
constexpr std::array faces{NegativeX, PositiveX, NegativeY, PositiveY, NegativeZ, PositiveZ};
constexpr float inf = std::numeric_limits<float>::infinity();
constexpr float nanValue = std::numeric_limits<float>::quiet_NaN();
constexpr double sentinel = -99.25;
int checks = 0, failures = 0, meshes = 0, rays = 0;
BoxTaper context{};
void check(bool ok, std::string_view message) {
    ++checks;
    if (!ok && ++failures <= 12)
        std::cerr << "FAIL face " << int(context.face) << " scale " << context.scale << " " << message
                  << '\n';
}
template <class F> void rejects(F operation, std::string_view name) {
    try {
        operation();
        check(false, name);
    } catch (const std::invalid_argument&) {
        check(true, name);
    }
}
struct V {
    double x = 0, y = 0, z = 0;
};
V vec(Vec3 v) {
    return {v.x, v.y, v.z};
}
Vec3 fp(V v) {
    return {float(v.x), float(v.y), float(v.z)};
}
V operator+(V a, V b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
V operator-(V a, V b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
V operator*(V a, double k) {
    return {a.x * k, a.y * k, a.z * k};
}
V cross(V a, V b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double dot(V a, V b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
double norm(V v) {
    return std::sqrt(dot(v, v));
}
V unit(V v) {
    return v * (1 / norm(v));
}
V axis(BoxFace f) {
    constexpr V axes[] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
    return axes[int(f)];
}
struct Plane {
    V normal;
    double h;
};
Plane support(BoxTaper b, BoxFace f) {
    const auto a = axis(b.face), n = axis(f);
    if (dot(n, a) != 0)
        return {n, .5};
    // At axial coordinate x the cross section has half-width
    // (1+s)/4 - (1-s)x/2, from 1/2 at the base to s/2 at the cap.
    return {n + a * ((1. - b.scale) / 2), (1. + b.scale) / 4};
}
int corner(Vec3 p) {
    return int(p.x > 0) + 2 * int(p.y > 0) + 4 * int(p.z > 0);
}
Vec3 expectedCorner(BoxTaper b, int id) {
    V p{id & 1 ? .5 : -.5, id & 2 ? .5 : -.5, id & 4 ? .5 : -.5};
    const auto a = axis(b.face);
    if (dot(p, a) > 0)
        p = a * .5 + (p - a * .5) * b.scale;
    return fp(p);
}
int uvCorner(BoxFace face, Vec3 p) {
    const bool x = p.x > 0, y = p.y > 0, z = p.z > 0;
    // Encode u + 2v independently of the order of triangles or vertex records.
    const int labels[] = {!z + 2 * !y, z + 2 * !y, x + 2 * z, x + 2 * !z, x + 2 * !y, !x + 2 * !y};
    return labels[int(face)];
}
bool same(const Mesh& x, const Mesh& y) {
    if (x.indices != y.indices || x.vertices.size() != y.vertices.size())
        return false;
    for (std::size_t i = 0; i < x.vertices.size(); ++i) {
        const auto& a = x.vertices[i];
        const auto& b = y.vertices[i];
        if (a.position != b.position || a.normal != b.normal || a.tangent != b.tangent ||
            a.handedness != b.handedness || a.u != b.u || a.v != b.v || a.u1 != b.u1 || a.v1 != b.v1 ||
            a.color != b.color)
            return false;
    }
    return true;
}

void geometry(BoxTaper taper, const Mesh& original) {
    context = taper;
    ++meshes;
    const auto mesh = taperedBox(taper);
    const auto& vs = mesh.vertices;
    const auto& is = mesh.indices;
    const bool layout = vs.size() == 24 && is.size() == 36 && is == original.indices &&
                        std::all_of(is.begin(), is.end(), [](auto i) { return i < 24; });
    check(layout, "six separate charts with the original triangle indices");
    if (!layout)
        return;
    check(same(mesh, taperedBox(taper)), "repeatable positions, normals, tangents and UV records");
    if (taper.scale == 1)
        check(same(mesh, original), "identity matches the unmodified primitive");
    struct Edge {
        int uses = 0, balance = 0;
        unsigned mask = 0;
    };
    Edge edges[8][8]{};
    int copies[8]{}, chart[24]{};
    unsigned incident[8]{}, uvMask[6]{};
    double area[6]{}, volume = 0;
    V moment{}, du[24]{}, dv[24]{};
    bool inside = true, exactCorners = true;
    for (const auto& v : vs) {
        const int id = corner(v.position);
        ++copies[id];
        exactCorners &= v.position == expectedCorner(taper, id);
        for (auto f : faces) {
            const auto p = support(taper, f);
            inside &= dot(p.normal, vec(v.position)) <= p.h + 1e-13;
        }
    }
    check(exactCorners && std::all_of(std::begin(copies), std::end(copies), [](int n) { return n == 3; }),
          "exact continuity at all eight corners across three charts");
    check(inside, "all vertices lie in all six analytical half-spaces");
    if (!exactCorners)
        return;
    bool outward = true, consistent = true;
    for (int j = 0; j < 36; j += 3) {
        const auto a = vec(vs[is[j]].position), b = vec(vs[is[j + 1]].position),
                   c = vec(vs[is[j + 2]].position);
        const auto twice = cross(b - a, c - a);
        const double weight = norm(twice);
        int face = -1;
        for (auto f : faces) {
            const auto p = support(taper, f);
            if (dot(p.normal, a) == p.h && dot(p.normal, b) == p.h && dot(p.normal, c) == p.h) {
                check(face < 0, "a triangle belongs to a single supporting plane");
                face = int(f);
            }
        }
        check(face >= 0 && weight > 0, "nondegenerate planar triangle");
        if (face < 0 || !(weight > 0))
            return;
        outward &= norm(unit(twice) - unit(support(taper, faces[face]).normal)) < 1e-12;
        area[face] += weight / 2;
        const double tetra = dot(a, cross(b, c)) / 6;
        volume += tetra;
        moment = moment + (a + b + c) * (tetra / 4);
        // Each UV triangle has one horizontal and one vertical edge.
        // Orient those edges toward increasing u and v before area weighting.
        V u{}, v{};
        for (int i = 0; i < 3; ++i) {
            const auto& p = vs[is[j + i]];
            const auto& q = vs[is[j + (i + 1) % 3]];
            const auto delta = vec(q.position) - vec(p.position);
            if (p.v == q.v)
                u = delta * (q.u - p.u);
            if (p.u == q.u)
                v = delta * (q.v - p.v);
            const int l = corner(p.position), r = corner(q.position);
            auto& edge = edges[std::min(l, r)][std::max(l, r)];
            ++edge.uses;
            edge.balance += l < r ? 1 : -1;
            edge.mask |= 1u << face;
        }
        for (int i = 0; i < 3; ++i) {
            const int index = int(is[j + i]);
            consistent &= chart[index] == 0 || chart[index] == face + 1;
            chart[index] = face + 1;
            du[index] = du[index] + u * weight;
            dv[index] = dv[index] + v * weight;
        }
    }
    check(outward && consistent, "outward winding with no shared index across sharp edges");
    const double s = taper.scale, k = (1 - s) / 2;
    const double expectedVolume = (1 + s + s * s) / 3;
    check(std::abs(volume - expectedVolume) < 1e-12, "integrated square-frustum volume");
    check(norm(moment - axis(taper.face) * ((s * s - 1) / 12)) < 1e-12, "signed axial first moment");
    bool frames = true, uv = true;
    for (int i = 0; i < 24; ++i) {
        const auto& v = vs[i];
        const int face = chart[i] - 1;
        if (face < 0) {
            check(false, "unreferenced vertex");
            return;
        }
        const auto f = faces[face];
        incident[corner(v.position)] |= 1u << face;
        const int label = uvCorner(f, v.position);
        uv &= v.u == float(label & 1) && v.v == float(label >> 1) && v.u1 == 0 && v.v1 == 0 &&
              v.color == 0xffffffffu;
        uvMask[face] |= 1u << label;
        const auto n = vec(v.normal), t = vec(v.tangent);
        frames &= norm(n - unit(support(taper, f).normal)) < 2e-6 && norm(t - unit(du[i])) < 3e-6 &&
                  std::abs(dot(n, t)) < 2e-6 && v.handedness == 1 &&
                  dot(cross(n, t) * v.handedness, dv[i]) > 0;
    }
    check(frames, "outward unit normals, increasing U tangents and positive V handedness");
    check(uv && std::all_of(std::begin(uvMask), std::end(uvMask), [](auto m) { return m == 15; }),
          "all six charts retain the original UV orientation and coverage");
    for (auto f : faces) {
        const double alignment = dot(axis(f), axis(taper.face));
        const double want = alignment == 1 ? s * s : alignment == -1 ? 1 : (1 + s) * std::hypot(1., k) / 2;
        check(std::abs(area[int(f)] - want) < 1e-12, "analytical cap or trapezoid area");
    }
    bool closed = true;
    int seams = 0, diagonals = 0;
    for (int l = 0; l < 8; ++l) {
        closed &= std::popcount(incident[l]) == 3;
        for (int r = l + 1; r < 8; ++r) {
            const auto& e = edges[l][r];
            if (!e.uses)
                continue;
            const int changed = std::popcount(unsigned(l ^ r));
            seams += int(changed == 1);
            diagonals += int(changed == 2);
            closed &= e.uses == 2 && e.balance == 0 && std::popcount(e.mask) == 3 - changed;
        }
    }
    check(closed && seams == 12 && diagonals == 6, "two opposite uses of every welded edge and diagonal");
}

struct Hit {
    std::optional<BoxFace> face;
    double t = sentinel;
    bool exactTime = false;
};
void ray(BoxTaper b, Vec3 o, Vec3 d, Hit expected, std::string_view why) {
    ++rays;
    context = b;
    double t = sentinel;
    const auto got = boxFaceHit(b, o, d, t);
    const auto plain = boxFaceHit(b, o, d);
    const double tol =
        expected.exactTime ? 0 : 32 * std::numeric_limits<double>::epsilon() * std::abs(expected.t);
    const bool parameter = expected.face ? t >= 0 && std::abs(t - expected.t) <= tol : t == sentinel;
    const bool ok = got == expected.face && plain == got && parameter;
    check(ok, why);
    if (!ok && failures <= 12)
        std::cerr << "  origin " << o.x << " " << o.y << " " << o.z << " direction " << d.x << " " << d.y
                  << " " << d.z << " expected face " << (expected.face ? int(*expected.face) : -1) << " t "
                  << expected.t << " got " << (got ? int(*got) : -1) << " t " << t << '\n';
}

void axialRays(BoxTaper b) {
    const auto a = axis(b.face);
    const auto base = faces[int(b.face) ^ 1];
    for (auto f : faces) {
        const auto n = axis(f);
        const auto h = support(b, f).h;
        for (float scale :
             {.125f, 7.25f, std::numeric_limits<float>::denorm_min(), std::numeric_limits<float>::max()}) {
            const auto d = fp(n * scale);
            ray(b, {}, d, {f, h / scale}, "inside selects the outgoing face");
            ray(b, fp(n * -2), d, {faces[int(f) ^ 1], (2 - h) / scale}, "outside selects first boundary");
            ray(b, fp(n * 2), d, {}, "external ray travels away");
        }
        if (dot(n, a) != 0)
            continue;
        const float r = b.scale / 2, beyond = std::nextafter(r, inf);
        const auto towards = fp(a * -1);
        ray(b, fp(a * 2 + n * std::nextafter(r, 0.f)), towards, {b.face, 1.5}, "one float inside cap");
        ray(b, fp(a * 2 + n * r), towards, {std::min(b.face, f), 1.5}, "cap and side tie");
        Hit outside;
        if (beyond == .5f)
            outside = {std::min(base, f), 2.5};
        else if (beyond < .5f)
            outside = {f, 1.5 + 2. * (beyond - r) / (1. - b.scale)};
        ray(b, fp(a * 2 + n * beyond), towards, outside, "one float outside cap");
        ray(b, fp(a * .5 + n * r), fp(n), {std::min(b.face, f), 0}, "outward at cap edge");
        for (auto g : faces) {
            const auto m = axis(g);
            if (dot(m, n) != 0 || dot(m, a) != 0 || g < f)
                continue;
            const auto lowest = std::min({b.face, f, g});
            const auto corner = (n + m) * r;
            ray(b, fp(a * 2 + corner), towards, {lowest, 1.5}, "corner approached from outside");
            ray(b, fp(a * .5 + corner), fp((a + n + m) * -1), {lowest, 0}, "inward from corner");
        }
    }
}

void specialRays() {
    constexpr BoxTaper b{PositiveY, .5f};
    // At y=0 the side widths are 3/8. The line x+z=3/4 touches a single edge.
    ray(b, {1, 0, -.25f}, {-1, 0, 1}, {PositiveX, .625}, "isolated grazing contact");
    ray(b, {1, 0, std::nextafter(-.25f, 0.f)}, {-1, 0, 1}, {}, "one float outside a grazing line");
    ray(b, {1, 0, std::nextafter(-.25f, -1.f)}, {-1, 0, 1}, {PositiveX, .625}, "one float inside");
    ray(b, {.125f, 1, 0}, {.25f, -1, 0}, {PositiveX, .5}, "coplanar extension enters at the cap");
    ray(b, {.375f, 0, 0}, {-.25f, 1, 0}, {PositiveX, 0}, "slide along a sloped side");
    // One ULP outside x+y/4=3/8. One, two or three ULPs of transverse
    // drift per second respectively miss, graze or hit the side first.
    const Vec3 justOutside{std::nextafter(.375f, 1.f), 0, 0};
    constexpr float step = 0x1p-25f;
    ray(b, justOutside, {-.25f, 1, 0}, {}, "parallel exterior");
    ray(b, justOutside, {-.25f - step, 1, 0}, {}, "near-parallel miss");
    ray(b, justOutside, {-.25f - 2 * step, 1, 0}, {PositiveX, .5}, "near-parallel edge");
    ray(b, justOutside, {-.25f - 3 * step, 1, 0}, {PositiveX, 1. / 3}, "near-parallel hit");
    // At x=-2 the ray starts on the extension of the cap. Any positive
    // transverse component immediately leaves the closed half-space. The
    // difference vanishes if a solver rounds .5 + 2*drift before clipping.
    constexpr float drift = 0x1p-60f;
    ray(b, {-2, .5f, 0}, {1, drift, 0}, {}, "tiny outward drift above the cap");
    ray(b, {-2, .5f, 0}, {1, 0, 0}, {NegativeX, 1.75}, "parallel to the cap");
    ray(b, {-2, .5f, 0}, {1, -drift, 0}, {NegativeX, 1.75}, "tiny inward drift below the cap");
    // Repeat on a sloped side. Exact coplanarity and tiny inward drift
    // hit at the same time but must yield different incident face labels.
    ray(b, {.375f, 0, -2}, {drift, 0, 1}, {}, "tiny drift outside a sloped face");
    ray(b, {.375f, 0, -2}, {0, 0, 1}, {PositiveX, 1.625}, "coplanar sloped face wins an edge tie");
    ray(b, {.375f, 0, -2}, {-drift, 0, 1}, {NegativeZ, 1.625}, "tiny drift inside a sloped face");
    // The distinct entry and exit times round to the same double. At the
    // incoming cap x=y/4=1/8. A one-float slope change misses by many units.
    constexpr float remote = 0x1p80f;
    ray(b, {remote, 4 * remote, 0}, {-1, -4, 0}, {PositiveY, double(remote)},
        "distant cap survives cancellation");
    ray(b, {remote, 4 * remote, 0}, {-1, std::nextafter(-4.f, -5.f), 0}, {}, "distant nearly collinear miss");
    ray(b, {remote, 2 * remote, 0}, {-1, -2, 0}, {PositiveX, double(remote)}, "distant simultaneous edge");
    ray(b, {}, {}, {}, "zero ray inside");
    ray(b, {0, .5f, 0}, {-0.f, 0, 0}, {}, "zero ray on a face");
    for (float bad : {inf, -inf, nanValue})
        for (int i = 0; i < 3; ++i) {
            Vec3 v{};
            v[i] = bad;
            ray(b, v, {1, 1, 1}, {}, "nonfinite origin");
            ray(b, {}, v, {}, "nonfinite direction");
        }
}

void orderedCrossings() {
    constexpr BoxTaper b{PositiveY, .5f};
    constexpr Vec3 towardEdge{.5f, 1, 0}, alongEdge{1, 0, -1};
    // The +Y exit is at 1/2 and the +X exit at 1/2 - 4*x/3.
    // For the two smaller offsets the reported binary64 parameter alone
    // cannot distinguish the faces. Their input coordinates still can.
    for (float delta : {0x1p-48f, 0x1p-60f, std::numeric_limits<float>::denorm_min()}) {
        ray(b, {-delta, 0, 0}, towardEdge, {PositiveY, .5, true}, "earlier cap beats lower side label");
        ray(b, {delta, 0, 0}, towardEdge, {PositiveX, .5 - 4. * delta / 3, true}, "earlier side exit");
        // The +Z entry is at 3/8. The +X exit is at 3/8 - x. An
        // arbitrarily short positive interval still enters through +Z.
        ray(b, {-delta, 0, .75f}, alongEdge, {PositiveZ, .375, true}, "narrow grazing interval enters on +Z");
        ray(b, {delta, 0, .75f}, alongEdge, {}, "disjoint crossings remain a miss");
        // Drift in the denominator of the crossing time instead of the
        // origin. At t=3/8 a positive y shrinks both transverse widths.
        ray(b, {0, 0, .75f}, {1, delta, -1}, {}, "positive axial velocity opens a grazing gap");
        ray(b, {0, 0, .75f}, {1, -delta, -1}, {PositiveZ, .375 / (1. + delta / 4.), true},
            "negative axial velocity opens a narrow interval");
    }
    ray(b, {}, towardEdge, {PositiveX, .5, true}, "exact simultaneous interior exit");
    ray(b, {0, 0, .75f}, alongEdge, {PositiveX, .375, true}, "exact grazing tie selects the lower face");

    // A genuine tie for which even a careful sum of rounded products
    // can choose the wrong face. At t=.5 the axial coordinate is zero,
    // and both side coordinates equal the exact half-width h. Each
    // starting coordinate below is exactly representable as a float.
    constexpr float scale = .05f, y = .1f, dx = .5f, dz = .505f;
    constexpr double h = (1. + scale) / 4;
    constexpr float x = float(h - dx / 2.), z = float(h - dz / 2.);
    static_assert(x + dx / 2. == h && z + dz / 2. == h);
    const auto initial = allocations;
    for (auto selected : faces) {
        const auto axial = axis(selected);
        const int j = int(selected) / 2;
        const auto early = faces[j == 0 ? 3 : 1], late = faces[j == 2 ? 3 : 5];
        const auto u = axis(early), v = axis(late);
        const auto origin = fp(axial * y + u * x + v * z);
        const auto motion = axial * (-2. * y) + u * dx + v * dz;
        for (int exponent : {-120, 0, 120}) {
            const auto direction = fp(motion * std::ldexp(1., exponent));
            ray({selected, scale}, origin, direction, {early, std::ldexp(.5, -exponent), true},
                "simultaneous sloping exits retain their multiplication residuals");
        }
    }
    check(allocations == initial, "close crossing comparisons need no ordinary C++ allocations");
}

// Exact integer oracle. Coordinates q are in sixteenths and s is 16 times
// the scale. Enumerate plane crossings and test each against every closed
// half-space. Integer cross products decide order, tangencies and ties.
using I = std::array<int, 3>;
Hit exactHit(BoxFace selected, int s, I q, I v) {
    const int a = int(selected) / 2, slope = (int(selected) % 2 ? 1 : -1) * (16 - s);
    int64_t gap[6], change[6];
    for (int i = 0; i < 6; ++i) {
        const int j = i / 2, normal = i % 2 ? 32 : -32;
        gap[i] = normal * q[j] + (j == a ? -256 : slope * q[a] - 8 * (16 + s));
        change[i] = normal * v[j] + (j == a ? 0 : slope * v[a]);
    }
    int64_t best = 0, divisor = 1;
    std::optional<BoxFace> face;
    for (int k = -1; k < 6; ++k) {
        // k=-1 is the ray origin, including a start on a parallel face.
        int64_t num = k < 0 ? 0 : -gap[k], den = k < 0 ? 1 : change[k];
        if (den < 0) {
            num = -num;
            den = -den;
        }
        if (!den || num < 0 || (face && num * divisor >= best * den))
            continue;
        int first = 6;
        bool inside = true;
        for (int f = 0; f < 6; ++f) {
            const auto signedGap = gap[f] * den + change[f] * num;
            inside &= signedGap <= 0;
            if (!signedGap)
                first = std::min(first, f);
        }
        if (inside && first < 6) {
            face = faces[first];
            best = num;
            divisor = den;
        }
    }
    return face ? Hit{face, double(best) / divisor} : Hit{};
}
void integerRays() {
    uint32_t state = 0x137c431du;
    auto draw = [&](int radius) {
        state = 1664525u * state + 1013904223u;
        return int(state % uint32_t(2 * radius + 1)) - radius;
    };
    int cases = 0, contacts = 0, starts = 0;
    const auto initial = allocations;
    for (auto face : faces)
        for (int s = 1; s <= 16; ++s) {
            const BoxTaper b{face, s / 16.f};
            for (int index = 0; index < 384; ++index) {
                I q{}, v{};
                for (int j = 0; j < 3; ++j) {
                    q[j] = draw(index % 3 == 0 ? 3 : index % 3 == 1 ? 48 : 10);
                    v[j] = index % 3 == 1 ? draw(3) - q[j] : draw(32);
                }
                if (v == I{})
                    v[0] = 1;
                auto hit = exactHit(face, s, q, v);
                ++cases;
                contacts += int(hit.face.has_value());
                starts += int(hit.t == 0);
                const Vec3 o{q[0] / 16.f, q[1] / 16.f, q[2] / 16.f};
                for (int power : {-4, -149, 120}) {
                    Vec3 d;
                    for (int i = 0; i < 3; ++i)
                        d[i] = std::ldexp(float(v[i]), power);
                    auto expected = hit;
                    if (expected.face)
                        expected.t = std::ldexp(hit.t, -4 - power);
                    ray(b, o, d, expected, "integer plane intersections at three direction scales");
                }
            }
        }
    const auto delta = allocations - initial;
    check(delta == 0, "valid picking needs no ordinary C++ allocations");
    check(starts > 0 && contacts > starts && contacts < cases,
          "corpus includes starts, crossings and misses");
    std::cout << cases << " exact integer rays, " << contacts << " hits including " << starts
              << " boundary starts, three magnitudes each, " << delta << " ordinary allocations\n";
}

void invalidTapers() {
    auto invalid = [](BoxTaper bad) {
        context = bad;
        double t = sentinel;
        rejects([&] { (void)taperedBox(bad); }, "invalid mesh taper");
        rejects([&] { (void)boxFaceHit(bad, {}, {0, 1, 0}); }, "invalid pick taper");
        rejects([&] { (void)boxFaceHit(bad, {}, {0, 1, 0}, t); }, "invalid parameterized pick taper");
        check(t == sentinel, "exception leaves ray parameter untouched");
    };
    for (float s : {std::nextafter(.05f, 0.f), -1.f, 0.f, std::nextafter(1.f, inf), inf, -inf, nanValue})
        invalid({PositiveY, s});
    for (int bad : {-1, 6, 9999}) {
        invalid({static_cast<BoxFace>(bad), 1});
        invalid({static_cast<BoxFace>(bad), .5f});
    }
}
} // namespace

int main() {
    try {
        check(minimumBoxScale == .05f && BoxTaper{} == BoxTaper{PositiveY, 1}, "default and scale limits");
        const auto original = primitive(Shape::Box, 0);
        for (auto f : faces)
            for (float s :
                 {.05f, std::nextafter(.05f, 1.f), .0625f, .25f, .5f, .73f, std::nextafter(1.f, 0.f), 1.f}) {
                geometry({f, s}, original);
                axialRays({f, s});
            }
        specialRays();
        orderedCrossings();
        integerRays();
        invalidTapers();
        std::cout << meshes << " meshes, " << rays << " ray pairs, " << checks << " box QA checks and "
                  << failures << " failures\n";
        return failures ? 1 : 0;
    } catch (const std::exception& e) {
        std::cerr << "Unexpected box QA error " << e.what() << '\n';
        return 1;
    }
}
