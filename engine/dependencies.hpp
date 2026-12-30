#pragma once
#include "engine/scene.hpp"
#include <type_traits>

namespace meridian {
enum class AssetRole { Sky, Model, Sprite, EntityPath, Audio, Albedo, Normal, Orm, Emissive };
struct AssetOwner {
    AssetRole role;
    std::size_t index; // Zero-based index in the owning array, zero for the sky.
};

// Both const and editable scenes are supported. A callback can take just the
// path, or the path and its owner for diagnostics and type-specific handling.
template <class S, class F> void visitAssetPaths(S& scene, F&& fn) {
    auto visit = [&](auto& path, AssetRole role, std::size_t index) {
        if constexpr (std::is_invocable_v<F&, decltype(path), AssetOwner>)
            fn(path, AssetOwner{role, index});
        else
            fn(path);
    };
    if (!scene.environment.sky.empty())
        visit(scene.environment.sky, AssetRole::Sky, 0);
    for (std::size_t i = 0; i < scene.entities.size(); ++i) {
        auto& e = scene.entities[i];
        if (!e.path.empty())
            visit(e.path,
                  e.shape == Shape::Sprite  ? AssetRole::Sprite
                  : e.shape == Shape::Model ? AssetRole::Model
                                            : AssetRole::EntityPath,
                  i);
    }
    for (std::size_t i = 0; i < scene.audio.size(); ++i)
        visit(scene.audio[i].path, AssetRole::Audio, i);
    for (std::size_t i = 0; i < scene.materials.size(); ++i) {
        auto& m = scene.materials[i];
        if (!m.albedo.empty())
            visit(m.albedo, AssetRole::Albedo, i);
        if (!m.normal.empty())
            visit(m.normal, AssetRole::Normal, i);
        if (!m.orm.empty())
            visit(m.orm, AssetRole::Orm, i);
        if (!m.emissive.empty())
            visit(m.emissive, AssetRole::Emissive, i);
    }
}
} // namespace meridian
