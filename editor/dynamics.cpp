#include "editor/controls.hpp"

namespace meridian {
using namespace controls;

void Studio::dynamics(Entity* e) {
    if (!e) {
        auto& p = scene.physics;
        changed(number("Spin drag", p.angularDamping, .001f, 0, 100, "%.3f"));
        hint("Exponential angular damping per second for spinning dynamic bodies");
        changed(integer("Substeps", p.maxSubsteps, 1, 128));
        hint("Maximum motion increments per fixed tick. Raise this for fast rotation.");
        if (I::Checkbox("Continuous collision", &p.continuous))
            commit("Collision detection changed");
        hint("Sweep moving colliders between positions. Rotation still uses substeps.");
        if (simulating) {
            const auto& stats = runtime.physics.stats;
            I::TextDisabled("%u substeps   /   %u swept impacts", stats.substeps, stats.sweepEvents);
            if (stats.sweepLimit)
                note("Impact limit reached. Some movement was held. Increase tick rate.");
            if (stats.spinLimit)
                note("Rotation failed to converge. Reduce spin or increase tick rate.");
            if (stats.substepLimit)
                note("Motion reached the substep limit. Fast shapes may miss contacts.");
        }
        return;
    }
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
