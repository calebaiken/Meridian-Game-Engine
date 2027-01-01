// Build this same fixture against each revision's own headers and library.
// See docs/qa-physics-trace.md for byte layout and comparison instructions.
#include "engine/physics.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <unistd.h>
#endif

namespace {
using namespace meridian;
using U = std::uint32_t;
static_assert(std::endian::native == std::endian::little);
static_assert(std::numeric_limits<float>::is_iec559 && std::numeric_limits<double>::is_iec559);
enum Mode : U { Locked, Rotating, StaticOnly, SensorOnly, Kinematic, Sweep };

void enableBinaryOutput() {
#ifdef _WIN32
    const int fd = _fileno(stdout);
    if (fd < 0 || _isatty(fd))
        throw std::runtime_error("redirect --binary to a pipe or regular file");
    if (_setmode(fd, _O_BINARY) == -1)
        throw std::runtime_error("cannot enable binary output");
#else
    const int fd = fileno(stdout);
    if (fd < 0 || isatty(fd))
        throw std::runtime_error("redirect --binary to a pipe or regular file");
#endif
}

struct Record {
    bool binary;
    std::vector<U> words;
    std::uint64_t frames = 0, entities = 0, contacts = 0, sensorHits = 0, fields = 0, substeps = 0,
                  negativeZeros = 0, bytes = 0;
    explicit Record(bool emit) : binary(emit) {}
    void f(float v) {
        if (!std::isfinite(v))
            throw std::runtime_error("nonfinite component");
        const U u = std::bit_cast<U>(v);
        negativeZeros += u == 0x80000000u;
        words.push_back(u);
    }
    void v(Vec3 x) {
        f(x.x);
        f(x.y);
        f(x.z);
    }
    void add(U seed, U n, U mode, U pass, U k, const Scene& s, const Physics& p) {
        const auto& a = p.stats;
        const auto time = std::bit_cast<std::uint64_t>(p.time());
        const U live = U(std::count_if(s.entities.begin(), s.entities.end(),
                                       [](const auto& e) { return e.enabled && e.body != Body::None; }));
        if (live != n)
            throw std::runtime_error("active count");
        words = {seed,
                 n,
                 mode,
                 pass,
                 k,
                 U(s.dimension),
                 U(s.entities.size()),
                 U(p.contacts.size()),
                 U(time),
                 U(time >> 32),
                 a.substeps,
                 a.sweepEvents,
                 a.angularSweeps,
                 a.substepLimit,
                 a.sweepLimit,
                 a.spinLimit,
                 a.angularSweepLimit,
                 a.fields.bodies,
                 a.fields.contributions,
                 a.fields.limited,
                 a.fields.aggregateLimits};
        for (const auto& e : s.entities) {
            words.push_back(e.id);
            v(e.position);
            v(e.size);
            v(e.rotation);
            v(e.velocity);
            v(e.angularVelocity);
        }
        std::pair<U, U> previous{};
        for (const auto& c : p.contacts) {
            std::pair key{c.a, c.b};
            if (key <= previous || c.a >= c.b)
                throw std::runtime_error("noncanonical pair stream");
            previous = key;
            words.push_back(c.a);
            words.push_back(c.b);
            v(c.normal);
            f(c.depth);
            v(c.point);
            words.push_back(c.pointCount);
            f(c.normalImpulse);
            words.push_back(c.sensor);
            sensorHits += c.sensor;
        }
        if (binary && std::fwrite(words.data(), sizeof(U), words.size(), stdout) != words.size())
            throw std::runtime_error("trace write failed");
        bytes += words.size() * sizeof(U);
        ++frames;
        entities += s.entities.size();
        contacts += p.contacts.size();
        fields += a.fields.contributions;
        substeps += a.substeps;
    }
};

Scene initial(U seed, U d, U mode, U n, U pass, std::mt19937& gen) {
    auto noise = [&] { return (int(gen() % 129) - 64) / 64.f; };
    Scene s;
    s.dimension = Dimension(d);
    s.physics.hz = 64;
    s.physics.iterations = int(pass);
    s.physics.maxSubsteps = 6;
    s.physics.continuous = mode == Sweep;
    s.physics.gravity = {0, -13, -0.f};
    const U axis = d == 2 && (seed & 1) ? 2 : (d == 1 ? 1 : 0);
    U padding = (mode + d + seed) % 3 == 0 ? 0u : ((mode + d + seed) % 3 == 1 ? 13u : 197u);
    for (U i = 0; i < n + padding; ++i) {
        auto& e = s.entities.emplace_back();
        e.id = 1 + (i * 89) % 1021;
        e.body = i % 6 == 0 ? Body::Static : i % 11 == 0 ? Body::Kinematic : Body::Dynamic;
        if (i == 0 && n == 1)
            e.body = Body::Dynamic;
        if (mode == StaticOnly)
            e.body = Body::Static;
        if (mode == Kinematic && e.body == Body::Dynamic)
            e.body = Body::Kinematic;
        e.sensor = mode == SensorOnly || i % 9 == 3 || i % 12 == 6 || i % 22 == 11;
        e.rotateBody = mode == Rotating || (e.sensor && i % 5 != 1) || (mode == StaticOnly && i % 2);
        e.collider = i % 7 == 5 ? Collider::Sphere : Collider::Box;
        e.mass = 1.f + float(gen() % 9) / 4;
        e.friction = float(gen() % 5) / 8;
        e.restitution = float(gen() % 4) / 8;
        e.category = 1u << (i % 3);
        e.mask = i % 5 == 4 ? 5u : 7u;
        e.size = {1.f + .125f * noise(), 1, 1};
        // Repeated ties, overlapping columns, interleaved static and moving intervals.
        e.position[axis] = float(i / 6) * 1.05f;
        e.position[(axis + 1) % (d == 2 ? 3 : 2)] = float(i % 6) * .88f;
        if (i % 3)
            e.position[axis] += .125f * noise();
        if (d < 2)
            e.position.z = i % 2 ? -0.f : float(i % 8);
        e.velocity = {noise() * 3, noise() * 2, d == 2 ? noise() : -0.f};
        if (i == 22 && !e.sensor)
            e.velocity[axis] = -110;
        if (i == 1 && mode != Sweep)
            e.velocity[axis] = 76;
        if (i == 2)
            e.velocity[axis] = -36;
        if (e.rotateBody) {
            e.rotation = {0, d == 2 ? noise() * 15 : -0.f, noise() * 20};
            e.angularVelocity = {d == 2 ? noise() * 42 : 0, -0.f, noise() * 87};
        }
        if (i >= n) {
            e.enabled = bool(i % 2);
            if (e.enabled)
                e.body = Body::None;
            e.rotateBody = true;
        }
    }
    return s;
}

void run(Record& r, Physics& p, U seed, U d, U mode, U n, U pass) {
    // Identical starting configurations for the three iteration budgets.
    std::mt19937 gen(seed + 7919 * n + 17 * mode + 71 * d);
    auto s = initial(seed, d, mode, n, pass, gen);
    p.reset();
    for (U k = 0; k < 6; ++k) {
        if (k == 1 || k == 4) {
            ForceField f;
            f.kind = k == 1 ? FieldKind::Directional : FieldKind::Vortex;
            f.id = 8 - k;
            f.direction = {1, .5f, 1};
            f.radius = 48;
            f.strength = 3;
            f.mask = 5;
            s.fields.push_back(f);
        }
        if (k == 5)
            s.fields.clear();
        if (k == 2)
            std::reverse(s.entities.begin(), s.entities.end());
        if (k == 3)
            for (auto& e : s.entities)
                if (e.enabled && e.body != Body::None && e.id % 7 == 3) {
                    e.body = e.body == Body::Static ? Body::Kinematic : Body::Static;
                    e.sensor = !e.sensor;
                }
        if (k == 0 || k == 4)
            std::shuffle(s.entities.begin(), s.entities.end(), gen);
        p.step(s);
        r.add(seed, n, mode, pass, k, s, p);
    }
}
} // namespace

int main(int argc, char** argv) try {
    const bool binary = argc == 2 && std::string_view(argv[1]) == "--binary";
    if (argc != 1 && !binary) {
        std::cerr << "Usage: physics-trace [--binary]\n";
        return 2;
    }
    if (binary)
        enableBinaryOutput();
    Record r(binary);
    Physics p;
    for (U seed : {0x92e4506du, 0x9cf608f2u})
        for (U d : {0u, 1u, 2u})
            for (U mode : {Locked, Rotating, StaticOnly, SensorOnly, Kinematic, Sweep})
                for (U n : {1u, 63u, 64u, 65u, 66u, 128u})
                    for (U pass : {1u, 7u, 32u})
                        run(r, p, seed, d, mode, n, pass);
    if (binary && (std::fflush(stdout) != 0 || std::ferror(stdout)))
        throw std::runtime_error("trace flush failed");
    std::cerr << "sizeof Physics/Entity " << sizeof(Physics) << "/" << sizeof(Entity) << " frames "
              << r.frames << " substeps " << r.substeps << " entity rows " << r.entities << " contacts "
              << r.contacts << " sensor hits " << r.sensorHits << " field contributions " << r.fields
              << " negative-zero floats " << r.negativeZeros << " trace bytes " << r.bytes << "\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "physics-trace failed: " << e.what() << '\n';
    return 1;
}
