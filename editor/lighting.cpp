#include "editor/controls.hpp"
#include "engine/assets.hpp"
#include "engine/radiance.hpp"

namespace meridian {
using namespace controls;
namespace {
constexpr wchar_t images[] = L"Surface maps\0*.png;*.jpg;*.jpeg;*.bmp\0\0";
constexpr wchar_t panoramas[] = L"Radiance HDR panorama\0*.hdr\0\0";
constexpr const char* kinds[] = {"None", "Point", "Spot"};
constexpr const char* coverage[] = {"Opaque", "Cutout", "Blend"};
} // namespace
void Studio::setSky(const std::string& file) {
    auto& sky = scene.environment.sky;
    if (file.empty() && sky.empty())
        return;
    try {
        // Validate the entire stream before evicting a working environment.
        // The temporary image is released before the renderer allocates its copy.
        if (!file.empty()) {
            loadRadiance(file);
            renderer.reloadAsset(file);
        }
        if (file == sky) {
            repaint = true;
            status = "HDR environment reloaded";
            return;
        }
        if (!sky.empty())
            renderer.reloadAsset(sky);
        sky = file;
        commit(sky.empty() ? "HDR environment cleared" : "HDR environment linked");
    } catch (const std::exception& ex) {
        alert(ex.what());
    }
}

void Studio::previewLighting() {
    const float right = I::GetCursorPosX() + width();
    I::AlignTextToFramePadding();
    txt(muted, "2D is unlit");
    I::SameLine(right - 124);
    if (button("Preview 2.5D", 124, 1))
        showLighting = true;
    hint("View the current camera in perspective without changing the scene or its camera keys.");
}

void Studio::lightingControls(Entity* object) {
    if (!object) {
        auto& env = scene.environment;
        changed(tint("Sun color", env.sunColor));
        if (I::CollapsingHeader("Atmosphere and lens")) {
            changed(number("Fog density", env.fog, .0005f, 0, 10, "%.4f"));
            changed(tint("Fog color", env.fogColor));
            const bool bypass = scene.dimension == Dimension::Flat || scene.style <= Style::Pixel32;
            I::BeginDisabled(bypass);
            changed(number("Bloom", env.bloom, .005f, 0, 3, "%.3f"));
            hint("Set Bloom above zero to spread bright highlights. Zero turns it off.");
            changed(number("Threshold", env.threshold, .01f, 0, 100));
            hint("Only the part above the threshold contributes. The peak is the largest of red, green and "
                 "blue.");
            I::EndDisabled();
            if (bypass)
                note("2D and pixel styles bypass bloom. Your values are kept.");
            else
                note("Bloom is off at zero. Threshold uses the peak RGB channel in scene-linear light, "
                     "before exposure.");
        }
        if (I::CollapsingHeader("HDR environment")) {
            const bool linked = !env.sky.empty();
            if (linked) {
                const auto name = utf8(fs::path(wide(env.sky)).filename().wstring());
                fittedText(I::GetCursorScreenPos(), width(), cream, name);
                I::Dummy({width(), I::GetTextLineHeight()});
                hint(env.sky.c_str());
            }
            if (button(linked ? "Replace HDR…" : "Import HDR…", linked ? width() - 78 : -1, 3)) {
                const auto file = choose(false, panoramas, L"hdr");
                if (!file.empty())
                    setSky(file);
            }
            hint("Choose a Radiance .hdr panorama. Select the same file to reload it.");
            if (linked) {
                I::SameLine();
                if (button("Clear", 71, 3))
                    setSky({});
                hint("Unlink the panorama and keep the lighting settings");
            }
            if (env.sky.empty())
                note("Use an equirectangular Radiance .hdr panorama.");
            else {
                changed(number("Sky gain", env.skyGain, .01f, 0, 1000, "%.3f×"));
                hint("Multiply environment brightness. 1× preserves the panorama exposure.");
                changed(number("Rotation", env.skyYaw, .25f, -36000, 36000, "%.1f°"));
                hint("Rotate the panorama and its lighting around the vertical axis");
                if (I::Checkbox("Show sky", &env.showSky))
                    commit("Sky visibility changed");
                hint("Turn off to use the backdrop while keeping environment lighting");
            }
            if (scene.dimension == Dimension::Flat ||
                (scene.style != Style::Realistic && scene.style != Style::Cinematic))
                note("To preview, choose Realistic or Cinematic in a 2.5D or 3D scene.");
        }
        if (scene.dimension == Dimension::Flat)
            previewLighting();
        else if (viewportError.empty()) {
            const auto stats = renderer.stats();
            if (stats.localLights || stats.culledLights)
                lightStats(stats);
        }
        return;
    }
    auto& light = object->light;
    if (light.kind == LightKind::Off && !I::CollapsingHeader("Local light"))
        return;
    const bool emitter = lightOnly(*object);
    if (!emitter && light.kind != LightKind::Off)
        section("Local light");
    if (light.kind != LightKind::Off) {
        if (scene.dimension == Dimension::Flat)
            previewLighting();
        else if (viewportError.empty())
            lightStats(renderer.stats());
    }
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
    changed(number("Intensity", light.intensity, .1f, 0, 1000000));
    hint("Relative radiant intensity at one metre before angular and range falloff");
    if (light.kind == LightKind::Spot) {
        changed(number("Inner cone", light.inner, .1f, 0, light.outer - .02f, "%.1f°"));
        hint("The beam stays at full strength inside this half-angle around local +Z.");
        changed(number("Outer cone", light.outer, .1f, light.inner + .02f, 89, "%.1f°"));
        hint("The beam fades to zero at this half-angle. Rotate the light to aim its local +Z axis.");
        if (emitter)
            changed(vec("Orientation   (°)", object->rotation, .35f));
    }
    changed(tint("Light color", light.color));
    if (emitter)
        changed(vec("Position   (m)", object->position));
    changed(number("Range", light.range, .05f, .05f, 20000, "%.2f m"));
    changed(number("Radius", light.radius, .002f, .001f, 100, "%.3f m"));
    hint("Limits intensity near the center of the light");
    if (I::Checkbox("Local shadows", &light.shadows))
        commit("Light shadows changed");
    hint("Requires Cast shadows in World. A point light uses six shadow faces and a spot light uses one.");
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
                        renderer.reloadAsset(file);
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
