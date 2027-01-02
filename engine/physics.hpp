#pragma once
#include "engine/fields.hpp"
#include "engine/tick_clock.hpp"
#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>

namespace meridian {
constexpr uint32_t allCategories = 0x7fffffffu;

// Membership and acceptance are independent. Both participants must agree.
constexpr bool collisionAllowed(const auto& a, const auto& b) {
    return (a.category & b.mask) != 0 && (b.category & a.mask) != 0;
}

struct QueryFilter {
    uint32_t category = allCategories, mask = allCategories;
    bool includeSensors = true;
    uint32_t ignore = 0; // Entity ID. Zero is never assigned to a scene entity.
    bool includeSolids = true;
    bool accepts(const Entity& target, bool sensor) const {
        return target.enabled && target.body != Body::None && target.id != ignore &&
               (sensor ? includeSensors : includeSolids) && collisionAllowed(*this, target);
    }
};

struct Contact {
    uint32_t a, b; // Entity IDs in ascending order.
    Vec3 normal;   // Unit vector from a toward b.
    float depth;   // Maximum penetration before separation in this tick.
    Vec3 point{};  // Manifold centroid in world metres, Z = 0 in planar modes.
    uint32_t pointCount = 1;
    float normalImpulse = 0; // Sum of resolved normal impulses in N s during the tick.
    bool sensor = false;     // At least one participant is a non-solid sensor.
};

struct PhysicsStats {
    uint32_t substeps = 0;
    uint32_t sweepEvents = 0;
    bool substepLimit = false, sweepLimit = false, spinLimit = false;
    uint32_t angularSweeps = 0;     // Rotating pair searches, including sensors.
    bool angularSweepLimit = false; // At least one interval could not be classified.
    FieldStats fields{};            // Contributions and clipping across all targets.
};

struct RayHit {
    uint32_t id;
    Vec3 point, normal;
    float distance;
    bool sensor = false;
};

struct SphereCastHit {
    uint32_t id;
    Vec3 center;                                 // Probe center at first contact, in world metres.
    Vec3 point;                                  // Nearest point on the target surface.
    Vec3 normal;                                 // Outward target normal. A zero-radius cast follows raycast.
    float distance;                              // Center travel in metres, independent of direction scale.
    bool sensor = false, initialOverlap = false; // Includes initial tangency.
};

struct SphereCastQuery {
    Vec3 origin{}, direction{};
    float maxDistance = 0, radius = 0;
    QueryFilter filter{};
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
    [[nodiscard]] double time() const { return clock_.time(); }
    [[nodiscard]] std::optional<RayHit> raycast(const Scene& scene, Vec3 origin, Vec3 direction,
                                                float maxDistance) const;
    [[nodiscard]] std::optional<RayHit> raycast(const Scene&, Vec3 origin, Vec3 direction, float maxDistance,
                                                QueryFilter filter) const;
    // Cast a sphere against frozen colliders. Planar scenes cast an XY disk
    // and retain origin.z. Range and radius are in metres. Zero radius is a ray.
    [[nodiscard]] std::optional<SphereCastHit> sphereCast(const Scene&, Vec3 origin, Vec3 direction,
                                                          float maxDistance, float radius,
                                                          QueryFilter filter = {}) const;
    // One scalar-equivalent result per query in input order. Misses and
    // invalid queries clear their slot. Unequal lengths throw std::invalid_argument
    // before writing any output. Matching spans need no heap storage.
    void sphereCastBatch(const Scene&, std::span<const SphereCastQuery> queries,
                         std::span<std::optional<SphereCastHit>> hits) const;
    // Read geometry at current transforms or inspect the last completed tick.
    // Both queries filter the other entity and use the pair's sensor status.
    [[nodiscard]] std::vector<Contact> overlaps(const Scene&, uint32_t id, QueryFilter filter = {}) const;
    [[nodiscard]] std::vector<Contact> contactsFor(const Scene&, uint32_t id, QueryFilter filter = {}) const;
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
        float inverseMass;
        bool fixed, rotatingSensor;
        // Per-axis motion from a gravity kick or its transmitted load,
        // tracked only for locked worlds with custom body gravity.
        uint8_t gravityMotion = 0;
        float left = 0, right = 0;
        // One-based contact indices survive both broad phase reordering
        // and growth of the contacts vector. Zero means unsupported.
        std::array<std::size_t, 3> support{};
        std::size_t nextMoving = 0;
        void updateBounds(int axis) {
            const auto center = entity->position[axis];
            left = center - half[axis];
            right = center + half[axis];
        }
    };
    struct Load {
        std::size_t upper, lower;
    };
    // Scratch space is retained between ticks, entity pointers are not.
    std::vector<Proxy> proxies_;
    std::vector<Load> loads_; // Support links for one locked-body substep.
    struct Workspace;
    std::unique_ptr<Workspace> workspace_;
    double remainder_ = 0;
    detail::TickClock clock_;
    bool solvePair(Proxy& a, Proxy& b, int dimensions, Vec3 gravity, float dt, bool firstPass);
    void solve(const PhysicsSettings& settings, int dimensions, int sweepAxis, float dt);
    void rigidStep(Scene&, int dim, double dt);
    static std::optional<Contact> overlap(const Entity&, const Entity&, int dim);
    void finishContacts();
};
} // namespace meridian
