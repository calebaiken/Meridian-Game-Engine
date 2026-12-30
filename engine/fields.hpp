#pragma once
#include "engine/scene.hpp"
#include <span>

namespace meridian {
inline constexpr std::size_t maxFields = 64;
inline constexpr float maxFieldAcceleration = 10000; // m/s², all local fields combined

struct FieldSample {
    Vec3 deltaVelocity{}; // World m/s to add before ordinary gravity and damping.
    uint32_t contributions = 0, limited = 0;
    bool aggregateLimit = false;
};

struct FieldStats {
    uint32_t bodies = 0;          // Dynamic targets reached by at least one source.
    uint32_t contributions = 0;   // Source and target pairs with positive weight.
    uint32_t limited = 0;         // Pairs limited by their source's acceleration cap.
    uint32_t aggregateLimits = 0; // Bodies limited by the combined acceleration cap.
};

// Validate every source, including disabled entries. Invalid input throws
// std::invalid_argument. No external state or source history is required.
void validateFields(std::span<const ForceField> fields, Dimension dimension);
// Check the active sources and their eligible targets without applying forces.
// Use this before changing velocities that will feed the same physics tick.
void preflightFields(const Scene&, double time, double dt);

// time is the start of the fixed tick in seconds. 0 < dt <= 1 second.
// Sample at the target center, holding its pose fixed over the tick.
[[nodiscard]] FieldSample sampleFields(std::span<const ForceField> fields, Dimension dimension,
                                       const Entity& target, double time, double dt);

// Apply one simultaneous velocity update per affected target. Positions,
// angular velocities, world gravity and the simulation clock are untouched.
[[nodiscard]] FieldStats applyFields(Scene& scene, double time, double dt);
} // namespace meridian
