#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace meridian {
// Stable IDs keep entity references intact when a designer renames an action.
struct Action {
    uint32_t id = 0;
    std::string name;
    std::vector<std::string> bindings;
    bool operator==(const Action&) const = default;
};
enum class ResponseKind { Accelerate, OnPress, OnRelease };
} // namespace meridian
