# Meridian Game Engine

A compact C++20 game engine and scene editor for Windows x64 and [Linux x86-64](docs/linux.md). The editor opens on an empty grid. The engine library, editor and automation executable share the same C++20 scene and physics code. This is an early development build.

## Launch

[Version 0.15.0](docs/release-0.15.0.md) adds [live style comparison](docs/workbench.md#comparing-visual-styles), [Cinematic contact shading](docs/lighting.md#cinematic-contact-shading) and [sphere casts](docs/cast.md). The Windows x64 package is 4,062,651 bytes installed. The latest tested Ubuntu 24.04 x86-64 build is [0.14.0](docs/release-0.14.0.md). See the [Linux setup and build instructions](docs/linux.md).

Run the [build and test](#build-and-test) command once on a new checkout, then open `bin/Meridian.exe`. For a portable copy, take the contents of `bin` including licenses. Keep `MeridianPlayer.exe` beside the editor for portable project export. Use `meridian-cli.exe` to control the engine from another program. No installer, account, network service, browser, Node.js or separate engine runtime is needed. Windows supplies Direct3D 11, imaging and Media Foundation codecs. Editor preferences use the Crimson Archive dark palette and local Segoe UI and Georgia fonts.

Keep each scene alongside its assets in a project folder. Save with **Ctrl + S**. The UTF-8 `.meridian` scene is JSON. It references images, models and audio by path instead of embedding copies. Move the whole project folder to keep relative links intact. A file on another drive retains its absolute path. Save before switching projects. There is no automatic backup or cloud service in the editor.

### Author a scene

1. Choose **File > New scene** to set the name, dimension and style. Use the camera menu next to the maximize button for [Perspective, Isometric or Top-down](docs/cameras.md). Changing dimensions keeps entities and keys. It resets the free camera and retains named views for compatible dimensions.
2. Add a primitive or use **Import asset**. You can also drop files into the window. Use self-contained `.glb` files with triangle meshes and embedded textures. [Skeletal, node and morph animation](docs/rigging.md) and [material color tracks](docs/color-animation.md) share the native preview and export path. For sprite cards use PNG with transparency, JPEG or BMP. Choose **New clip** in the sprite inspector to [animate cells from a sheet](docs/sprites.md), adjust frame durations and preview playback. In 2D, **Layer order** moves one or more sprites through the hierarchy. Locked rows stay in place.
3. Select an object by clicking it or its hierarchy entry. Select additional objects with Ctrl or Shift. The [workbench guide](docs/workbench.md) covers group transforms, visibility, locking, search and the command palette. The inspector controls the transform, surface and body. Drag numeric fields, or Ctrl + click a number to type. XYZ triples use metres for positions and full dimensions, degrees for rotation and seconds for time. Sphere and cylinder segments range from 6 to 128. Imported meshes retain their supplied topology.
4. Select **Scene camera** to edit the lens, background, render scale and sun. In **Physics**, adjust the world and the selected body's collider. **Simulate** advances a disposable copy. Stop to return to the authored state.
5. Use **File > Portable project…** to [run a scene outside the editor](docs/player.md). Choose **Simulation** for fixed-step physics or **Sequence** for recorded camera and object tracks. Open the player in the new folder. Keep its scene, settings, media and license files together.

| Action | Controls |
| --- | --- |
| Orbit, pan, zoom | Right drag, middle drag, wheel. Both drag buttons pan in 2D, Isometric and Top-down. |
| Select, move, rotate, scale | Q / W / E / R, then left drag the object. W also exposes axis handles. |
| Change height in 3D | Hold Shift while moving, or drag the Y handle when visible |
| Frame, grid, maximize | F / G / F11 |
| Duplicate, remove, undo, redo | Ctrl + D / Delete / Ctrl + Z / Ctrl + Y |
| Simulate, pause, step | F5 / F6 / F7 while paused. Unbound Space also pauses. |
| Save as, open, import | Ctrl + Shift + S / Ctrl + O / Ctrl + I |
| In-app help | F1 |

## Dimensions and image quality

[Version 0.11.0](docs/release-0.11.0.md) adds [automatic curve detail](docs/curve-detail.md). Select a sphere or cylinder and choose **Surface → Detail → Automatic**. Set a screen-space tolerance in pixels. The editor shows the chosen segment count and flags cases where 128 segments cannot meet the bound. Switch back to **Fixed** to recover the original count.

[Version 0.10.0](docs/release-0.10.0.md) added [GLB base color animation](docs/color-animation.md). The inspector shows the number of color tracks on the selected clip and explains how to restore them when a shared material takes precedence. Color-only clips reuse the existing GPU mesh.

[Version 0.9.0](docs/release-0.9.0.md) added [box face editing](docs/modeling.md). Choose a local face in the inspector or pick one in the 3D viewport, preview the shape and apply it as a single undoable edit. Primitive physics colliders keep their original dimensions.

[Version 0.8.0](docs/release-0.8.0.md) added [individual pivots](docs/workbench.md), [GLB inspection](docs/rigging.md#inspect-a-glb-before-linking-it) and shared keyframe searches. [Version 0.7.0](docs/release-0.7.0.md) added [motion blur](docs/shutter.md) for recorded stills and movies. All [camera views introduced in 0.6](docs/release-0.6.0.md) work in the editor, player and export tools. Switch cameras without changing the scene dimension, art style, resolution or physics. Open **File > Input actions…** for [input bindings](docs/actions.md), [body responses](docs/responses.md) and [scripted replay](docs/input-trace.md).

| Dimension | Camera | Physics |
| --- | --- | --- |
| 2D | Orthographic, XY grid, unlit color | XY boxes and disks |
| 2.5D | Perspective or Isometric, XY grid | XY motion, visual depth preserved |
| 3D | Perspective, Isometric or Top-down, XZ grid | XYZ boxes and spheres |

The default view looks toward positive Z with Y up. Camera motion and object animation are independent of physics. In the two planar modes, collision ignores the depth offset between layers.

| Style | Technique |
| --- | --- |
| Pixel 16-bit | At scale 1, at most 180 internal rows, point sampling and 16 levels per RGB channel |
| Pixel 32-bit | At scale 1, at most 360 internal rows and 64 levels per RGB channel |
| High res | Smooth filtering and direct lighting in perspective views |
| Cartoon | Banded lighting in perspective and an outline at object boundaries |
| Realistic | GGX material shading, approximate environment reflections, tone mapping and a 2048² directional shadow map |
| Cinematic | Realistic shading with 1.5× linear supersampling, a 3072² shadow map and depth-based contact shading in perspective |

The pixel names describe art presets. Source art still determines the silhouette, palette and texture detail. Changing the preset does not remake a sprite or retopologize a model. The flat projection deliberately bypasses 3D lighting. Its Realistic and High res settings can look identical.

[Lighting and materials](docs/lighting.md) covers shared surface maps, point lights, spotlights, Radiance HDR skies, fog and bloom. The [lighting calibration](docs/checks/lighting.meridian) and [neutral studio](docs/checks/studio.meridian) are self-contained optical tests.

**Scale** multiplies internal width and height from 0.25 to 2. The footer reports actual internal resolution, main-pass draws and triangles. The [96 MiB budget](docs/shading.md) for internal color, depth and object IDs allows up to 12,582,912 pixels in 2D with sprites and primitives and 8,388,608 with imported models, 2.5D or 3D. Retro palettes use higher color precision and fit 8,388,608 and 6,291,456 pixels respectively. Output resolution, textures, the shadow map, GPU driver and export staging use additional memory. For fast interaction try High res with scale 0.75, then inspect demanding shots using Cinematic. Frustum checks run separately for the camera and for shadow casters. The editor waits for events when idle.

## Cinematics and sound

For [depth of field](docs/lens.md), choose **Scene camera → Lens** in perspective. Increase **Aperture** from zero and use **Focus on target** or set the distance in meters. Press **K** at two different times to animate a change of focus. Open **Export frame** with **Ctrl+E** to see the effect. Editing, player playback and orthographic views stay sharp. Start with 8 lens samples and raise the count for smoother edges. A frame can combine up to 256 views across lens and motion samples.

Open **Cinematic**. Choose **Scene camera** in the hierarchy for framing, or select an object and edit the transform fields. Scrub to a time and press **K** to store a pose. Set another time and pose, then press K again. **Shift + K** stores an incoming cut. The selected track appears as diamonds above the audio lane. A pose preview lasts until you scrub or change selection. Store the key first. Scrubbing does not overwrite the base transform.

Use **Audio** to add a local WAV, MP3, FLAC or M4A export at the playhead. WAV is preferable for precise timing. For voice work, export an audio file from ElevenLabs or Audacity first. The editor reads audio files, not Audacity project databases. Clips can overlap. Select a clip to set start, trim, duration and linear gain. **Space** previews. **Export movie** renders the authored tracks at fixed timestamps to H.264 MP4 with AAC if audio is present. Output options run from 480p through 2160p at 24, 30 or 60 fps, subject to the installed encoder. Export excludes the editor grid, selection and transient physics simulation. There is no direct voice service connection.

For motion blur, select **Export > Movie (MP4)** or choose **Recorded sequence** in the PNG export dialog. Enable **Motion blur**. Start at 8 samples and 180° for a 1/48 s exposure at 24 fps. Check a still before rendering a long sequence. Shorten the angle if fast highlights leave distinct streaks. Increase the sample count for smoother motion at greater render cost. [Exposure sampling](docs/exposure.md) shares the 96 MiB internal render budget with color, depth and IDs, which can reduce internal resolution. The default export remains sharp. Choose **Current pose** to include unkeyed edits in a still.

## C++ and agent workflows

- [Input actions](docs/actions.md) connects keyboard and controller buttons to dynamic bodies. The [runtime](docs/runtime.md) supplies callbacks, button edges and contact events. A host can inject [recorded input](docs/input-trace.md) one fixed tick at a time.
- [Physics](docs/native-physics.md) covers the solver, units and tuning limits. [Local fields](docs/fields.md) cover attractive and repulsive sources, directional acceleration, vortex flow, masks and delayed activation in every dimension. See [numerical checks](docs/qa-fields.md) for the precision and limitations of those effects.
- [Automation](docs/automation.md) documents JSON scene creation, inspection, validation, edit operations and deterministic tick counts. Start with `bin\meridian-cli.exe schema`. The CLI has no credential requirement or embedded language model.
- [Animation](docs/animation.md) and [native media](docs/native-media.md) describe interpolation, audio and frame timing.
- [Release history](docs/verification.md) records the 0.1 and 0.2 builds. The [engine study](docs/engine-review.md) documents the scope of the Unreal, Godot and Unity review. The [Blender study](docs/blender.md) covers modeling, animation and tests with real GLB exports. The [editor](docs/qa-workbench.md), [physics](docs/qa-dynamics.md) and [animation](docs/qa-rigging.md) reviews describe subsequent regression tests.

### Build and test

Use a recent Visual Studio installation with Desktop development with C++, a Windows SDK and CMake. This build was developed with VS 2026 Community and CMake 4.3.1. From the repository root in PowerShell, run `.\build.ps1`. That compiles Release, runs CTest and installs the portable files into `bin`. For a versioned, hash-checked ZIP run `./tools/portable.ps1` after the successful build. The packager leaves existing archives and staging folders untouched. No source download occurs. The generated build directory and test programs are separate from the portable app.

For a native application, link the CMake target `meridian`. It owns scene serialization, runtime, physics, model and image decoding, D3D11 rendering and sound. The editor links `editor_core`, which additionally brings in the Windows and Dear ImGui interface. A host can initialize `Renderer` with its own D3D11 device and immediate context, call `draw` after advancing `Runtime`, and composite `view()`. GPU readback through `pixels()` is intended for export and testing.

Third-party source is vendored for reproducible offline builds. [Dear ImGui v1.92.5](https://github.com/ocornut/imgui/tree/v1.92.5), [cgltf v1.15](https://github.com/jkuhlmann/cgltf/tree/v1.15) with [local parser changes](docs/color-animation.md#what-changes-at-runtime) and [nlohmann JSON v3.12.0](https://github.com/nlohmann/json/tree/v3.12.0) have licenses in `vendor` and in the portable folder.

## Scope

The editor, command line and reusable runtime are under active development. This source checkpoint adds GPU instancing, group editing, animated meshes, texture transforms, tangent-space normals, metal and roughness maps, occlusion, emission, transparent surfaces, and frame and movie export. Missing required GLB extensions report errors. Models with compressed geometry need a readable uncompressed fallback.

[Version 0.4.0](docs/release-0.4.0.md) adds a standalone Windows player, [project export](docs/package.md) and [shared playback clocks](docs/playback.md). [Version 0.3.0](docs/release-0.3.0.md) introduced sprite animation and layer ordering. [Version 0.2.1](docs/release-0.2.1.md) added local force fields, field guides and per-tick diagnostics. The previous 0.2 release added shared materials, local lights with independent shadow culling, HDR environment filtering, camera fog, optional linear bloom, collision filtering, sensors and angular sweeps.

[Release checks](docs/verification.md) distinguish measured features from pending acceptance. The project contains engineering fixtures and opens with a blank scene. Production asset streaming, virtualized geometry, dynamic global illumination and offline path tracing remain open work. Cinematic image quality depends on the source assets, camera and lighting. No parity with UE5 has been demonstrated.
