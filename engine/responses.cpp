#include "engine/responses.hpp"
#include "engine/fields.hpp"
#include "engine/input_map.hpp"
#include "engine/runtime.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace meridian {
namespace {
constexpr unsigned held = 1, pressed = 2, released = 4;

unsigned trigger(ResponseKind kind) {
    switch (kind) {
    case ResponseKind::Accelerate:
        return held;
    case ResponseKind::OnPress:
        return pressed;
    case ResponseKind::OnRelease:
        return released;
    }
    throw std::runtime_error("Unknown response kind");
}

// Resolve action names against this tick's frozen input once, after any
// callback edits. Sparse IDs need no large array and no cached scene pointers.
struct ActionIndex {
    struct Entry {
        uint32_t id;
        unsigned flags;
    };
    std::array<Entry, maxActions> entries;
    std::size_t count;
    bool active = false;

    ActionIndex(const Scene& scene, const ActionInput* input) : count(scene.actions.size()) {
        if (count > maxActions)
            throw std::runtime_error("Too many actions for response lookup");
        for (std::size_t i = 0; i < count; ++i) {
            const auto& action = scene.actions[i];
            if (!action.id || action.id > 0x7fffffffu)
                throw std::runtime_error("Invalid action ID for response lookup");
            unsigned flags = 0;
            if (input) {
                if (input->held(action.name))
                    flags |= held;
                if (input->pressed(action.name))
                    flags |= pressed;
                if (input->released(action.name))
                    flags |= released;
            }
            entries[i] = {action.id, flags};
            active = active || flags != 0;
        }
        const auto end = entries.begin() + count;
        std::sort(entries.begin(), end, [](const Entry& a, const Entry& b) { return a.id < b.id; });
        for (std::size_t i = 1; i < count; ++i)
            if (entries[i - 1].id == entries[i].id)
                throw std::runtime_error("Duplicate action ID for response lookup");
    }

    std::size_t resolve(uint32_t id) const {
        const auto end = entries.begin() + count;
        const auto it = std::lower_bound(entries.begin(), end, id,
                                         [](const Entry& e, uint32_t key) { return e.id < key; });
        if (it == end || it->id != id)
            throw std::runtime_error("Response references an unknown action ID");
        return std::size_t(it - entries.begin());
    }

    bool matches(const Response& r) const {
        return (entries[resolve(r.action)].flags & trigger(r.kind)) != 0;
    }
};

bool eligible(const Entity& e) {
    return e.enabled && e.body == Body::Dynamic;
}

void checkBatch(const Scene& scene, const ActionIndex& index, int velocityAxes = 0) {
    std::size_t remaining = maxSceneResponses;
    for (const auto& e : scene.entities) {
        if (e.responses.empty())
            continue;
        if (e.responses.size() > maxEntityResponses)
            throw std::runtime_error("An entity can contain at most 32 responses");
        if (e.responses.size() > remaining)
            throw std::runtime_error("A scene can contain at most 65536 responses");
        remaining -= e.responses.size();
        std::array<unsigned char, maxActions> seen{};
        for (const auto& r : e.responses) {
            const auto slot = index.resolve(r.action);
            const auto bit = trigger(r.kind);
            if (seen[slot] & bit)
                throw std::runtime_error("Duplicate response for an action and kind on one entity");
            seen[slot] |= static_cast<unsigned char>(bit);
            for (int i = 0; i < 3; ++i)
                if (!(std::abs(r.vector[i]) <= maxResponseComponent))
                    throw std::runtime_error("Response vector components must be finite and within +/-10000");
        }
        if (eligible(e))
            for (int i = 0; i < velocityAxes; ++i)
                if (!std::isfinite(e.velocity[i]))
                    throw std::runtime_error("Non-finite response target velocity");
    }
}
} // namespace

void validateResponses(const Scene& scene) {
    checkBatch(scene, ActionIndex(scene, nullptr));
}

void applyResponses(Scene& scene, const Tick& tick) {
    if (scene.actions.empty())
        return;
    const ActionIndex index(scene, &tick.input);
    if (!index.active)
        return;
    if (!(tick.dt > 0 && tick.dt <= 1))
        throw std::runtime_error("Responses require a tick in (0, 1] seconds");
    if (scene.dimension != Dimension::Space && scene.dimension != Dimension::Layered &&
        scene.dimension != Dimension::Flat)
        throw std::runtime_error("Invalid response dimension");
    const int axes = scene.dimension == Dimension::Space ? 3 : 2;
    // A host may replace the response list in beforeStep. Check the entire
    // active batch before the first write, including dormant records.
    checkBatch(scene, index, axes);
    // Fields sample the velocity resulting from the input. Reject corrupt
    // callback edits to any of their targets before applying this batch.
    if (!scene.fields.empty())
        preflightFields(scene, tick.time, tick.dt);
    for (auto& e : scene.entities) {
        if (!eligible(e) || e.responses.empty())
            continue;
        std::array<double, 3> acceleration{}, delta{};
        for (const auto& r : e.responses) {
            if (!index.matches(r))
                continue;
            auto& sum = r.kind == ResponseKind::Accelerate ? acceleration : delta;
            for (int i = 0; i < axes; ++i)
                sum[i] += r.vector[i];
        }
        for (int i = 0; i < axes; ++i) {
            const double change = delta[i] + tick.dt * acceleration[i];
            if (change != 0)
                e.velocity[i] = float(std::clamp(e.velocity[i] + change, -1e6, 1e6));
        }
    }
}
} // namespace meridian
