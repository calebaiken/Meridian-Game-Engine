#pragma once
#include "engine/scene.hpp"
#include <array>
#include <cstddef>
#include <memory>
#include <optional>

namespace meridian {
struct Contact {
    uint32_t a, b; // Entity IDs in ascending order.
    Vec3 normal;   // Unit vector from a toward b.
    float depth;   // Maximum penetration before separation in this tick.
    Vec3 point{};  // Manifold centroid in world metres, Z = 0 in planar modes.
    uint32_t pointCount = 1;
    float normalImpulse = 0; // Sum of resolved normal impulses in N s during the tick.
};

struct PhysicsStats {
    uint32_t substeps = 0;
    uint32_t sweepEvents = 0;
    bool substepLimit = false, sweepLimit = false, spinLimit = false;
};

struct RayHit {
    uint32_t id;
    Vec3 point, normal;
    float distance;
};

class Physics {
  public:
    Physics();
    ~Physics();
    Physics(Physics&&) noexcept;
    Physics& operator=(Physics&&) noexcept;
    Physics(const Physics&);
    Physics& operator=(const Physics&);

    // Integrate up to 250 ms of frame time. Returns the number of fixed ticks.
    int advance(Scene& scene, double seconds);
    void step(Scene& scene);
    void reset();
    [[nodiscard]] std::optional<RayHit> raycast(const Scene& scene, Vec3 origin, Vec3 direction,
                                                float maxDistance) const;
    // World-space SI units. An omitted application point acts at the center of mass.
    bool applyImpulse(Scene&, uint32_t id, Vec3 impulse, std::optional<Vec3> point = {}) const;
    bool applyForce(Scene&, uint32_t id, Vec3 force, float seconds, std::optional<Vec3> point = {}) const;
    bool applyAngularImpulse(Scene&, uint32_t id, Vec3 angularImpulse) const;
    bool applyTorque(Scene&, uint32_t id, Vec3 torque, float seconds) const;
    std::vector<Contact> contacts; // Unique pairs from the most recent completed tick.
    PhysicsStats stats;

  private:
    struct Proxy {
        Entity* entity;
        Vec3 half, previous;
        float inverseMass, left = 0, right = 0;
        // One-based contact indices survive both broad phase reordering
        // and growth of the contacts vector. Zero means unsupported.
        std::array<std::size_t, 3> support{};
        std::size_t nextMoving = 0;
    };
    struct Load {
        std::size_t upper, lower;
    };
    // Scratch space is retained between ticks, entity pointers are not.
    std::vector<Proxy> proxies_;
    struct Workspace;
    std::unique_ptr<Workspace> workspace_;
    double remainder_ = 0;
    bool solvePair(Proxy& a, Proxy& b, int dimensions, Vec3 gravity, float dt, bool firstPass,
                   std::vector<Load>& loads);
    void solve(const PhysicsSettings& settings, int dimensions, int sweepAxis, float dt);
    void rigidStep(Scene&, int dim, double dt);
    void finishContacts();
};
} // namespace meridian
