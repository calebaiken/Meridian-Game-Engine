# Native physics

The engine integrates enabled entities with an assigned body. Model positions are centers in metres. Size gives full extents. Motion uses seconds, velocities in m/s, acceleration in m/s² and mass in kilograms. The same solver runs in the editor and in `meridian-cli step`.

| Mode | Simulated axes | Treatment of Z |
| --- | --- | --- |
| 2D | X, Y | Preserved for drawing |
| 2.5D | X, Y | Preserved for visual layers |
| 3D | X, Y, Z | Simulated |

Overlapping XY shapes can interact across visual layers. Planar motion preserves stored Z position and Z velocity, X/Y tilt and X/Y angular velocity. A sphere uses half the smallest active size component as its radius and becomes a disk in planar modes. The collider is independent of the displayed mesh.

By default, boxes are axis-aligned and angular motion is locked. In the inspector, assign a physics body and enable **Rotate collider and body**, **Use rotated box** on a fixed box or **Allow spin** on a sphere. This opts the scene into rigid body contact resolution. In planar modes, positive Z rotation carries +X toward +Y. In 3D the box axes use the renderer's Z, X, Y rotation order.

## Tuning

| Field | Default | Meaning |
| --- | --- | --- |
| `physics.gravity` | [0, −9.81, 0] | Uniform acceleration in world coordinates |
| `physics.damping` | 0.01 | Velocity decay rate in inverse seconds |
| `physics.hz` | 120 | Fixed ticks per second, from 1 to 1,000 |
| `physics.iterations` | 6 | Maximum solver passes per motion increment, from 1 to 64 |
| `physics.angularDamping` | 0.01 | Angular velocity decay rate in inverse seconds, from 0 to 100 |
| `physics.maxSubsteps` | 16 | Adaptive motion increment limit per tick, from 1 to 128 |
| `physics.continuous` | false | Sweep colliders between positions to resolve fast impacts |
| `entity.rotateBody` | false | Use the rotated collision box or allow disk and sphere spin |
| `entity.angularVelocity` | [0, 0, 0] | World degrees per second, using only Z in planar modes |
| `entity.mass` | 1 | Dynamic mass, from 0.0001 to 1,000,000 |
| `entity.friction` | 0.5 | Coulomb coefficient, from 0 to 10 |
| `entity.restitution` | 0.15 | Normal rebound ratio, from 0 to 1 |

Body `none` and disabled entities are excluded. A `static` body stays fixed and its stored velocities are ignored. A `kinematic` body moves at its prescribed velocity and can push dynamic bodies. It retains its path even against static geometry. Only a `dynamic` body responds to gravity, damping and impulses.

For very fast linear motion enable **Continuous collision** under Physics. For a quickly rotating long, thin object raise **Substeps** and **Tick rate** as needed. The inspector reports substep and swept-impact counts while simulating.

## Runtime

```cpp
#include "engine/physics.hpp"

meridian::Physics solver;
// Keep the solver alive between frames. Pass a validated scene.
const int ticks = solver.advance(scene, elapsedSeconds);
if (ticks > 0) {
    for (const auto& contact : solver.contacts) {
        // contact.a and contact.b are stable entity IDs in ascending order.
    }
}
auto hit = solver.raycast(scene, {0, 5, 0}, {0, -1, 0}, 10);
```

`advance` preserves fractional time and accepts at most 0.25 seconds per call to bound catch-up work. Calling `step(scene)` advances exactly one tick without consuming the accumulator. Call `reset()` after loading a new scene or rewinding. It clears timing and contacts and leaves scene data intact.

The contact list covers the latest completed tick. Each pair appears once with its maximum observed penetration depth and a unit normal pointing from A toward B. The `point` is the world-space centroid of that contact patch, with Z zero in planar modes. The `pointCount` gives the number of manifold points. The low-cost axis-aligned path reports a single representative point. The scalar `normalImpulse` adds the magnitudes of solved normal impulses for the pair throughout the tick in N s. A rebound can have positive impulse with zero penetration. When an initial contact separates during a continuous tick, the tick retains that contact. Static-static pairs are skipped. An advance that completes zero ticks retains the prior list. To process every tick individually, call `step` or consume runtime contact events.

`raycast` projects the direction into the active dimensions, normalizes it in double precision and returns the nearest enabled collider within the distance limit. Each finite, nonzero projected direction is valid regardless of scale. A zero projected direction returns no result. Box queries treat a ray as parallel to a slab only when the corresponding direction component is zero in the box frame. This keeps shallow, long-range intersections. Equal distances favor the smaller ID. A ray starting inside returns distance zero and a normal opposite the ray.

### Forces and moments

```cpp
// Entity 7 is an enabled dynamic body. Point and impulse are in world axes.
solver.applyImpulse(scene, 7, {0, 6, 0}, meridian::Vec3{2, 0, 0});
solver.applyAngularImpulse(scene, 7, {0, 0, 2});

// Run once per fixed tick for a steady force or torque.
const float dt = 1.0f / scene.physics.hz;
solver.applyForce(scene, 7, {0, 12, 0}, dt);
solver.applyTorque(scene, 7, {0, 0, -4}, dt);
```

These calls update velocities immediately. An omitted application point acts at the center of mass. For force in N and torque in N m, the supplied seconds are the integration interval for a single impulse. Repeated calls accumulate. An off-center impulse `J` changes world angular momentum by `(point − center) × J` in kg m²/s. The API accepts direct angular impulse in those units. Internally the solver uses radians. Angular velocities stored in scenes and shown in the editor use degrees per second. Calls return false for missing, disabled or immovable targets and invalid parameters. Locked bodies still accept a linear impulse but reject direct torque.

## Method and limits

For tick length Δt, dynamic velocity updates to (v + g Δt) exp(−damping Δt). The solver uses this velocity for the position update. Discrete motion aims for travel below 45% of each active diameter or extent. Angular subdivision also bounds the corner arc length and aims for at most 0.2 rad per increment. The broad phase sorts bounding intervals on the axis of greatest center spread and skips static-static comparisons.

The original axis-aligned solver remains the default when all active bodies have rotation locked and continuous collision is off. The rigid body path activates when either feature is enabled. Both use geometric mean friction and the higher restitution. Rebound is suppressed for closing speeds up to 1.5 times the tick's normal gravitational speed change. Rigid support propagation reduces stack drift.

**Rigid contact geometry.** Box pairs use separating axes from face normals plus the nine possible edge cross products in 3D. Clipping the incident face against the reference face produces up to two distinct points in 2D or eight in 3D. Edge contacts use closest points on supporting segments. Disk and sphere tests use distance to the nearest feature. An embedded ball escapes through the nearest box face.

**Impulse resolution.** Point velocity includes the angular term ω × r. The normal and tangent effective masses include world inverse inertia at each lever arm. Iterative impulses project onto the nonnegative normal half-line and a Coulomb friction interval or disk. In 3D, both tangent axes share a step size equal to the reciprocal largest eigenvalue of the tangent velocity response to impulse. At convergence this makes sliding friction oppose the local slip direction. Fewer iterations can leave a residual slip or torque. Separate positional corrections prevent penetration correction from directly adding kinetic energy.

**Support loads.** The axis-aligned solver tracks which contact anchors each box along each gravity component. After resolving a stack it adds the reactions transmitted through these links to the reported normal impulses. This path uses each local normal impulse for friction. Use the rigid solver for coupled angular and friction response. In the rigid solver a near-rest stack aligned with gravity can transfer both its load and its moment down to a fixed or kinematic support. A weighted combination of contact vertices places the resultant through the projected center of pressure. If the required center lies beyond a patch edge, the ordinary contact solver handles that patch and the object can tip. The initial load estimate uses one supporting patch per body, so load sharing between several supports is approximate.

**Rotation.** Uniform solid inertia for a box uses Iₓₓ = m (sizeY² + sizeZ²) / 12 and cyclic permutations. A solid disk uses mR² / 2 and a solid sphere uses 2mR² / 5. The free asymmetric box uses an implicit midpoint solve in the principal frame with a matching Cayley rotation. Principal-axis, spherical and planar rotation use the angular exponential directly. The rigid solver works in double precision during a tick, then stores float transforms and velocities. Rotating physics poses wrap angles beyond one turn to keep precision. Authored animation keys retain their winding.

**Swept motion.** Continuous mode resolves initial contacts, estimates the earliest linear impact and advances translation and rotation to that time. The solver checks contact at the advanced pose, resolves the impulse and recomputes the remaining sweeps. A new angular velocity acts only over the time left after impact. Box pairs use overlapping time intervals on the separating axes. A persistent tangency along a floor permits motion across flush tile seams. Sphere pairs use a quadratic root. Sphere-box motion splits at slab crossings and solves the distance to each active face, edge or corner. The time estimate holds orientations fixed, so fast rotation can still cause early, late or missed contacts. Shorter ticks and angular subdivision reduce that risk.

**Bounds.** The latest tick's `Physics::stats` reports `substeps`, `sweepEvents` and limit flags. If `substepLimit` is set, travel exceeded the requested resolution and small objects can tunnel. After 64 consecutive swept impacts in a tick, a further impact sets `sweepLimit` and holds remaining travel to bound work. A free-spin solve that still fails after five recursive halvings holds the unresolved rotation and sets `spinLimit`. Raise the tick frequency, reduce velocity or avoid extreme aspect ratios if these occur. Large coordinates, high mass ratios, very dense overlaps and uneven stacks can reduce accuracy. Colliders are boxes and spheres only. There are no mesh contacts or joints. Fixed steps support repeatable runs with the same build and inputs. Cross-platform bitwise determinism has not been established.

## Checks

Run `ctest --test-dir build -C Release -R "physics|qa-dynamics|runtime" --output-on-failure` after building. The tests check integration error under step refinement, replay at different frame rates, layer locking, rest stability, materials, momentum and kinetic energy in a 1:3 elastic impact, kinematic transfer, contact orientation and ray intersections. Release builds execute all checks.

The rigid tests include a 100-second asymmetric free spin, torque supported by an independent DirectX orientation calculation, projected friction reaching no-slip rolling, ten-body centered stacks, off-center elastic impact, multiple rebounds in one tick, a 2 mm barrier at 6,000 m/s, rotated rays and runtime contact events. A seeded 40,000-pair check exercises both shape orders, separating displacements and reported impact times. It samples 20 positions on trajectories classified as misses. That sampling cannot rule out every possible missed contact.

Additional regressions check first-tick loads for both solvers along all six signed coordinate axes, a ten-second stack of five cubes offset by 1 cm and an overhanging box that must tip. The separate [mechanics suite](../tests/qa-dynamics.cpp) checks flush tile seams against a continuous floor and a raised step, shallow rays, spinning sphere impacts and analytic top precession. Its `--accuracy` run also measures sliding friction at three headings and rotation for impacts at the start, middle and end of a tick.

`build\out\Release\test-physics.exe --benchmark` adds CPU-only measurements. The default path measures 128 resting boxes on 2,048 static tiles over 1,200 ticks after 240 warmups. The rigid path measures 128 rotated boxes on one floor over 600 ticks after 120 warmups. These workloads differ and should be evaluated separately. Both exclude rendering, file I/O and scene construction.
