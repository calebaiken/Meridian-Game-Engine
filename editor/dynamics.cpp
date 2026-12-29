#include "editor/controls.hpp"

namespace meridian {
using namespace controls;

namespace {
bool collisionLayers(Entity& e) {
    if (!I::TreeNodeEx("Collision filtering", ImGuiTreeNodeFlags_SpanAvailWidth))
        return false;
    bool edited = false;
    note("Body marks membership. Mask selects which layers this body accepts. Both masks must agree.");
    if (button("Accept all", 0, 3, 25) && e.mask != allCategories) {
        e.mask = allCategories;
        edited = true;
    }
    I::SameLine();
    if (button("None", 0, 3, 25) && e.mask != 0) {
        e.mask = 0;
        edited = true;
    }
    I::SameLine();
    if (button("Reset", 0, 3, 25) && (e.mask != allCategories || e.category != 1)) {
        e.category = 1;
        e.mask = allCategories;
        edited = true;
    }
    hint("Restore default membership and accept all layers");
    constexpr auto flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_NoSavedSettings;
    if (I::BeginTable("##layers", 3, flags, {0, I::GetFrameHeightWithSpacing() * 7})) {
        I::TableSetupColumn("Layer", ImGuiTableColumnFlags_WidthStretch);
        I::TableSetupColumn("Body", ImGuiTableColumnFlags_WidthFixed, 46);
        I::TableSetupColumn("Mask", ImGuiTableColumnFlags_WidthFixed, 46);
        I::TableSetupScrollFreeze(0, 1);
        I::TableHeadersRow();
        constexpr const char* labels[] = {"Default",  "World",   "Characters",  "Props",
                                          "Vehicles", "Effects", "Projectiles", "Triggers"};
        for (int i = 0; i < 31; ++i) {
            const uint32_t bit = 1u << i;
            I::PushID(i);
            I::TableNextRow();
            I::TableSetColumnIndex(0);
            I::AlignTextToFramePadding();
            if (i < IM_ARRAYSIZE(labels))
                I::Text("%02d  %s", i + 1, labels[i]);
            else
                I::Text("%02d  Custom", i + 1);
            if (I::IsItemHovered())
                I::SetTooltip("Bit value %u", bit);
            I::TableSetColumnIndex(1);
            const bool last = e.category == bit;
            I::BeginDisabled(last);
            if (I::CheckboxFlags("##body", &e.category, bit))
                edited = true;
            I::EndDisabled();
            hint(last ? "Choose another membership before removing the last one" : "Belongs to this layer");
            I::TableSetColumnIndex(2);
            if (I::CheckboxFlags("##mask", &e.mask, bit))
                edited = true;
            hint("Accept objects on this layer");
            I::PopID();
        }
        I::EndTable();
    }
    if (!e.mask)
        note("An empty mask excludes this body from contacts and queries.");
    I::TreePop();
    return edited;
}
} // namespace

void Studio::dynamics(Entity* e) {
    if (!e) {
        auto& p = scene.physics;
        changed(number("Spin drag", p.angularDamping, .001f, 0, 100, "%.3f"));
        hint("Exponential angular damping per second for spinning dynamic bodies");
        changed(integer("Substeps", p.maxSubsteps, 1, 128));
        hint("Maximum motion increments per fixed tick. Raise this for fast rotation.");
        if (I::Checkbox("Continuous collision", &p.continuous))
            commit("Collision detection changed");
        hint("Check moving colliders between substeps, including rotating boxes.");
        if (simulating) {
            const auto& stats = runtime.physics.stats;
            I::TextDisabled("%u substeps   /   %u swept impacts", stats.substeps, stats.sweepEvents);
            const auto sensors = runtime.sensorCount();
            if (stats.angularSweeps)
                I::TextDisabled("%u rotating pair checks", stats.angularSweeps);
            if (stats.angularSweepLimit)
                note("Rotation search reached its limit. Increase tick rate or reduce angular velocity.");
            I::TextDisabled("%zu solid contacts   /   %zu sensor pairs", runtime.contactCount() - sensors,
                            sensors);
            if (stats.sweepLimit)
                note("Impact limit reached. Some movement was held. Increase tick rate.");
            if (stats.spinLimit)
                note("Rotation failed to converge. Reduce spin or increase tick rate.");
            if (stats.substepLimit)
                note("Motion reached the substep limit. Fast shapes may miss contacts.");
        }
        return;
    }
    if (I::Checkbox("Sensor", &e->sensor))
        commit("Sensor behavior changed");
    hint("Report overlaps without blocking movement. Dynamic sensors still respond to gravity.");
    if (collisionLayers(*e))
        commit("Collision filtering changed");
    const bool ball = e->collider == Collider::Sphere;
    const bool fixed = e->body == Body::Static;
    if (fixed && ball)
        return;
    const char* label = fixed ? "Use rotated box" : ball ? "Allow spin" : "Rotate collider and body";
    if (I::Checkbox(label, &e->rotateBody))
        commit("Body rotation changed");
    hint("Use the object orientation for box contacts. Dynamic bodies can spin from impacts.");
    if (fixed || !e->rotateBody)
        return;
    if (scene.dimension == Dimension::Space)
        changed(vec("Angular velocity   (°/s)", e->angularVelocity, .5f, -1000000, 1000000));
    else
        changed(number("Z spin", e->angularVelocity.z, .5f, -1000000, 1000000, "%.2f °/s"));
    hint("Degrees per second about world axes");
}
} // namespace meridian
