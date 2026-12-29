#include "editor/controls.hpp"
#include "engine/fields.hpp"
#include <bit>
#include <cctype>
#include <limits>
#include <stdexcept>

namespace meridian {
using namespace controls;
namespace {
constexpr const char* kinds[] = {"Inverse square", "Radial", "Directional", "Vortex"};
std::string fieldName(const ForceField& source) {
    return std::string(kinds[int(source.kind)]) + "  #" + std::to_string(source.id);
}

// Edit only the two simulated components. A field may already carry a precise
// 3D center or direction, even when its current motion is planar.
bool planarVector(const char* title, Vec3& value) {
    I::PushID(title);
    txt(muted, title);
    if (I::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        I::SetTooltip("2D and 2.5D physics use X and Y. Returning to 3D restores Z = %.9g.", value.z);
    const float cell = std::floor((width() - 6) * .5f);
    bool edited = false;
    FieldBorder border;
    I::BeginGroup();
    for (int axis = 0; axis < 2; ++axis) {
        const float x = axis * (cell + 6);
        if (axis)
            I::SameLine(x);
        I::AlignTextToFramePadding();
        const auto* name = axis ? "Y" : "X";
        txt(axis ? 0x8bddaf : 0xf99baa, name);
        I::SameLine(x + 15);
        I::SetNextItemWidth(std::max(1.f, cell - 15));
        edited |= I::DragFloat(axis ? "##y" : "##x", &value[axis], .025f, -1e6f, 1e6f, "%.5g",
                               ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoRoundToFormat);
        if (I::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            I::SetTooltip("%s   %.9g\nDrag to adjust or Ctrl + click to type.\nZ = %.9g is kept for 3D.",
                          name, value[axis], value.z);
    }
    I::EndGroup();
    I::PopID();
    return edited;
}
} // namespace

ForceField* Studio::selectedField() {
    if (workspace == 1 && fieldSelection)
        for (auto& source : scene.fields)
            if (source.id == fieldSelection)
                return &source;
    return nullptr;
}

void Studio::selectField(uint32_t id) {
    if (simulating || playing || writer ||
        std::none_of(scene.fields.begin(), scene.fields.end(), [id](const auto& f) { return f.id == id; }))
        return;
    if (liveEdit)
        commit();
    switchWorkspace(1);
    select(0);
    fieldSelection = id;
    revealField = true;
    firstPick = {};
}

void Studio::addField(FieldKind kind, const ForceField* copy) {
    if (simulating || playing || writer)
        return;
    if (scene.fields.size() >= maxFields)
        return alert("A scene supports up to 64 force fields. Remove a field before adding another.");
    if (liveEdit)
        commit();
    ForceField source = copy ? *copy : ForceField{};
    source.kind = kind;
    if (!copy) {
        source.center = scene.camera.target;
        source.radius = 2.5f;
        if (kind == FieldKind::Vortex) {
            source.direction = {0, 0, 1};
            source.strength = 2;
        }
    } else
        source.center.x += source.center.x > 999999 ? -.5f : .5f;
    source.id = 1;
    while (std::any_of(scene.fields.begin(), scene.fields.end(),
                       [&](const auto& f) { return f.id == source.id; }))
        ++source.id;
    scene.fields.push_back(source);
    filter.clear();
    wideView = false;
    selectField(source.id);
    commit(copy ? "Field duplicated" : "Field added");
}

void Studio::clearFields() {
    if (scene.fields.empty() || simulating || playing || writer)
        return;
    scene.fields.clear();
    fieldSelection = 0;
    commit("Force fields cleared");
}

void Studio::toggleField() {
    if (simulating || playing || writer)
        return;
    if (auto* f = selectedField()) {
        f->enabled = !f->enabled;
        commit(f->enabled ? "Field enabled" : "Field disabled");
    }
}

bool Studio::fieldRows(bool accept) {
    bool found = false;
    I::PushID("Fields");
    for (const auto& f : scene.fields) {
        auto name = fieldName(f);
        if (!filter.empty()) {
            auto key = std::string(kinds[int(f.kind)]) + " field #" + std::to_string(f.id);
            auto equal = [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); };
            if (filter.front() == '#'
                    ? filter != "#" + std::to_string(f.id)
                    : std::search(key.begin(), key.end(), filter.begin(), filter.end(), equal) == key.end())
                continue;
        }
        I::PushID(int(f.id));
        const auto p = I::GetCursorScreenPos();
        const float span = width();
        if (I::Selectable("##source", fieldSelection == f.id, 0, {0, 24}) || (accept && !found))
            selectField(f.id);
        found = true;
        if (revealField && fieldSelection == f.id)
            I::SetScrollHereY();
        auto* dl = I::GetWindowDrawList();
        const auto c = ink(f.enabled ? success : muted);
        dl->AddCircle({p.x + 10, p.y + 12}, 6, c, 16, 1.4f);
        if (f.enabled)
            dl->AddCircleFilled({p.x + 10, p.y + 12}, 2, c);
        else
            dl->AddLine({p.x + 5, p.y + 17}, {p.x + 15, p.y + 7}, c, 1.5f);
        fittedText({p.x + 23, p.y + 2}, span - 25, f.enabled ? cream : muted, name);
        if (I::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            I::SetTooltip("%s   /   %s\nH toggles the selected force field", name.c_str(),
                          f.enabled ? "Enabled" : "Disabled");
        I::PopID();
    }
    I::PopID();
    return found;
}

void Studio::fieldControls(ForceField& f) {
    section(("Force field   /   #" + std::to_string(f.id)).c_str());
    I::PushID(int(f.id));
    if (I::Checkbox("Enabled", &f.enabled))
        commit("Field state changed");
    I::SameLine();
    I::TextDisabled("%s", scene.dimension == Dimension::Space ? "3D sphere" : "XY disk");
    label("Type");
    auto kind = f.kind;
    if (choice("##kind", kind, kinds) && kind != f.kind) {
        f.kind = kind;
        if (kind == FieldKind::Directional && f.direction.x == 0 && f.direction.y == 0 &&
            (scene.dimension != Dimension::Space || f.direction.z == 0))
            f.direction.y = -1;
        if (kind == FieldKind::Vortex && f.direction == Vec3{})
            f.direction = {0, 0, 1};
        commit("Field type changed");
    }
    const bool vortex = f.kind == FieldKind::Vortex;
    const bool directional = f.kind == FieldKind::Directional;
    const bool spatial = scene.dimension == Dimension::Space;
    auto scalar = [&](const char* title, float& value, float step, float lo, float hi, const char* format) {
        float next = value;
        const bool edited = number(title, next, step, lo, hi, format) && std::isfinite(next);
        if (edited) {
            value = std::clamp(next, lo, hi);
            if (&value == &f.radius)
                f.feather = std::min(f.radius, f.feather);
        }
        changed(edited);
    };
    auto vector = [&](const char* title, Vec3& value, bool planar = false) {
        const auto saved = value;
        bool edited = planar ? planarVector(title, value) : vec(title, value, .025f, -1e6f, 1e6f);
        if (edited) {
            try {
                validateFields({&f, 1}, scene.dimension);
            } catch (const std::invalid_argument&) {
                value = saved;
                status = "Use a finite center and nonzero active direction";
                edited = false;
            }
        }
        changed(edited);
    };
    constexpr float positive = std::numeric_limits<float>::min();
    scalar("Strength", f.strength, .05f, -1e12f, 1e12f,
           vortex                               ? "%.5g rad/s"
           : f.kind == FieldKind::InverseSquare ? "%.5g m³/s²"
                                                : "%.5g m/s²");
    hint(vortex        ? "Signed angular speed. Zero still damps motion."
         : directional ? "Negative reverses the direction."
                       : "Positive attracts. Negative repels.");
    scalar("Radius", f.radius, .025f, .0001f, 1e6f, "%.5g m");
    hint("Only body centers strictly inside the radius can respond.");
    scalar("Feather", f.feather, .01f, 0, f.radius, "%.5g m");
    hint("Outer width where the influence fades smoothly to zero.");
    vector("Center   (m)", f.center, !spatial);
    if (directional || (vortex && spatial))
        vector(directional ? "Direction" : "Spin axis", f.direction, !spatial);
    else if (!vortex)
        scalar("Softening", f.softening, .005f, .0001f, 1e6f, "%.5g m");
    else
        note("Planar spin uses +Z. Positive speed turns +X toward +Y.");
    if (vortex) {
        scalar("Response", f.response, .025f, positive, 1000, "%.5g /s");
        scalar("Flow limit", f.speedLimit, .1f, positive, 1e6f, "%.5g m/s");
        hint("Caps the target flow speed. Bodies may move faster.");
    }
    scalar("Accel. limit", f.accelerationLimit, .1f, positive, maxFieldAcceleration, "%.5g m/s²");
    hint("Maximum acceleration from this source. Combined limit is 10,000 m/s².");
    if (I::CollapsingHeader("Activation")) {
        scalar("Start", f.start, .01f, 0, 1e6f, "%.5g s");
        scalar("Rise", f.rise, .01f, 0, 1e6f, "%.5g s");
        scalar("Front speed", f.propagationSpeed, .1f, 0, 1e9f, "%.5g m/s");
        note("Zero speed activates the whole region together. Zero rise gives an instant start.");
        if (vortex && !spatial)
            vector("Stored 3D axis", f.direction);
    }
    const auto layers = std::to_string(std::popcount(f.mask)) + " of 31";
    if (I::CollapsingHeader(("Body layers    " + layers + "###fieldMask").c_str())) {
        const auto before = f.mask;
        const float half = (width() - 7) * .5f;
        if (button("All", half, 3, 26))
            f.mask = 0x7fffffffu;
        I::SameLine();
        if (button("None", half, 3, 26))
            f.mask = 0;
        const float size = std::floor((width() - 35) / 6);
        constexpr const char* names[] = {"Default",  "World",   "Characters",  "Props",
                                         "Vehicles", "Effects", "Projectiles", "Triggers"};
        for (int i = 0; i < 31; ++i) {
            if (i % 6)
                I::SameLine();
            const auto bit = 1u << i;
            if (button(std::to_string(i + 1).c_str(), size, (f.mask & bit) ? 1 : 3, 25))
                f.mask ^= bit;
            if (I::IsItemHovered())
                I::SetTooltip("Layer %d   /   %s", i + 1, i < 8 ? names[i] : "Custom");
        }
        if (before != f.mask)
            commit("Field layers changed");
        note("Only dynamic bodies on a selected layer respond.");
    }
    if (!f.mask)
        txt(rose, "No body layers selected");
    section("Actions");
    const float half = (width() - 7) * .5f;
    bool copy = button("Duplicate", half, 3);
    I::SameLine();
    bool erase = button("Remove", half, 1);
    bool clear = false;
    if (scene.fields.size() > 1 && button("Clear all fields…", -1, 0))
        I::OpenPopup("Clear fields");
    if (I::BeginPopup("Clear fields")) {
        I::Text("Remove all %zu force fields?", scene.fields.size());
        if (button("Cancel", 90, 3))
            I::CloseCurrentPopup();
        I::SameLine();
        if (button("Clear all", 94, 1)) {
            I::CloseCurrentPopup();
            clear = true;
        }
        I::EndPopup();
    }
    I::PopID();
    if (copy)
        duplicate();
    else if (erase)
        remove();
    else if (clear)
        clearFields();
}
} // namespace meridian
