#pragma once
#include <cstddef>

namespace meridian {
struct Scene;
struct Tick;

inline constexpr std::size_t maxEntityResponses = 32;
inline constexpr std::size_t maxSceneResponses = 65536;
inline constexpr float maxResponseComponent = 10000;

// Check references, kinds, vectors and budgets on every entity, including
// disabled and non-dynamic ones. Malformed records throw std::runtime_error.
void validateResponses(const Scene&);

// Called once per input snapshot, after beforeStep and before physics.
// Affects world linear velocity only. The caller owns the scene and tick.
void applyResponses(Scene&, const Tick&);
} // namespace meridian
