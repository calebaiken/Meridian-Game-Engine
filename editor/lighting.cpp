#include "editor/controls.hpp"
#include "engine/assets.hpp"

namespace meridian {
using namespace controls;
namespace {
constexpr wchar_t images[] = L"Surface maps\0*.png;*.jpg;*.jpeg;*.bmp\0\0";
constexpr const char* kinds[] = {"None", "Point", "Spot"};
constexpr const char* coverage[] = {"Opaque", "Cutout", "Blend"};
} // namespace
void Studio::lightingControls(Entity* object) {
    if (!object) {
        auto& env = scene.environment;
        changed(tint("Sun color", env.sunColor));
        if (I::CollapsingHeader("Atmosphere and lens")) {
            changed(number("Fog density", env.fog, .0005f, 0, 10, "%.4f"));
            changed(tint("Fog color", env.fogColor));
            changed(number("Bloom", env.bloom, .005f, 0, 3));
            changed(number("Threshold", env.threshold, .01f, 0, 100));
            hint("Scene brightness above which light spills into neighboring pixels");
        }
        return;
    }
    auto& light = object->light;
    if (light.kind == LightKind::Off && !I::CollapsingHeader("Local light"))
        return;
    if (light.kind != LightKind::Off)
        section("LOCAL LIGHT");
    label("Emitter");
    auto kind = light.kind;
    if (choice("##light", kind, kinds)) {
        if (light.kind == LightKind::Off &&
            std::count_if(scene.entities.begin(), scene.entities.end(),
                          [](const Entity& e) { return e.enabled && e.light.kind != LightKind::Off; }) >= 128)
            return alert("This renderer supports up to 128 active local lights.");
        light.kind = kind;
        commit("Light type changed");
    }
    if (light.kind == LightKind::Off)
        return;
    if (scene.dimension == Dimension::Flat)
        note("Lighting is visible in 2.5D and 3D.");
    changed(tint("Light color", light.color));
    changed(number("Intensity", light.intensity, .1f, 0, 1000000));
    hint("Relative radiant intensity at one metre before angular and range falloff");
    changed(number("Range", light.range, .05f, .05f, 20000, "%.2f m"));
    changed(number("Radius", light.radius, .002f, .001f, 100, "%.3f m"));
    hint("Limits intensity near the center of the light");
    if (light.kind == LightKind::Spot) {
        changed(number("Inner cone", light.inner, .1f, 0, light.outer - .02f, "%.1f°"));
        changed(number("Outer cone", light.outer, .1f, light.inner + .02f, 89, "%.1f°"));
        hint("Half-angle around local +Z. Rotate the object to aim the spotlight.");
    }
    if (I::Checkbox("Local shadows", &light.shadows))
        commit("Light shadows changed");
    if (I::Checkbox("Hide source mesh", &light.hideMesh))
        commit("Light visibility changed");
}
void Studio::surfaceControls(Entity& e) {
    if (e.light.kind != LightKind::Off && e.light.hideMesh)
        return;
    if (I::Checkbox("Cast mesh shadows", &e.castShadow))
        commit("Shadow casting changed");
    if (e.shape == Shape::Sprite)
        return;
    if (!I::CollapsingHeader("Material library"))
        return;
    auto& library = scene.materials;
    SurfaceMaterial* active = nullptr;
    for (auto& m : library)
        if (m.id == e.material)
            active = &m;
    I::PushID("library");
    I::SetNextItemWidth(-1);
    if (I::BeginCombo("##chosen", active ? active->name.c_str() : "Original surface")) {
        if (I::Selectable("Original surface", !active)) {
            e.material = 0;
            active = nullptr;
            commit("Original surface restored");
        }
        for (auto& m : library) {
            I::PushID(int(m.id));
            if (I::Selectable(m.name.c_str(), active == &m)) {
                e.material = m.id;
                active = &m;
                commit("Shared material assigned");
            }
            I::PopID();
        }
        I::EndCombo();
    }
    if (button(active ? "Make independent copy" : "New shared material", -1, 3)) {
        if (library.size() < 8192) {
            SurfaceMaterial next = active ? *active : SurfaceMaterial{};
            next.id = 1;
            while (std::any_of(library.begin(), library.end(), [&](auto& m) { return m.id == next.id; }))
                ++next.id;
            next.name = active && active->name.size() < 155 ? active->name + " copy"
                                                            : "Material " + std::to_string(next.id);
            active = &library.emplace_back(std::move(next));
            e.material = active->id;
            commit("Material created");
        } else
            alert("Scene material limit reached.");
    }
    if (active) {
        auto& m = *active;
        auto users = std::count_if(scene.entities.begin(), scene.entities.end(),
                                   [&](auto& p) { return p.material == m.id; });
        I::TextDisabled("Used by %zu object%s", size_t(users), users == 1 ? "" : "s");
        const bool edited = edit("##materialName", m.name, "Material name");
        if (I::IsItemDeactivatedAfterEdit() && m.name.empty())
            m.name = "Material " + std::to_string(m.id);
        changed(edited);
        auto field = [&](const char* labelText, std::string& path) {
            I::PushID(labelText);
            bool exists = !path.empty();
            if (button(labelText, exists ? width() - 43 : -1, exists ? 1 : 3, 27)) {
                auto file = choose(false, images);
                if (!file.empty()) {
                    try {
                        loadImage(file);
                        path = file;
                        renderer.clearAssets();
                        commit("Texture linked");
                    } catch (const std::exception& ex) {
                        alert(ex.what());
                    }
                }
            }
            if (!path.empty()) {
                hint(path.c_str());
                I::SameLine();
                if (button("X", 35, 3, 27)) {
                    path.clear();
                    commit("Map removed");
                }
                hint("Remove this map");
                if (!path.empty())
                    note(utf8(fs::path(wide(path)).filename().wstring()).c_str());
            }
            I::PopID();
        };
        field("Base color", m.albedo);
        field("Normal", m.normal);
        field("Occlusion / rough / metal", m.orm);
        field("Emission map", m.emissive);
        changed(number("Tile U", m.uScale, .01f, .001f, 4096));
        changed(number("Tile V", m.vScale, .01f, .001f, 4096));
        if (!m.normal.empty())
            changed(number("Normal gain", m.normalScale, .01f, 0, 10));
        if (!m.orm.empty())
            changed(number("Occlusion", m.occlusion, .005f, 0, 1));
        if (!m.emissive.empty()) {
            changed(tint("Glow color", m.glowColor));
            changed(number("Glow", m.glow, .01f, 0, 1000));
        }
        label("Alpha");
        if (choice("##alpha", m.alpha, coverage))
            commit("Material coverage changed");
        if (m.alpha != Alpha::Opaque)
            changed(number("Opacity", m.opacity, .005f, 0, 1));
        if (m.alpha == Alpha::Mask)
            changed(number("Cutoff", m.cutoff, .005f, 0, 1));
        if (I::Checkbox("Unlit", &m.unlit))
            commit("Material shading changed");
        if (users == 1 && button("Remove from library", -1, 3)) {
            std::erase_if(library, [id = m.id](const auto& item) { return item.id == id; });
            e.material = 0;
            commit("Material removed");
        }
    }
    I::PopID();
}
} // namespace meridian
