# Native physics

The engine integrates enabled entities with an assigned body. Model positions are centers in metres. Size gives full extents. Motion uses seconds, velocities in m/s, acceleration in m/s² and mass in kilograms. The same solver runs in the editor and in `meridian-cli step`.

| Mode | Simulated axes | Treatment of Z |
| --- | --- | --- |
| 2D | X, Y | Preserved for drawing |
| 2.5D | X, Y | Preserved for visual layers |
| 3D | X, Y, Z | Simulated |

Overlapping XY shapes can interact across visual layers. Planar motion preserves stored Z position and Z velocity, X/Y tilt and X/Y angular velocity. A sphere uses half the smallest active size component as its radius and becomes a disk in planar modes. The collider is independent of the displayed mesh.

By default, boxes are axis-aligned and angular motion is locked. In the inspector, assign a physics body and enable **Rotate collider and body**, **Use rotated box** on a fixed box or **Allow spin** on a sphere. Enabling rotation on a solid body opts the scene into rigid body contact resolution. In planar modes, positive Z rotation carries +X toward +Y. In 3D the box axes use the renderer's Z, X, Y rotation order.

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
| `entity.gravityScale` | 1 | Multiplier for uniform gravity, from −10 to 10 |
| `entity.friction` | 0.5 | Coulomb coefficient, from 0 to 10 |
| `entity.restitution` | 0.15 | Normal rebound ratio, from 0 to 1 |
| `entity.category` | 1 | One or more membership bits in the range 1 to 2,147,483,647 |
| `entity.mask` | 2,147,483,647 | Accepted layers, from 0 to 2,147,483,647 |
| `entity.sensor` | false | Report overlaps without separating bodies or applying collision impulses |

Body `none` and disabled entities are excluded. A `static` body stays fixed and its stored velocities are ignored. A `kinematic` body moves at its prescribed velocity and can push dynamic bodies. It retains its path even against static geometry. Only a `dynamic` body responds to gravity, damping and impulses.

Set `gravityScale` on an entity to multiply the scene's uniform gravity on its active axes. With `physics.gravity` set to `[0, -8, 0]`, a dynamic body at scale `0.5` accelerates downward at 4 m/s² and one at `-1` accelerates upward at 8 m/s². At zero the body keeps its inertia. [Local fields](fields.md), damping and contact impulses still apply. Dynamic sensors follow the same gravity rule.

`meridian-cli schema` reports the bounds and default under `gravityScale`. Inspect and patch expand an omitted value to 1, so a guarded patch can replace `/entities/0/gravityScale` on an older scene. Compact saves omit 1 and retain other values even if the body is currently static or disabled.

Enable **Continuous collision** under Physics for fast translation or rotation. For a quickly rotating long, thin object raise **Substeps** and **Tick rate** as needed. The inspector reports substep and swept-impact counts while simulating.

## Collision filtering and sensors

Open **Collision filtering** on a physics body. **Body** selects its layers and **Mask** selects layers it accepts. Layer 1 has value 1, layer 2 has value 2 and layer 31 has value 1,073,741,824. Combine memberships with bitwise OR. The names on the first eight rows are suggestions. The solver treats every row the same. **Accept all** and **None** set the entire mask. **Reset** restores layer 1 and accepts every layer.

Both participants must accept a pair. The test is `(a.category & b.mask) != 0 && (b.category & a.mask) != 0`. An empty mask excludes all collision pairs and makes an object invisible to rays. An entity can still move under gravity or prescribed motion. Existing scenes default to layer 1, accept all layers and remain solid.

Enable **Sensor** for a trigger volume. Any pair containing a sensor reports `Contact::sensor == true` and zero normal impulse. Sensors can move, rotate and overlap each other. They never block, support or push any body. Dynamic sensors still receive gravity and damping. Use a static or kinematic body for a volume that should stay fixed or follow prescribed motion. Automatic events require at least one dynamic or kinematic body. A direct `overlaps` query also tests static bodies against each other.

Discrete sensing samples poses at the solid solver's motion increments. A fast object can pass entirely between samples. Moving or spinning a sensor does not increase the solid solver's substep count. Enable continuous collision for fast translation or rotation. The solver tests crossings up to each actual solid impact and recomputes them along the new trajectory. Sensor hits do not use any of the 64 impact slots or split the trajectory. A sensor that reaches the angular search limit can miss a brief overlap. The solid bodies still advance normally.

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

The solver reads current body types and enable flags each tick. With no enabled dynamic or kinematic body it still evaluates the field clock, clears the previous contacts, reports one substep and advances time. Both solvers skip static-static contacts, so this case needs no collision sort. Explicit queries still see static bodies at their current transforms, even when application code has just moved them. A stationary kinematic body remains eligible for automatic contacts.

On the locked path, only enabled bodies with colliders need broad-phase storage. Visual entities with body `none` cost no proxy slots. A local array holds up to 64 active body addresses while the solver chooses its integration path. At or below that count the locked solver prepares the bodies directly from those addresses. Above it the solver scans the entities again in the same order. The array lasts for one tick and places no limit on the number of bodies.

Static bounds, including those of rotated triggers, are computed once per tick. The locked solver refreshes moving intervals after each drift and before each additional correction pass. It checks the interval order on every pass. Links to the next moving interval are rebuilt on the first pass of each substep and whenever that order changes.

The initial reservation requests one slot per active body. When a later tick exceeds available capacity, the solver requests the larger of the new count or roughly 1.5 times the old capacity. This keeps incremental growth inexpensive. Support links reuse a buffer across substeps and ticks. Growth in the number of active bodies, links or contacts can require fresh allocations. A reset keeps this storage for replay. Copies preserve public state and fractional time without copying transient workspace. Destroying the solver releases its retained capacity.

The contact list covers the latest completed tick. Each pair appears once with its maximum observed penetration depth and a unit normal pointing from A toward B. The `point` is the world-space centroid of that contact patch, with Z zero in planar modes. The `pointCount` gives the number of manifold points. The low-cost axis-aligned path reports a single representative point. The scalar `normalImpulse` adds the magnitudes of solved normal impulses for the pair throughout the tick in N s. A rebound can have positive impulse with zero penetration. When an initial contact separates during a continuous tick, the tick retains that contact. Static-static pairs are skipped. An advance that completes zero ticks retains the prior list. To process every tick individually, call `step` or consume runtime contact events.

`raycast` projects the direction into the active dimensions, normalizes it in double precision and returns the nearest eligible collider within the distance limit. Each finite, nonzero projected direction is valid regardless of scale. A zero projected direction returns no result. Box queries treat a ray as parallel to a slab only when the corresponding direction component is zero in the box frame. This keeps shallow, long-range intersections. Equal distances favor the smaller ID. A ray starting inside returns distance zero and a normal opposite the ray.

### Read-only queries

```cpp
// Ray from the viewpoint of a layer-2 object, restricted to layers 1 and 4.
meridian::QueryFilter filter;
filter.category = 2;
filter.mask = 1 | 8;
filter.ignore = 7;
filter.includeSensors = false;
auto surface = solver.raycast(scene, {0, 5, 0}, {0, -1, 0}, 10, filter);

// Inspect trigger contacts involving entity 7.
meridian::QueryFilter triggers;
triggers.includeSolids = false;
auto here = solver.overlaps(scene, 7, triggers);
auto duringTick = solver.contactsFor(scene, 7, triggers);
```

`overlaps` tests current transforms and returns contacts with zero impulse. It checks the subject's own collision permissions before applying the additional filter. `contactsFor` reads the last completed tick, including transient crossings, and uses the other entity's current category and mask for filtering. Results use the same ascending ID pairs and normal convention as `solver.contacts`. Neither query advances time or changes the contact history.

`QueryFilter` defaults to all categories and all mask bits with `includeSensors` and `includeSolids` enabled. Its `ignore` field excludes one target ID, with zero meaning no exclusion. The query and target must accept each other. For contact queries the target is the other body, and the inclusion flags describe the pair. A sensor subject overlapping a solid therefore counts as a sensor result. Ray and sphere casts classify the hit object itself and expose its `sensor` flag. The four-argument ray call uses the default filter.

### Sphere and disk casts

Use `Physics::sphereCast` to check clearance along a straight path. It returns an `std::optional<meridian::SphereCastHit>` for the nearest eligible collider. The query uses current poses, ignores target motion and leaves time, contacts and solver statistics unchanged. For the equivalent command and JSON output, see [Cast a ray or sphere from the command line](cast.md).

```cpp
meridian::QueryFilter solids;
solids.ignore = 7; // Skip the body carrying the probe.
solids.includeSensors = false;
// Origin, direction, maximum center travel in metres, radius in metres.
auto hit = solver.sphereCast(scene, {0, 2, 0}, {0, -1, 0}, 5.f, .25f, solids);
```

The probe is a sphere in 3D and a disk in the XY plane in 2D and 2.5D. In planar modes it ignores the target layer and the direction's Z component. Both returned positions retain the origin's Z and the normal has zero Z. Boxes follow the collider orientation. The calculation accounts for the rounded clearance region around each edge and corner.

* `distance` is the center's travel in metres, independent of direction magnitude. Both range endpoints count. Equal computed distances favor the smaller entity `id`.
* For a positive radius, `center` is the probe center at first contact, `point` is the nearest point on the target surface and `normal` is its outward unit normal. An overlap or tangency at the origin sets `initialOverlap` and returns zero travel, even when moving away. Inside a box the nearest face wins, breaking ties in local X, Y, Z order and choosing the positive side at zero. Coincident sphere centers use the opposite of the projected unit direction.
* Radius zero delegates to `raycast`. Then `center` and `point` both equal the ray hit position. A ray starting inside returns the origin and a normal opposite the ray.

Pass a finite origin, a finite nonnegative radius and a finite, nonzero direction in the active dimensions. The native range accepts nonnegative values including positive infinity. Range zero tests just the origin and still requires a valid direction. Invalid input and a miss both return an empty optional.

The query compares travel in double precision before returning float values. A positive-radius cast skips hits whose distance or positions exceed the finite float range. It applies no resting-contact tolerance. Very small gaps and near tangencies remain sensitive to rounding, particularly at large coordinates. Each call scans the scene once and uses fixed-size temporary storage.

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

For tick length Δt, dynamic velocity updates to (v + s g Δt) exp(−damping Δt), where s is the body's gravity scale, g is uniform gravity and v includes any local field impulse. The solver uses this velocity for the position update. Discrete motion aims for travel below 45% of each active diameter or extent. Angular subdivision also bounds the corner arc length and aims for at most 0.2 rad per increment. The broad phase sorts bounding intervals on the axis of greatest center spread and skips static-static comparisons.

The original axis-aligned solver remains the default when all active solid bodies have rotation locked and continuous collision is off. A rotated sensor can use its own orientation in either solver. Both solvers use geometric mean friction and the higher restitution.

**Rebound.** To keep resting contacts from bouncing, both solvers suppress rebound for closing speeds up to `1.5 Δt |g·n| max(|sA|, |sB|, |sA − sB|)`. Here n is the contact normal. Each static or kinematic participant contributes a scale of zero. The difference term accounts for bodies accelerating toward each other under opposite gravity. The rigid solver uses a minimum threshold of 0.00001 m/s.

**Rigid contact geometry.** Box pairs use separating axes from face normals plus the nine possible edge cross products in 3D. Clipping the incident face against the reference face produces up to two distinct points in 2D or eight in 3D. Edge contacts use closest points on supporting segments. Disk and sphere tests use distance to the nearest feature. An embedded ball escapes through the nearest box face.

**Impulse resolution.** Point velocity includes the angular term ω × r. The normal and tangent effective masses include world inverse inertia at each lever arm. Iterative impulses project onto the nonnegative normal half-line and a Coulomb friction interval or disk. In 3D, both tangent axes share a step size equal to the reciprocal largest eigenvalue of the tangent velocity response to impulse. At convergence this makes sliding friction oppose the local slip direction. Fewer iterations can leave a residual slip or torque. Separate positional corrections prevent penetration correction from directly adding kinetic energy.

**Support loads.** The axis-aligned solver tracks which contact anchors each box along each gravity component. After resolving a stack it adds the reactions transmitted through these links to the reported normal impulses. This path uses each local normal impulse for friction. Use the rigid solver for coupled angular and friction response. In the rigid solver a near-rest stack aligned with gravity can transfer both its load and its moment to a fixed or kinematic support, including a ceiling under reversed gravity. A zero-scale body can transmit load. Pairs with opposing gravity rely on iterative contact resolution. A weighted combination of contact vertices places the resultant through the projected center of pressure. If the required center lies beyond a patch edge, the ordinary contact solver handles that patch and the object can tip. The initial load estimate uses one supporting patch per body, so load sharing between several supports is approximate.

**Rotation.** Uniform solid inertia for a box uses Iₓₓ = m (sizeY² + sizeZ²) / 12 and cyclic permutations. A solid disk uses mR² / 2 and a solid sphere uses 2mR² / 5. The free asymmetric box uses an implicit midpoint solve in the principal frame with a matching Cayley rotation. Principal-axis, spherical and planar rotation use the angular exponential directly. The rigid solver works in double precision during a tick, then stores float transforms and velocities. Rotating physics poses wrap angles beyond one turn to keep precision. Authored animation keys retain their winding.

### Continuous collision

The solver resolves initial contacts and advances translation and rotation to the earliest detected solid impact. At the advanced pose it checks the contact, resolves the impulse and recomputes the remaining sweeps. A new angular velocity acts only over the time left after impact.

**Translation.** If neither box changes orientation, the solver uses analytic translation sweeps. Spinning a sphere leaves its geometry unchanged. Box pairs use overlapping time intervals on separating axes. A persistent tangency along a floor permits motion across flush tile seams. Sphere pairs use a quadratic root. Sphere-box motion splits at slab crossings and solves the distance to each active face, edge or corner.

**Rotating boxes.** The broad phase includes both center travel and possible growth in projected extent. For a constant spin with speed ω and corner radius R the extra extent per axis is at most min(R, RωΔt). A second test rejects pairs whose bounding spheres cannot meet. Neither bound creates a contact. The solver evaluates actual oriented geometry at candidate times.

1. Find a separating unit normal n from the largest box interval gap, or from the closest point on a box to a sphere center.
2. Bound how much the gap could close, first with n fixed in the world and then with n following each uniformly spinning box. A rotating plane can track a long face efficiently even near the rotation center. Each bound independently certifies an interval of separation. Advance by the longest certified interval.
3. Recompute the poses from the start of the flight. For a gap at most 10⁻⁸ m, require a confirmed contact manifold using the ordinary 10⁻⁷ m tolerance. These thresholds apply to spatial separation. Near tangency, the same spatial error can correspond to a larger error in time.

For a plane turning at angular velocity Ω and an offset vertex u turning at ω, the projected derivative is `((Ω − ω) × n) · u`. Its second derivative has magnitude at most `R |Ω − ω| (|Ω × n| + |ω|)`. The largest linearized vertex projection is convex, so the chord between its endpoint values bounds it above throughout the interval even when the supporting vertex changes. Adding the quadratic remainder and the relative center-motion bound gives the conservative advance. The code reserves 10⁻¹⁰ m of the gap for rounding.

**Free precession.** For a non-principal free box the search uses a looser tip-speed allowance of `3 R |ω₀|`. One check on the scale of this bound comes from ordered principal moments I₁ ≤ I₂ ≤ I₃. The invariant `2 (I₁ + I₃) E − |L|²` weights the squared principal components of ω by I₁I₃, I₂(I₁ + I₃ − I₂) and I₁I₃. The middle weight lies between one and two times I₁I₃ by the moment triangle inequality. Consequently `|ω(t)| ≤ √2 |ω₀|` in torque-free motion. The numerical trajectory limits each midpoint piece to Δt |ω| ≤ 0.25, leaving margin for interpolation. This argument assumes converged free motion. Finite precision, nearly parallel axes and failed nonlinear solves limit the guarantee.

**Existing contacts.** A separating solid can hit the same face again in one increment. After the initial contact solve, the search checks for an opening velocity across the patch and verifies clearance beyond the contact tolerance before searching again. Sustained contact and separations too small to verify during this check stay in a single contact episode. Repeated contact during such an episode can require a higher tick rate. Sensors already observed in the increment need no additional event for that pair.

### Work limits and diagnostics

`Physics::stats` describes the last completed tick. `substeps` counts the requested motion increments, `sweepEvents` counts swept solid events and `angularSweeps` counts rotating pair searches including sensors. A search can reject a pair without producing a contact. See [runtime totals](runtime.md#solver-diagnostics) for frame catch-up and replay.

| Flag | Meaning and response |
| --- | --- |
| `substepLimit` | Motion requested more subdivisions than configured. Discrete steps can miss small objects. A continuous sweep can still succeed. |
| `sweepLimit` | After 64 solid impacts, the next one holds remaining travel in this tick. |
| `angularSweepLimit` | A rotating pair could not be resolved in 96 iterations, progress stalled or trial rotation failed. For a solid pair with a dynamic body, the solver holds the tick at the last safe travel time. A sensor or pair with only prescribed motion leaves travel unchanged. No hit is inferred from exhaustion. |
| `spinLimit` | The free-spin solve needed more than 64 midpoint pieces or failed after five recursive halvings of a piece. The unresolved part of the rotation is held. |

Raise the tick frequency, reduce the speed or avoid extreme aspect ratios if these flags occur. Large coordinates, high mass ratios, very dense overlaps and uneven stacks can reduce accuracy. Colliders are boxes and spheres only. There are no mesh contacts or joints. Fixed steps support repeatable runs with the same build and inputs. Cross-platform bitwise determinism has not been established.

## Checks

Run `ctest --test-dir build -C Release -R "physics|qa-dynamics|qa-sensors|qa-rotation|runtime" --output-on-failure` after building. The tests check integration error under step refinement, replay at different frame rates, layer locking, rest stability, materials, momentum and kinetic energy in a 1:3 elastic impact, kinematic transfer, contact orientation and ray intersections. Release builds execute all checks.

The rigid tests include a 100-second asymmetric free spin, torque supported by an independent DirectX orientation calculation, projected friction reaching no-slip rolling, ten-body centered stacks, off-center elastic impact, multiple rebounds in one tick, a 2 mm barrier at 6,000 m/s, rotated rays and runtime contact events. A seeded 40,000-pair check exercises both shape orders, separating displacements and reported impact times. It samples 20 positions on trajectories classified as misses. That sampling cannot rule out every possible missed contact.

Additional regressions check first-tick loads for both solvers along all six signed coordinate axes, a ten-second stack of five cubes offset by 1 cm and an overhanging box that must tip. The separate [mechanics suite](../tests/qa-dynamics.cpp) checks flush tile seams against a continuous floor and a raised step, shallow rays, spinning sphere impacts and analytic top precession. Its `--accuracy` run also measures sliding friction at three headings and rotation for impacts at the start, middle and end of a tick.

Sensor checks cover asymmetric masks, the highest membership bit, static queries, rotated trigger volumes, changes between sensor and solid interactions, and a trajectory crossing more than 64 thin sensors. A reflecting wall blocks one sensor and redirects the body through another.

`build\out\Release\test-physics.exe --benchmark` adds CPU-only measurements. The default path measures 128 resting boxes on 2,048 static tiles over 1,200 ticks after 240 warmups. The rigid path measures 128 rotated boxes on one floor over 600 ticks after 120 warmups. The angular path measures 128 moving sensors crossing 128 stationary spheres at 7,200°/s over 600 ticks after 120 warmups. Each sensor starts at −30° on every trial. The timed interval excludes that reset, rendering, file I/O and scene construction. Compare equivalent workloads on the same machine.

### Comparing solver storage and tick cost

In a configured build with testing enabled, build the optional probe and run the independent [storage and replay checks](../tests/qa-physics-storage.cpp).

```sh
cmake --build build --config Release --target bench-physics test-qa-physics-storage
ctest --test-dir build -C Release -R '^qa-physics-storage$' --output-on-failure
```

Run `build\out\Release\bench-physics.exe` with the Visual Studio generator or `build/out/bench-physics` with a single-configuration Linux build.

The optional [physics performance probe](../tests/physics-performance.cpp) uses the public C++ API. Build the same probe source against each revision's own headers and libraries. Use the same compiler, optimisation level and host. Run each executable without arguments. The CSV separates first-tick allocation calls, cumulative bytes and largest request from the totals over 512 timed ticks following 64 warmups. It reports the median and nearest-rank 95th percentile in microseconds. The final signature covers stored poses, velocities and ordered contacts. A matching signature is a quick comparison alongside the numerical and replay tests.

The probe covers 32,768 visual entities with zero or eight bodies, 4,096 static tiles with zero or 32 dynamic boxes, and eight stacks of eight boxes. The optional distant kinematic body requests 16 substeps while staying clear of the stacks. The oriented workloads enable rigid resolution at zero starting rotation. Allocation counts cover ordinary C++ allocation requests on the measuring thread. They exclude scene construction, allocator overhead, aligned or library-specific allocation paths and process memory. Tick timings include the allocation counter's overhead and host scheduling.

For a stricter comparison, use the [physics trace procedure](qa-physics-trace.md). It checks every recorded tick and ordered contact instead of only the final state.

### Storage and timing results, 30 December 2026

Six [paired runs](evidence/0.14.0/physics.json) compared 0.13 (`49983ba45e4d`) and the 0.14 candidate on a shared Windows x64 host with variable load. Both used Release builds. The first executable alternated between pairs. Each timing column gives the median of six per-run statistics in microseconds per tick. The final column counts pairs in which the candidate had a lower median. The stack results varied across runs, and these CPU measurements do not predict game frame rates.

| Workload | 0.13 median | 0.14 median | 0.13 P95 | 0.14 P95 | Faster pairs |
| --- | ---: | ---: | ---: | ---: | ---: |
| Visual only | 398.4 | 32.2 | 683 | 47.55 | 6/6 |
| Visual with eight bodies | 447.15 | 33.75 | 682.65 | 50.4 | 6/6 |
| Static tiles | 109.75 | 6.85 | 123.35 | 7.3 | 6/6 |
| Static oriented tiles | 407.425 | 14.2 | 468.5 | 15.85 | 6/6 |
| Tiles with moving bodies | 149.225 | 129.9 | 165.55 | 143.3 | 6/6 |
| Oriented tiles with moving bodies | 487.175 | 377.35 | 643.5 | 462.4 | 6/6 |
| Locked stacks | 17.55 | 15 | 18.45 | 15.25 | 5/6 |
| Locked stacks, 16 substeps | 235.25 | 205.825 | 259.9 | 212.4 | 5/6 |
| Rigid stacks | 160.3 | 145.4 | 169.65 | 150.35 | 4/6 |

All 54 final signatures matched. The first tick in the visual scene previously requested 2,621,479 bytes. The candidate requested zero with no bodies and 640 bytes with eight. During the 512 timed ticks per run, the locked stacks previously made 5,632 allocations at one substep and 90,112 at 16 substeps. The candidate made zero measured allocations in the timed section of every workload. The independent storage suite passed 18,067 checks, including activation changes, replay and support loads. The accuracy run passed 153 mechanics checks.

### Physics implementation checklist

The physics lead is responsible for the native solver, runtime regressions, measured cost and known limits. Independent QA reviews the public API and checks the analytical references separately.

| Area | Required evidence |
| --- | --- |
| Native correctness | Run physics and runtime tests in x64 Release, including energy, load transfer, trigger isolation, reset and catch-up diagnostics. |
| Angular collision | At 120 Hz and one allowed increment, rotate a 4 m × 0.02 m × 0.1 m bar through 90°. Check both target shapes in all three dimensions with and without impulses. Check hit and miss controls 0.2 mm on either side of the rim. |
| Bounded work | Force a long, repeatedly grazing flight. Confirm the diagnostic, zero artificial contacts and uninterrupted sensor motion. |
| Performance | Record measured median and 95th percentile tick cost for each CPU workload. Preserve test settings and distinguish shared-host timings from a dedicated performance run. |
| Independent review | Run the mechanics, accuracy, sensor and rotation suites against the same build. Keep independent signoff separate. |

### Engineering signoff, 29 December 2026

Newton, Physics Systems. The integrated Windows x64 Release build passed the implementation checklist for boxes, disks, spheres, angular sweeps and sensor events. This signoff covers the settings below and the documented bounds. Kepler's [independent acceptance report](qa-rotation.md) includes the build identity and replay instructions.

* The native tests passed 580 physics checks and 135 runtime checks. A 100 s free spin reached maximum relative errors of 5.46 × 10⁻⁶ in angular momentum and 4.83 × 10⁻⁶ in kinetic energy. Over 10 s, the five offset cubes had zero height drift at the stored float precision. The largest measured vertical speed in 3D was 3.42 × 10⁻¹⁸ m/s.
* The integrated public-interface runs passed 153 mechanics checks including accuracy, 928 sensor checks and 767 angular checks. Peak angular-suite errors were 3.71 × 10⁻⁷ in the unit normal, 1.03 × 10⁻⁷ m at the point and 2.54 × 10⁻⁵ N·s in normal impulse. These maxima describe the test fixtures.
* The CLI quarter-turn comparison placed a stationary 1 kg target at radius 1.5 m and azimuth 45°. A kinematic arm turned at 10,800°/s with gravity, damping, restitution and friction set to zero. SHA-256 prefix `ac6ceda9b0e8` detected 0 of 12 crossings. The integrated executable `9f5d021611a3` detected 12 of 12. All six solid cases reached the deliberately low substep cap and none reached the angular search limit. The impulse was 282.517 N·s against a sphere, 283.051 N·s against a box and zero for each sensor. The desk visualization infers entry time from the measured face normal and known speed.
* A separate limit test used 100 turns over one second with drifting centers and repeated near misses. Both modes reported search exhaustion with no spurious contact. The solid case held travel and the sensor case preserved it.

Three serial runs of `test-physics.exe --benchmark` on the shared development machine, executable SHA-256 prefix `4f9c0e06abc4`, yielded the following results. Each column reports the median of its three per-run statistics. Other work was running, so these timings are indicative and include scheduling variation. They exclude rendering and provide no end-to-end frame-rate guarantee.

| CPU workload | Median tick | 95th percentile tick |
| --- | ---: | ---: |
| 128 resting boxes, 2,048 tiles | 0.6982 ms | 1.3855 ms |
| 128 oriented boxes, one floor | 0.3616 ms | 0.4764 ms |
| 128 rotating trigger and sphere pairs | 0.3449 ms | 0.4840 ms |
