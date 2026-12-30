# Animation data flow in Blender 4.5 and Meridian

**The useful lesson is where to share work.** Meridian can search a shared GLB timeline once per pose while keeping each channel’s interpolation independent.

I inspected the [pinned Blender release](https://github.com/blender/blender/commit/8cb6b388974a817afedf1317ce26f0c75aa5f181) through the GitHub connector. Its [version header](https://github.com/blender/blender/blob/8cb6b388974a817afedf1317ce26f0c75aa5f181/source/blender/blenkernel/BKE_blender_version.h#L19-L24) identifies 4.5.0. I checked indexed excerpts from the official 4.5 manual and API because direct documentation pages were unavailable. This was a static review of Blender. The [subsequent benchmarks](qa-rig-intervals.md) measured Meridian alone.

## What the source shows

Blender’s [Action Editor](https://docs.blender.org/manual/en/4.5/editors/dope_sheet/modes/action.html) assigns an action and a slot. The slot selects a [collection of animation channels](https://docs.blender.org/api/4.5/bpy.types.ActionChannelbag.html). When the nonlinear animation stack has produced no result, the [active action dispatch](https://github.com/blender/blender/blob/8cb6b388974a817afedf1317ce26f0c75aa5f181/source/blender/blenkernel/intern/anim_sys.cc#L3968-L3989) passes that slot to the layered action evaluator. It [evaluates individual curves and applies the resulting properties separately](https://github.com/blender/blender/blob/8cb6b388974a817afedf1317ce26f0c75aa5f181/source/blender/animrig/intern/evaluation.cc#L143-L204).

Blender also separates [finalizing a bone’s deformation transform](https://github.com/blender/blender/blob/8cb6b388974a817afedf1317ce26f0c75aa5f181/source/blender/blenkernel/intern/armature_update.cc#L945-L962) from [applying weighted influences to vertices](https://github.com/blender/blender/blob/8cb6b388974a817afedf1317ce26f0c75aa5f181/source/blender/blenkernel/intern/armature_deform.cc#L203-L221). Meridian already has a similar boundary. It [evaluates node tracks and builds joint matrices](https://github.com/calebaiken/Meridian-Game-Engine/blob/e44e93c3676c0cdf814bdd9ecd655690ee1fc95e/engine/rig.cpp#L538-L585), then [applies morphs and skins vertices](https://github.com/calebaiken/Meridian-Game-Engine/blob/e44e93c3676c0cdf814bdd9ecd655690ee1fc95e/engine/rig.cpp#L662-L695).

## Shared timelines in Meridian 0.8

Meridian 0.7 [shared decoded key times](https://github.com/calebaiken/Meridian-Game-Engine/blob/e44e93c3676c0cdf814bdd9ecd655690ee1fc95e/engine/rig.cpp#L465-L480) but [searched them once per track](https://github.com/calebaiken/Meridian-Game-Engine/blob/e44e93c3676c0cdf814bdd9ecd655690ee1fc95e/engine/rig.cpp#L494-L509). Version 0.8 groups tracks by their original input accessor during import. For each fresh pose it finds the surrounding keys once per group. Endpoint holds, step behavior, quaternion interpolation, cubic tangents and morph widths remain specific to each track. [Duplicate writes to one node property are already rejected](https://github.com/calebaiken/Meridian-Game-Engine/blob/e44e93c3676c0cdf814bdd9ecd655690ee1fc95e/engine/rig.cpp#L435-L447). Blender groups channels by their intended target. Grouping by a shared time array is a separate design specific to Meridian.

| Acceptance probe | Expected result |
| --- | --- |
| Count searches on the [existing 64-joint fixture](https://github.com/calebaiken/Meridian-Game-Engine/blob/e44e93c3676c0cdf814bdd9ecd655690ee1fc95e/tests/rig.cpp#L509-L534) | One shared accessor took 1 search per fresh pose. The separate-accessor control still needed 64. Across 32 distinct samples the probe counted 32 versus 2,048 searches. |
| Interleave tracks with three independent clocks | Three searches per pose, 96 observed across 32 samples. Match the original positions, normals, tangents and bounds at keys, adjacent float times, reverse seeks and loop boundaries. |
| Repeat the [CPU benchmark](https://github.com/calebaiken/Meridian-Game-Engine/blob/e44e93c3676c0cdf814bdd9ecd655690ee1fc95e/tests/rig.cpp#L555-L573) on shared and separate timelines | See the [12,000 and 60,000 vertex results](rigging.md#reproduce-the-checks). Vertex deformation can dominate total time. The separate lookup-heavy fixture still measures complete CPU poses. |

## Follow-on

Reuse [temporary pose vectors](https://github.com/calebaiken/Meridian-Game-Engine/blob/e44e93c3676c0cdf814bdd9ecd655690ee1fc95e/engine/rig.cpp#L163-L168) per sampler. [Deformation currently constructs fresh state](https://github.com/calebaiken/Meridian-Game-Engine/blob/e44e93c3676c0cdf814bdd9ecd655690ee1fc95e/engine/rig.cpp#L662-L665). Count allocations after warm-up, target zero for repeated poses of one rig, and test alternating rigs for stale matrices, morph weights and excessive retained capacity. Keep concurrent samplers independent.
