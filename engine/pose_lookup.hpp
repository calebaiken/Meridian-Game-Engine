#pragma once
#include "engine/rig.hpp"
#include "engine/scene.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace meridian::detail {

inline bool drawsMesh(const Entity& e) {
    return e.enabled && !(e.light.kind != LightKind::Off && e.light.hideMesh) && e.size.x != 0 &&
           e.size.y != 0 && e.size.z != 0;
}

// Only a newly deformed, culled instance needs lookahead. A later instance
// may require the same stream after the single CPU pose buffer is overwritten.
// Index entity positions, never vertex data. Preserve authored traversal order.
class PoseLookup {
    struct Entry {
        size_t index;
        PosePhase phase{-1, 0}; // An indexed model always has a source clip.
    };
    std::vector<Entry> users;
    bool indexed = false;

  public:
    void reset() noexcept {
        users.clear();
        indexed = false;
    }

    template <class Visible>
    bool neededLater(const Scene& scene, const Entity& current, const Model& model, const PosePhase& target,
                     Visible visible) {
        const auto& entities = scene.entities;
        const size_t position = &current - entities.data();
        if (position + 1 == entities.size())
            return false;
        // At a transition endpoint, different authored clips can share the same pose.
        auto key = [](const Entity& e) { return std::string_view(e.path); };
        auto track = [&](const Entry& u) { return key(entities[u.index]); };
        if (!indexed) {
            for (size_t i = position + 1; i < entities.size(); ++i) {
                const auto& e = entities[i];
                if (e.shape == Shape::Model && e.animation.clip >= 0 && drawsMesh(e))
                    users.push_back({i});
            }
            std::ranges::sort(users, {}, track);
            indexed = true;
        }
        auto group = std::ranges::equal_range(users, key(current), {}, track);
        if (group.empty())
            return false;
        // The asset is known valid here. Resolve phases only for this model,
        // including clamped playback and loops. Never load an asset early.
        if (group.front().phase.clip < 0) {
            for (auto& user : group) {
                try {
                    user.phase = posePhase(model, entities[user.index].animation, scene.sampleTime);
                } catch (const std::runtime_error&) {
                    // Invalid playback will be reported in scene order.
                    user.phase = {std::numeric_limits<int>::max(), 0};
                }
            }
            std::ranges::sort(group, {}, &Entry::phase);
        }
        auto phase = std::ranges::equal_range(group, target, {}, &Entry::phase);
        return std::ranges::any_of(
            phase, [&](const Entry& user) { return user.index > position && visible(entities[user.index]); });
    }
};
} // namespace meridian::detail
