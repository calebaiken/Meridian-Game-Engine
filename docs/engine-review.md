# Meridian engineering review

29 December 2026 · Rendering, asset loading and production tools

## What matters for a small engine

Keep the editor, the runtime and disposable project data separate. Import a model once. Spend lighting and geometry work where the camera can resolve it. Record the time to a usable frame, the cost of a steady frame, peak memory, and installed and temporary bytes separately. Improvements in one measure can make another worse.

This is a remote source and documentation review. We did not install or execute the other engines, reproduce proprietary implementations, or measure their performance against Meridian. The optimization measurements below are Meridian-only.

| Evidence | Exact scope |
| --- | --- |
| Unreal Engine | [5.9.0 version file](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/Engine/Build/Build.version) at 7db6902d. Selected source read through GitHub under [Epic's terms](https://www.unrealengine.com/eula/unrealengine). The [Windows setup notes](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/README.md#windows) list an additional binary download of at least 18 GiB. |
| Godot | [4.8 stable](https://github.com/godotengine/godot/blob/6b1d9928daae3867beddb1110a99468b4b09cf34/version.py#L3-L6) at 6b1d9928. The [MIT license](https://github.com/godotengine/godot/blob/6b1d9928daae3867beddb1110a99468b4b09cf34/LICENSE.txt) permits an independent source review. |
| Unity | Unity 6.0 manual and the [MIT-licensed native rendering sample](https://github.com/Unity-Technologies/NativeRenderingPlugin/blob/522254181faf188efa8b50c3e3bf6fce720b26e4/LICENSE) at 52225418. The [C# reference repository](https://github.com/Unity-Technologies/UnityCsReference/blob/0b5e4793185fd48e2c5971e0975df8005981fd96/README.md) describes a beta snapshot. Its [reference-only terms](https://unity.com/legal/licenses/unity-reference-only-license) limit use to work on Unity-developed content. The [Graphics package terms](https://github.com/Unity-Technologies/Graphics/blob/09e812d2cbd497aa507fe67c07319cd9e384388c/LICENSE.md) also specify Unity-dependent use. No conclusions about private C++ internals. |
| Blender | [4.5.0 review](blender.md) of transform pivots, mesh editing, animation slots and skinning. Three pinned Khronos exports tested with Meridian. |
| Tool boundary | [Reverse Engineer Anything](https://github.com/morluto/rea) 6.4.0 inspected the Windows resources of Meridian's own binaries. MSVC dumpbin independently reported DLLs and sections. Neither tool profiled Unreal, Unity, Godot or Blender. |

## The decisions

### 1. Stop paying twice for an import

Godot distinguishes a [live resource cache hit](https://github.com/godotengine/godot/blob/6b1d9928daae3867beddb1110a99468b4b09cf34/core/io/resource_loader.cpp#L800-L809), [replacement](https://github.com/godotengine/godot/blob/6b1d9928daae3867beddb1110a99468b4b09cf34/core/io/resource_loader.cpp#L582-L596) and [source or importer changes](https://github.com/godotengine/godot/blob/6b1d9928daae3867beddb1110a99468b4b09cf34/editor/file_system/editor_file_system.cpp#L673-L693). Unreal separates [the identity of derived data](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/Engine/Source/Developer/DerivedDataCache/Public/DerivedDataCacheKey.h#L91-L102) from [where a result may be stored](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/Engine/Source/Developer/DerivedDataCache/Public/DerivedDataCachePolicy.h#L52-L72). Unity [rebuilds platform-dependent artifacts](https://docs.unity.com/en-us/engine/6000.0/manual/assets-and-media/asset-database/contents) from the project.

Meridian's import path decoded a GLB to inspect it, then independently decoded it when it first became visible. A third read could supply the clip list. The small solution is a single validated decode, a temporary GPU upload, and a cache replacement only after success. Preserve the last good asset when replacement fails. Keep undo data limited to authored values. An on-disk cache needs a demonstrated benefit after this fix.

**Acceptance.** Move two temporary test models out of the way between import and first draw. Both must render and expose clip lists without another asset load. Retry a malformed replacement and check the previous image, camera and undo history. Test a linked reload independently.

### 2. Balance what fits with what arrives this frame

Unreal's Nanite manager budgets [residency, pending pages and installs](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/Engine/Source/Runtime/Engine/Private/Rendering/NaniteStreamingManager.cpp#L57-L95). It limits [new requests by available queue space](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/Engine/Source/Runtime/Engine/Private/Rendering/NaniteStreamingManager.cpp#L3904-L3968). The raster path supports [a second visibility pass after depth is updated](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/Engine/Source/Runtime/Renderer/Private/Nanite/NaniteCullRaster.cpp#L7094-L7168). Godot chooses [per-surface detail using projection, distance and scale](https://github.com/godotengine/godot/blob/6b1d9928daae3867beddb1110a99468b4b09cf34/servers/rendering/renderer_rd/forward_clustered/render_forward_clustered.cpp#L1103-L1135).

Start with optional, screen-space detail for procedural curves. Keep authored segments as the upper bound and give final frame export an exact mode. For larger imported meshes, measure time in decode, upload and draw before committing to a page format. Retain full detail for moving silhouettes until error bounds exist for them. Measure 95th percentile frame duration on a moving camera, screen-space silhouette error and changes in triangle count.

### 3. Give each light a bounded footprint

[Unity Forward+](https://docs.unity.com/en-us/engine/6000.0/manual/render-pipelines/universal-render-pipeline/introduction/urp-concepts/rendering-paths/forward-rendering-paths) partitions screen coverage by tile. [Godot's cluster builder](https://github.com/godotengine/godot/blob/6b1d9928daae3867beddb1110a99468b4b09cf34/servers/rendering/renderer_rd/cluster_builder_rd.cpp#L290-L313) additionally reserves space for depth information and [builds GPU lists](https://github.com/godotengine/godot/blob/6b1d9928daae3867beddb1110a99468b4b09cf34/servers/rendering/renderer_rd/cluster_builder_rd.cpp#L438-L469). [Lumen's surface updates](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/Engine/Source/Runtime/Renderer/Private/Lumen/LumenSceneRendering.cpp#L1756-L1773) prioritize requests in distance buckets. [Unreal's shadow cache](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/Engine/Source/Runtime/Renderer/Private/VirtualShadowMaps/VirtualShadowMapCacheManager.cpp#L1102-L1141) ties reuse to resource compatibility.

Meridian can bound each 16 × 16 pixel tile with 128 bits for 128 light slots. At 1920 × 1080 this is 120 × 68 × 16 = 130,560 logical bytes. This proposal deliberately omits depth slices. Test it with all lights overlapping, small lights near tile seams, an emitter crossing the near plane and unrelated objects outside the view. Compare against a reference that evaluates every source. Track shadow budgets separately so exhausted shadow space never erases illumination.

### 4. Keep setup work away from the first visible frame

Unreal separates [compiled shaders](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/Engine/Source/Runtime/RenderCore/Public/ShaderCodeLibrary.h#L222-L230) from [pipeline batches](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/Engine/Source/Runtime/RenderCore/Public/ShaderPipelineCache.h#L31-L42) and [states actually encountered](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/Engine/Source/Runtime/RenderCore/Public/ShaderPipelineCache.h#L55-L60). Unity's [SRP Batcher](https://docs.unity.com/en-us/engine/6000.0/manual/analysis/graphics-performance-profiling/in-urp/reduce-draw-calls-urp/srpbatcher/srpbatcher) reuses material buffers. Its public native example separates [graphics device events](https://github.com/Unity-Technologies/NativeRenderingPlugin/blob/522254181faf188efa8b50c3e3bf6fce720b26e4/PluginSource/source/RenderingPlugin.cpp#L88-L162), [backend selection](https://github.com/Unity-Technologies/NativeRenderingPlugin/blob/522254181faf188efa8b50c3e3bf6fce720b26e4/PluginSource/source/RenderAPI.cpp#L5-L48), and [render-thread requests](https://github.com/Unity-Technologies/NativeRenderingPlugin/blob/522254181faf188efa8b50c3e3bf6fce720b26e4/UnityProject/Assets/UseRenderingPlugin.cs#L183-L211). A sample establishes the public integration pattern only.

Keep scene shaders compiled at build time. Keep material constants stable until edits. Track any driver compilation stutter separately. For a small set of shaders there is no measured justification yet for a persistent cache of every graphics pipeline. Verify both the first and repeated draw after a material change, device reset and asset reload.

### 5. Avoid allocating an effect when it has no consumer

[Unity's render graph](https://docs.unity.com/en-us/engine/6000.0/manual/render-pipelines/universal-render-pipeline/customizing-urp/render-graph/introduction) reasons about resource lifetimes and [pass merging](https://docs.unity.com/en-us/engine/6000.0/manual/render-pipelines/universal-render-pipeline/customizing-urp/render-graph/optimize). [Unreal's graph builder](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/Engine/Source/Runtime/RenderCore/Private/RenderGraphBuilder.cpp#L1345-L1379) handles dependencies and pass culling. [Godot's mobile renderer](https://github.com/godotengine/godot/blob/6b1d9928daae3867beddb1110a99468b4b09cf34/servers/rendering/renderer_rd/forward_mobile/render_forward_mobile.cpp#L915-L1042) conditions its post-processing path on render settings.

For Meridian's current D3D11 renderer a short explicit pass schedule is sufficient. Count live color, depth, ID, shadow and effect surfaces individually. Never charge unused bloom targets to a pixel-art scene. Keep an editor ID buffer only when selection, outlines or callers need it, and retain explicit picking semantics in the editor.

### 6. Protect pixel alignment and depth ordering

Godot tests [canvas state](https://github.com/godotengine/godot/blob/6b1d9928daae3867beddb1110a99468b4b09cf34/servers/rendering/renderer_rd/renderer_canvas_render_rd.cpp#L2196-L2237) and [texture compatibility](https://github.com/godotengine/godot/blob/6b1d9928daae3867beddb1110a99468b4b09cf34/servers/rendering/renderer_rd/renderer_canvas_render_rd.cpp#L2444-L2466) when batching, handles [odd and even viewports](https://github.com/godotengine/godot/blob/6b1d9928daae3867beddb1110a99468b4b09cf34/servers/rendering/renderer_viewport.cpp#L53-L80), and keeps [variable sprite timing](https://github.com/godotengine/godot/blob/6b1d9928daae3867beddb1110a99468b4b09cf34/scene/2d/animated_sprite_2d.cpp#L201-L282) distinct from camera smoothing. Unity documents [atlas settings](https://docs.unity.com/en-us/engine/6000.0/manual/unity2d/sprite/atlas/sprite-atlas-reference), [pixel camera controls](https://docs.unity.com/en-us/engine/6000.0/manual/unity2d/2d-urp/2d-pixelperfect/ref) and [2D light targeting](https://docs.unity.com/en-us/engine/6000.0/manual/unity2d/2d-urp/2d-index/2dlight-properties).

Batch adjacent compatible sprites. Preserve the painter's order for a translucent A, B, A stack. Keep transforms and physics continuous. Apply the same optional presentation grid to drawing and picking. Test camera steps of a quarter pixel at both 320 × 180 and 321 × 181. In 2.5D, show the collision plane separately from the visual depth of a card.

### 7. Treat a film frame as a precise time interval

Unreal Movie Render Pipeline distinguishes [sample advances](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/Engine/Plugins/MovieScene/MovieRenderPipeline/Source/MovieRenderPipelineCore/Private/MoviePipelineTiming.cpp#L578-L601), [fractional timing](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/Engine/Plugins/MovieScene/MovieRenderPipeline/Source/MovieRenderPipelineCore/Private/MoviePipelineTiming.cpp#L669-L675) and [offline audio progression](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/Engine/Plugins/MovieScene/MovieRenderPipeline/Source/MovieRenderPipelineCore/Private/MoviePipelineAudioRendering.cpp#L196-L225). Its editor separates [scrub audition](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/Engine/Source/Runtime/MovieSceneTracks/Private/Systems/MovieSceneAudioSystem.cpp#L1007-L1047) from ordinary playback and uses [screen-space snap candidates](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/Engine/Source/Editor/Sequencer/Private/SequencerTimeSliderController.cpp#L3976-L4006).

Keep Meridian's index-based video and 48 kHz audio schedule. Additional shutter samples should affect the picture only. A one-second 29 fps output must contain 24 audio blocks of 1,655 samples and five of 1,656 per channel, totaling 48,000. Also test a cut inside the shutter interval and a clip commencing between video frames. In the existing 18-frame skinned animation fixture, 11,007 silhouette checks matched preview and decoded H.264 at the tested positions.

### 8. Keep the player smaller than the editor

Unreal has distinct [editor](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/Engine/Source/UnrealEditor.Target.cs#L11-L15) and [game](https://github.com/UnrealEngine/UnrealEngine/blob/7db6902dcb96f9b7ae805b2f3a5df2eb951d36af/Engine/Source/UnrealGame.Target.cs#L12-L16) targets. Godot [filters build modules](https://github.com/godotengine/godot/blob/6b1d9928daae3867beddb1110a99468b4b09cf34/SConstruct#L1132-L1144) and [traverses dependencies for selected exports](https://github.com/godotengine/godot/blob/6b1d9928daae3867beddb1110a99468b4b09cf34/editor/export/editor_export_platform.cpp#L674-L692). Unity documents [the risks of aggressive stripping](https://docs.unity.com/en-us/engine/6000.0/manual/programming-environment/script-compilation/managed-code-stripping/configure).

Measure the native editor, the CLI, a runtime-only host and a project's assets separately. Distinguish shared libraries already on Windows from files shipped with Meridian. A clean-machine export test must include dynamically selected animation, audio and textures. If a file is missing, the packager should identify which asset referenced it before producing a bundle.

## Timing evidence from Meridian

Two intermediate Windows x64 editor builds were compared using the same 4,608-byte CLI launcher and [material calibration scene](checks/materials.meridian). The command rendered 320 × 180 at time zero into a fresh PNG. Each sample starts a process and includes setup, scene input, rendering, PNG encoding and exit. Each device path used a preliminary pair and eight measured pairs in alternating order. The host was shared. These are whole-command observations, with no isolated shader-only timing or frame-rate claim.

| Path | Prior median | Precompiled scene shaders | Reduction | Faster pairs |
| --- | ---: | ---: | ---: | ---: |
| Default device | 1,925.6 ms | 1,059.5 ms | 44.98% | 8 of 8 |
| Forced software device (WARP) | 1,462.0 ms | 510.0 ms | 65.12% | 8 of 8 |

The PNG hashes matched within each device path for every pair. The preliminary pair favored the older build on both paths. A speedup for a completely cold first run remains unproven. The editor changed from 1,822,720 to 1,847,808 bytes, a 24.5 KiB increase. Small unrelated editor changes were present between builds. The original seven shader blobs totaled 40,772 bytes. Later lighting revisions change those totals. The UI backend still compiled its own shader pair in these measurements.

| Build | Editor SHA-256 |
| --- | --- |
| Prior | `083339d7bb9c9bb00807eaf3a9ea72edc4e5231bc7bb48e71f5329b9c2c4e78d` |
| Precompiled | `ac6ceda9b0e8ae8ce53b18f42eb749de8733fd4b07ecdfb5cc94456f45feb525` |

Performance parity with any of the three engines has not been established. A useful comparison needs the same resolution, camera paths, content, quality requirements, hardware, and separate measurements of startup, memory, frame time and image error.
