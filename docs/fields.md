# Local force fields

A field is a fixed spherical region in 3D or a disk in 2D and 2.5D. It acts at the center of a dynamic body. A single scene can mix gravity wells, repulsors, directional gravity volumes and driven vortices. The field list starts empty.

## Physical assumptions

Positive inverse-square strength represents the gravitational parameter of an idealized, fixed source. Softening spreads out the central attraction. A uniform directional acceleration can approximate gravity over a small region. In both cases the body receives an acceleration independent of its mass. There is no reaction on the source and no exchange between sources. Planar modes sample the same three-dimensional force law on a plane.

Negative inverse-square strength is a **fictional repulsor**. The adjustable radial plateau, bounded vortex drive, spatial cutoffs and delayed onset are controls for designed motion. A vortex acts like a prescribed moving medium with drag. It can supply or remove energy. A delayed front switches on a local rule at different times as distance increases. It does not solve a wave equation, evolve a material medium or simulate relativistic gravity. Editing a source moves the region and recomputes its delay immediately, with no history of previous source positions.

## Author a source in C++

~~~cpp
#include "engine/physics.hpp"

meridian::Scene scene;
scene.dimension = meridian::Dimension::Space;
scene.physics.gravity = {};
scene.physics.damping = 0;
meridian::ForceField well;
well.id = 1;
well.kind = meridian::FieldKind::InverseSquare;
well.strength = 125; // m³/s²
well.softening = 3;  // m
scene.fields.push_back(well);

meridian::Entity target;
target.id = 1;
target.body = meridian::Body::Dynamic;
target.position = {4, 0, 0};
target.velocity = {0, 4, 0};
scene.entities.push_back(target);

meridian::validateFields(scene.fields, scene.dimension);
const auto sample = meridian::sampleFields(scene.fields, scene.dimension,
                                            scene.entities.front(), 0, 1.0 / 120);
meridian::Physics solver;
solver.step(scene);
~~~

The probe evaluates a single tick without changing the scene. The predicted velocity increment is approximately (−0.0333333, 0, 0) m/s. An undisturbed circular trajectory at this radius has angular frequency 1 rad/s. The numerical trajectory converges toward the circle as the fixed tick becomes shorter.

Use the C++ sample function for inspection. Both `Physics::step` and [Runtime](runtime.md) already apply fields once per fixed tick, before world gravity and damping. A host with its own integrator may call `applyFields` once per tick to update velocity only. Applying the fields twice in one tick doubles a steady directional kick.

## Scene document

The scene's optional `fields` array uses the kind names `inverseSquare`, `radial`, `directional` and `vortex`. This complete input for `meridian-cli step` places a target at 2 m in a directional volume. The onset delay there is 0.5 s. The rise then lasts another 0.5 s at that fixed position.

~~~json
{
  "version": 1,
  "dimension": "3D",
  "physics": {"hz": 120, "gravity": [0, 0, 0], "damping": 0},
  "entities": [
    {"id": 1, "body": "dynamic", "position": [2, 0, 0]}
  ],
  "fields": [
    {"id": 1, "kind": "directional", "direction": [0, -1, 0],
     "strength": 8, "propagationSpeed": 4, "rise": 0.5}
  ]
}
~~~

Run all desired ticks in one invocation. A saved scene stores the sources and current transforms. A fresh solver starts the activation clock at zero. After movement begins, each tick uses the target's updated distance.

## Controls

Use SI units. Choose a distinct positive ID for each source. Field IDs are independent of entity IDs. The engine checks every source, including disabled sources, before applying any velocity changes.

| Property | Default | Valid range and meaning |
| --- | --- | --- |
| id | 0, assign before use | 1 through 2,147,483,647, unique among up to 64 fields |
| kind | InverseSquare | InverseSquare, Radial, Directional or Vortex |
| enabled | true | False skips this source |
| center | (0, 0, 0) | World coordinates in m, each within ±1,000,000 |
| direction | (0, −1, 0) | Directional acceleration or 3D spin axis, each component within ±1,000,000 |
| radius | 10 | 0.0001 through 1,000,000 m, exclusive outer boundary |
| feather | 1 | 0 through radius in m, width of the smooth outer zone |
| strength | 10 | Signed, magnitude up to 10¹², units depend on the mode below |
| softening | 0.5 | 0.0001 through 1,000,000 m, inverse-square or radial core length |
| accelerationLimit | 100 | Positive, up to 10,000 m/s² per source before spatial or temporal weighting |
| response | 2 | Positive, up to 1,000 s⁻¹, vortex relaxation rate |
| speedLimit | 25 | Positive, up to 1,000,000 m/s, vortex target speed |
| start | 0 | 0 through 1,000,000 s after simulation reset |
| propagationSpeed | 0 | 0 through 10⁹ m/s, zero activates every point simultaneously |
| rise | 0 | 0 through 1,000,000 s for activation, zero gives a step |
| mask | 2,147,483,647 | 0 through 2,147,483,647, accepted body categories |

All numeric inputs must be finite. A Directional source needs a nonzero vector in the simulated dimensions. A spatial Vortex needs a nonzero axis. In 2D and 2.5D, the positive Z axis defines vortex rotation regardless of direction. Positive strength carries +X toward +Y. Planar updates preserve stored Z velocity and position and ignore visual layer separation.

Enabled dynamic bodies, including dynamic sensors, are eligible when the bitwise intersection of their **category** and the field's **mask** is nonzero. An empty source mask targets nothing. A body's collision mask continues to control collisions independently. Static, kinematic, disabled and unassigned bodies skip field motion. No field performs a contact, changes orientation or applies torque.

## Force laws

Let **r** be the body's initial position minus the field center in the active dimensions. Let d = |**r**|, s be softening and g be signed strength. The following are unweighted accelerations.

| Mode | Strength unit | Rule |
| --- | --- | --- |
| InverseSquare | m³/s² | −g **r** / (d² + s²)^(3/2) |
| Radial | m/s² | −g **r** / max(d, s) |
| Directional | m/s² | g times the normalized active direction |
| Vortex | rad/s | Relax the full active velocity toward g (**axis** × **r**) with the speed and acceleration bounds below |

The two radial modes give zero acceleration at their center. The softened inverse-square magnitude approaches |g| / d² far outside the core, inside the full-strength part of the volume. The radial mode reaches |g| at d = s and remains constant until feathering. Choosing zero strength on a vortex keeps the drag law and sets the target velocity to zero.

The spatial weight is zero at and beyond the radius R. Inside, a zero feather means full weight. Otherwise use the cubic smoothstep S(u) = u² (3 − 2u), with the argument clamped to [0, 1], on u = (R − d) / feather. Halfway through the outer zone the spatial weight is one half.

The onset at distance d is **start + d / propagationSpeed** for positive propagation speed, or **start** for simultaneous onset. The temporal weight is the mean of S((t − onset) / rise) over the tick. Zero rise uses the fraction of the tick on or after onset. The solver integrates the cubic segment exactly at the sampled position and adds the fully active plateau. For example, a front traveling at 4 m/s reaches points at 2, 4 and 6 m after 0.5, 1 and 1.5 s. A point reached halfway through a tick with zero rise receives half the steady impulse.

## Combining sources

For each source let w be the product of the spatial and temporal weights. Compute every contribution from the same starting velocity **v** in ascending field ID order. For radial and directional laws, cap the acceleration magnitude at **accelerationLimit** before multiplying it by w.

For each vortex, cap its target **u** at **speedLimit** in m/s. Let the effective rate k be w times the smaller of **response** and **accelerationLimit** / |**u** − **v**|. For zero slip use the full response. This damps axial and radial motion as well as tangential slip. The speed limit constrains the target medium. A passing body can retain a higher speed.

Sum the weighted non-vortex accelerations and each k (**u** − **v**) to get **A**. Cap its magnitude at 10,000 m/s². With K the sum of all k and h the tick duration in seconds, the local velocity increment is

~~~text
K = 0       Δv = A h
K > 0       Δv = A (1 − exp(−K h)) / K
~~~

For frozen rates and poses without aggregate clipping, this is the exact constant-coefficient relaxation. Vortices alone approach their rate-weighted target velocity without numerical overshoot in exact arithmetic. Clipping the combined acceleration shortens the increment. The local change in speed has magnitude at most 10,000 h m/s before rounding. World gravity, drag, collisions and external impulses are separate. The limits bound a single update, with no global guarantee on position, speed, total energy or orbital stability.

## Timing, diagnostics and limits

Pass a finite nonnegative tick start and duration 0 < h ≤ 1 s. Bad fields, bad times or nonfinite positions or velocities on eligible targets raise **std::invalid_argument** before the batch writes any velocity. Empty or inactive fields avoid scanning the entity list. Active evaluation uses bounded stack storage and up to 64 source tests per eligible body. All summation uses double precision. Scene velocities and public velocity increments use floats.

| Result | Meaning |
| --- | --- |
| FieldSample.deltaVelocity | Additive world-space velocity increment in m/s |
| FieldSample.contributions | Eligible positive-weight sources, including canceled contributions and radial centers |
| FieldSample.limited | Source accelerations clipped before weighting |
| FieldSample.aggregateLimit | Combined acceleration exceeded the global bound |
| FieldStats.bodies | Targets with at least one contribution |
| FieldStats.contributions, limited | Sums of the sample counters |
| FieldStats.aggregateLimits | Number of targets whose combined acceleration needed clipping |

Disabled and masked fields, fields with zero spatial or temporal weight, and zero-strength non-vortex fields contribute no counts. Vortex target speed clipping is an authored flow parameter and does not increment an acceleration counter. The solver enforces the acceleration bound even at a rounding tie. The counters disregard squared-magnitude excesses within 32 double-precision machine epsilons of the squared limit, relative to that limit.

Read `solver.stats.fields` for the most recent completed tick and `solver.time()` for its ending time. `Runtime::physicsTotals()` maintains [cumulative counts](runtime.md#solver-diagnostics) across catch-up frames. A solver reset clears its counters, contacts and elapsed time.

Fields sample the body center once per fixed tick. The analytic average covers activation at that fixed point. A fast body may cross an entire volume or a moving activation front between samples. A rapidly changing force can be poorly resolved even when its acceleration is bounded. Keep travel per tick small relative to the core, feather and region size. For central orbits, keep angular advance per tick small and check the path at twice the tick rate. Raising contact substeps alone does not refine field sampling.

Contact stabilization uses the world's gravity for resting support and bounce thresholds. A strong custom field can produce different contact behavior from an equivalent world gravity setting. Use zero restitution for supports that must rest under a strong local drive and inspect contact impulses for the chosen tick rate.

The [native field tests](../tests/fields.cpp) exercise the force laws, masks, dimensions, exact smoothstep areas, simultaneous vortex relaxation, ordering, limits, preflight failures and circular orbit refinement. The optional **--benchmark** run times only field evaluation and velocity updates over 400 ticks after 80 warmups, with 256 stationary target positions and 16 overlapping sources. Each measured tick processes 4,096 contributions. Velocity reset, collisions, rendering and disk I/O lie outside the measured interval.
