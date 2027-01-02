# Meridian command line

Linux uses `./meridian-cli` beside `./Meridian`. The [Linux build](linux.md) uses the same scene files, commands and JSON output. On Linux, use UTF-8 names and forward slashes. Rendering requires a Vulkan driver and a display or Xvfb. `--warp` requests Mesa Lavapipe. The render report identifies the adapter, graphics backend and software flag.

`bin\meridian-cli.exe` launches the adjacent `Meridian.exe` in headless mode with inherited console streams. Keep both files together. The command line uses the editor's native scene parser, validation and physics. It runs locally without a display, network service, language runtime or AI account. A script or agent can call it as a subprocess and parse its output.

| Command | Output |
| --- | --- |
| `schema` | Command syntax, enum choices, required fields and defaults |
| `new [2D\|2.5D\|3D] [--view VIEW]` | Empty version 1 scene with the selected camera. Defaults to 3D. |
| `validate FILE` | Validation status and counts |
| `inspect FILE` | Counts and the fully populated scene under `scene` |
| `inspect-model FILE.glb [--clip INDEX [--time SECONDS]]` | Imported geometry, textures, storage, warnings and animation clips, with optional sampled bounds and linear RGBA factors |
| `patch FILE EDITS` | Validated scene with a JSON edit document applied |
| `step FILE TICKS [--input TRACE.json]` | Scene after exactly that many fixed physics ticks with optional action replay |
| `cast FILE --origin X Y Z --direction X Y Z --distance M [--radius R]` | [First collision along a ray, disk or sphere path](cast.md), including the contact point, travel distance and outward normal |
| `package FILE --out NEW_FOLDER [--mode simulation\|sequence]` | Portable scene, native player and referenced media |
| `profile FILE [--frames N] [--warmup N] [--fps RATE] [--time SECONDS]` | [Offscreen per-frame timings and renderer statistics](#profile-an-offscreen-sequence) |
| `render FILE --out IMAGE.png [--view VIEW] [--lens-samples N]` | PNG frame and JSON renderer statistics |
| `movie FILE --out MOVIE.mp4 [--view VIEW] [--lens-samples N]` | H.264 cinematic, with AAC when the scene has audio |
| `mix FILE --out SOUND.wav` | [Stereo PCM16 soundtrack](native-media.md#export-a-wav-master) at 48 kHz with no video or audio device |

Use [`inspect-model`](rigging.md#inspect-a-glb-before-linking-it) directly on a local GLB before linking it. A successful import may use fallbacks. Read `unsupportedExtensions`, `unlistedExtensions` and `skippedChannels`, then check each clip’s `channels`, `colorChannels` and `skippedChannels`. For a sampled clip, [`pose.baseColors`](color-animation.md#check-a-file-before-import) pairs each affected mesh index with its linear RGBA factor. Required features that cannot be loaded fail the command. The zero-based clip must exist. Time defaults to zero and accepts 0 through 86,400 seconds with a clip. Sampling holds at the last key. The file remains unchanged.

Use [`schema.boxTaper`](modeling.md#scene-data-and-automation) to list the six local faces and scale limits. The optional entity property `taper` defaults to `{"face":"positiveY","scale":1}`. A nondefault taper is valid only on a box. The mesh and the physics collider are independent. `inspect` puts the expanded scene under `scene`. A successful `patch` without `--out` prints the new scene directly.

Read `schema.views` for the exact [camera view](cameras.md) names. `free` works in every dimension, `isometric` works in 2.5D and 3D, and `topDown` works in 3D. Omit the option to use the authored shot. Export overrides apply to the entire track in memory and preserve the timing of cuts. For a permanent change, patch `/camera/view` and any relevant `/keys/N/camera/view` properties, validate and save a new scene.

Use `--width W --height H` for `render` or `movie`. The default is 1280 × 720. Use `--time SECONDS` for a frame or `--fps RATE` for a movie. Movie rate defaults to 24. Pass `--warp` to request software rendering with Microsoft WARP on Windows or Mesa Lavapipe on Linux. File exports require a new destination. Use even dimensions for H.264. Both visual exports apply camera and object keys, GLB animation and the scene style. They exclude editor overlays and physics simulation.

`mix` accepts a scene with at least one audio clip and a new local WAV path. Its JSON reports `output`, `bytes`, `sampleRate`, `channels`, `audioClips` and `audioFrames`. One audio frame is a left/right sample pair. The WAV ends at the nearest pair to the scene duration. The `movie` report also includes `audioFrames`. It counts mixed pairs submitted before AAC compression, including silence to complete a partial video frame. A video-only movie reports zero. The count excludes encoder priming and codec padding.

For [motion blur](shutter.md), read `schema.shutter`. Both export commands accept an integer `--samples` from 1 to 32 and a finite `--shutter` from 0 to 360 degrees. The defaults are 1 and 180°. A still accepts `--fps` only with at least one of these options. Choose the same rate and shutter for a PNG and its movie, using frame index divided by fps for the still time. An angle of zero or one time sample holds the scene at the nominal time. Lens blur can still apply. Changing projection or inserting a camera or enabled object cut limits the entire exposure to the current shot.

## Profile an offscreen sequence

To compare a shot before and after an edit, keep the adapter, dimensions, start time, frame spacing and warmup identical. This example measures two seconds of a shot at 24 samples per second using software rendering.

```text
meridian-cli profile shot.meridian --width 1280 --height 720 --time 0 --fps 24 --frames 48 --warmup 3 --warp
```

Without `--warp`, profiling requires a hardware adapter. With it, profiling requires WARP on Windows or Lavapipe on Linux. An unknown or mismatched adapter fails the command. Confirm `backend`, `adapter` and `software` in the report before comparing results.

| Option | Default | Meaning |
| --- | --- | --- |
| `--time` | 0 | Start time in seconds. The final sample must fit within the scene duration. |
| `--fps` | 24 | Integer from 1 to 240. Sets timeline spacing without sleeping or pacing the renderer. |
| `--frames` | 1 | Measured draws, from 1 to 240 |
| `--warmup` | 0 | Unmeasured draws at the start time, from 0 to 240 |
| `--width`, `--height` | 1280 × 720 | Each dimension from 1 to 8192, at most 16,777,216 pixels |
| `--view` | Authored cameras | Override every camera key in memory using a supported view |

Each draw samples the camera, transform keys, models and sprites at `time + i / fps` for zero-based frame index `i`. Every view is sharp, even if the scene specifies an aperture. Profiling excludes physics, editor overlays, presentation and encoding. It writes one compact JSON object to stdout and creates no export files. It rejects `--out`, `--samples`, `--lens-samples` and `--shutter`.

Read `schema.profile` for scheduling limits. The report echoes the schedule, with top-level `view` set to the requested override or `null`. Each `timings` row gives its one-based `serial`, sampled `time`, effective `view` and these measurements.

| Field | Interpretation |
| --- | --- |
| `cpuMs` | Elapsed milliseconds inside the draw, including command submission and driver stalls. Scene loading and timeline sampling in the CLI are outside this interval. |
| `prepareMs` | Portion of `cpuMs` spent preparing the view, culling, posing, batching and uploading resources |
| `gpuMs` | Device timestamp interval in milliseconds. It can include queue gaps and overlap CPU work. Only `gpuState` equal to `ready` yields a number. |
| `stats` | [Frame counters](#rendering-reports-and-simulation-limits) plus `instances`, `shadowInstances` and retained pose workspace size in `poseScratchBytes` |

One untimed pixel readback follows the final draw. The report counts `ready`, `pending`, `busy`, `disjoint` and `unavailable` intervals separately under `gpuStates`. A missing GPU interval stays `null`. Check the ready count when interpreting GPU results.

For each timing field, `summary` reports `count`, `min`, `median`, `p95` and `max` over valid observations. Even-sized medians average the two middle values. The 95th percentile uses sorted one-based rank `ceil(0.95 × count)`. Empty groups have count zero and four null statistics. A single frame can expose a load spike. Use a longer warmed run for a steady-state comparison.

## Camera focus and lens samples

Set these numeric fields in `camera` or in each `keys[N].camera`. A camera track replaces the base camera, including before its first key. Omitted key properties use the camera defaults. A saved version 1 scene may omit either default. Read `schema.sceneDefaults.camera` or use `inspect` for the expanded values.

| Field | Range | Default | Meaning |
| --- | --- | --- | --- |
| `apertureMm` | 0–250 | 0 | Entrance pupil diameter in millimetres. Zero gives a sharp view. |
| `focusMeters` | 0.05–3500 | 5 | Distance along the camera's forward axis to the plane of focus, in metres. |

For example, save the following merge patch as `focus.json` for an unkeyed perspective shot.

```json
{"camera":{"apertureMm":50,"focusMeters":3.5}}
```

```sh
meridian-cli patch scene.meridian focus.json --out focused.meridian
meridian-cli render focused.meridian --time 0.5 --samples 4 --fps 24 --lens-samples 8 --out frame.png
meridian-cli movie focused.meridian --samples 4 --fps 24 --lens-samples 8 --out shot.mp4
```

On a keyed track, edit `/keys/N/camera/apertureMm` or `/keys/N/camera/focusMeters`. The camera interpolates these quantities in their authored units between compatible keys. A positive diameter activates lens sampling in perspective views. Orthographic views retain the settings and draw once per time sample.

`--lens-samples` controls the number of pupil positions at each active time. It accepts integers from 2 through 64 and defaults to 8. To turn off lens blur, set the diameter to zero. The `lens` object returned by `schema` describes the limits.

```json
{
  "minApertureMm": 0, "maxApertureMm": 250, "defaultApertureMm": 0,
  "minFocusMeters": 0.05, "maxFocusMeters": 3500, "defaultFocusMeters": 5,
  "minSamples": 2, "maxSamples": 64, "defaultSamples": 8,
  "maxExposureViews": 256
}
```

The export checks the whole camera track after applying `--view`. If any perspective camera on the track has a positive aperture, the requested time count multiplied by the lens count must fit within 256 views per output image. A zero shutter angle counts as one time. A fully sharp or orthographic track needs only one view per time. For example, 4 times and 64 pupil positions fit exactly. Five times and 64 positions exceed the active limit, even for a still taken in a sharp part of that track.

## Scene output and replay

Scene files omit properties of entities, force fields and transform keys whose values equal the version 1 defaults. `inspect` and `patch` use an expanded document, so a JSON Patch `replace` operation can target a default even when the field is absent on disk. A file save has the same 128 MiB cap as a load. Publication occurs only after validation and a complete temporary write.

For [action replay](input-trace.md), read the `input` object in `schema`. Use `inspect` to choose an existing name under `scene.actions`. For an action named `Slide right`, this trace holds it for ticks 0 through 11 and releases it at tick 12.

```json
[
  {"tick": 0, "action": "Slide right", "down": true},
  {"tick": 12, "action": "Slide right", "down": false}
]
```

Run `meridian-cli step FILE 13 --input changes.json --out AFTER.meridian` to inspect the result. The input is unchanged. The saved scene stores the new pose and velocity. Held buttons and clock state end with the process. Validate, inspect and scene save reports include `actionCount` and `responseCount`. A saved step reports `inputEvents`. To check the matching image, run `MeridianPlayer.exe FILE --ticks 13 --input changes.json --snapshot NEW.png --warp`. Use the original scene for both commands.

Use local drive paths. The Windows entry point accepts Unicode arguments. Inputs are UTF-8 JSON files. Successful commands write one JSON document to stdout and exit with code 0. Failures write JSON with `ok: false` and an `error` string to stderr and exit with code 1.

The `playback` section of `schema` lists modes, initial position options and the [standalone player](player.md). To check another tool's scene edits, write a new file with `patch`, inspect it and use `package` with a fresh folder name. The default mode is `simulation`. Use `--mode sequence` for a recorded camera move. A successful package returns `ok`, absolute `output`, `mode`, total `bytes`, unique `assets`, their combined `assetBytes` and the original number of `references`. The player and notices must be present beside the editor. The [dependency rules](package.md) cover hidden objects and unused materials.

To inspect a simulated pose visually, run `MeridianPlayer.exe FILE --mode simulation --ticks N --snapshot NEW.png`. This keeps the physics result, including on a keyed object. The CLI's `render` command evaluates recorded tracks and can replace the pose of a keyed object in a file saved by `step`. A simulated tick count and a sequence time answer different questions.

`new`, `patch` and `step` emit a complete loadable scene on stdout. Append `--out PATH` to write the scene and receive a short report instead. The destination must be a new file in an existing folder. Existing files are never replaced. Save reports include `output`, `entityCount`, `fieldCount`, `cameraKeys` and `audioClips`. A saved physics run also reports ticks, seconds and unique contacts from the last tick.

## PowerShell workflow

Run these commands once from the repository root. Use fresh output names on subsequent runs.

```powershell
$cli = '.\bin\meridian-cli.exe'
& $cli schema
& $cli new 2.5D --out blank.meridian.json
& $cli validate blank.meridian.json
$info = & $cli inspect blank.meridian.json | ConvertFrom-Json
$info.scene.physics

'{"style":"pixel32","physics":{"gravity":[0,-12,0],"hz":120}}' |
    Set-Content -LiteralPath tune.json -Encoding utf8
& $cli patch blank.meridian.json tune.json --out tuned.meridian.json
& $cli step tuned.meridian.json 120 --out state.meridian.json
```

The initial scene has no bodies, so the final step verifies the file workflow. For a scene with moving bodies, `step` changes positions and velocities. The supported range is 0 to 1,000,000 ticks. Simulation time is ticks divided by `physics.hz`. Camera animation, audio and rendering do not advance.

## Editing contract

First inspect the file. Edits target the canonical scene under `scene`, with omitted fields populated. Edit paths start at the root of that scene. Fields, IDs, enum values, transform ranges and key ordering must satisfy the same validation as the editor.

An object uses JSON Merge Patch. Omitted fields stay unchanged. Arrays replace the entire array. A null removes a field and the parser restores its default if optional.

An array uses the `test`, `add`, `replace` and `remove` operations of JSON Patch. Test the entity ID before editing an array index to detect reordering. For example, the following edit requires an existing entity with ID 42 in the first slot.

```json
[
  {"op":"test","path":"/entities/0/id","value":42},
  {"op":"replace","path":"/entities/0/friction","value":0.35},
  {"op":"replace","path":"/entities/0/restitution","value":0.2}
]
```

To append an entity, use `add` at `/entities/-` with a complete or partial entity object including a new positive ID. Directions, colors and transforms are arrays of three components. Rotation is in degrees. Size is full extent in metres. See [native physics](native-physics.md) for collision shapes, units and limitations.

New relative asset references resolve from the input scene's directory. Inspection and stdout scene output use expanded paths. A file saved via `--out` rebases asset references to the destination where possible. Validation checks scene structure and path syntax. It does not decode media or guarantee that referenced files exist. Edit documents are data only. Commands do not evaluate scripts.

## Rendering reports and simulation limits

For a generated sphere or cylinder, set `detailPixels` to a value from 0.125 to 16 to enable [automatic detail](curve-detail.md). An omitted value or zero uses `segments` as before. A nonzero value on any other shape is rejected. `schema.curveDetail` lists the supported levels and limits.

In `lastFrame.curves`, `meshes` counts the automatic objects submitted to at least one active camera or shadow pass. `minSegments` and `maxSegments` are zero if the count is zero. `clipped` counts cases where a depth or eye-plane intersection prevents certification. `saturated` counts finite bounds that still exceed the target at 128 segments. Each object contributes at most once, with clipping taking precedence. These figures describe one frame sample. They do not sum across a movie or exposure.

The `render` and `movie` JSON reports include `adapter`, `software`, `elapsedSeconds`, output dimensions and byte count. The fields `samples`, `shutter` and `lensSamples` report the requested settings, including defaults.

| Field | What it counts |
| --- | --- |
| `frames` | Output images |
| `sampleFrames` | Actual time samples across every output image. A collapsed exposure can reduce this count. |
| `renderedViews` | Actual camera views drawn across all time samples and output images |
| `lastFrame.exposureSamples` | Time samples in the final output image |
| `lastFrame.lensSamples` | Largest number of pupil views at any one time in that image, or 1 if inactive |
| `lastFrame.exposureViews` | Sum of camera views at all sampled times in that image |
| `lastFrame.exposurePoses` | Unique animation pose evaluations summed across those times |
| `lastFrame.exposureAnimatedBytes` | Animated vertex bytes uploaded across those times |

For a fully active shot with four time samples and eight pupil positions, each image takes 32 camera views. When aperture changes, use the reported total. Multiplying the maximum by the time count can overestimate the work. See the [rendering reference](lighting.md) for memory and lighting counters.

When `step` writes a file, the report separates counts of affected ticks under `limits` from the final solver state under `lastTick`. Check `angularSweepTicks`, `sweepTicks`, `spinTicks` and `substepTicks` before assuming a complete sweep. The final contact list identifies non-impulsive `sensor` events. The [CLI evidence](evidence/cli.txt) includes both successful and intentionally invalid commands.

## Local field sources

`schema` exposes `fieldKinds`, `fieldDefaults`, `fieldStrengthUnits`, `maxFields` and `maxFieldAcceleration`. Assign each source a positive integer `id` unique in the `fields` array. `fieldCount` includes disabled sources. Empty arrays are omitted by the file writer and restored during inspection. The [field equations and example](fields.md) describe delayed activation, softening, masks and numerical limits.

`step FILE TICKS --out PATH` returns `fieldTotals` over every simulated tick and `lastTick.fields` for the most recent tick. `bodies` counts affected dynamic bodies once per tick. `contributions` counts source-body pairs. `limited` counts per-source acceleration clamps. `aggregateLimits` counts bodies that reached the combined acceleration cap. `fieldTotals.firstLimitTick` is the first one-based tick with either clamp, or null when neither occurred. These counters are separate from contact limits. The same body can contribute to these totals on multiple ticks.

A saved scene contains authored fields, positions and velocities. Each new invocation starts its field clock at zero. A sequence of short invocations can therefore yield a different result from a single long run if activation times or fronts are present. To carry time and contact history across frames, keep one C++ `Runtime` alive.

## Sprite sheets

`schema` reports `spriteClipDefaults`, `spriteFrameDefaults` and `spriteLimits`. `inspect` includes the scene's `spriteClips` list, each sprite's `spriteClip`, `flipX` and `flipY`, and the count `spriteClipCount`. See [sprite sheets](sprites.md) for the frame order, timing and validation limits. Assign a positive clip ID to a sprite. Use zero to detach the clip. References on hidden sprites still count. Keep `animation.clip` at -1 for sprites.

Use `render --time` to sample the same double-precision clock as movie export. The tick beginning at 0.29 seconds on a 100 Hz clip includes 0.29 and excludes 0.289999999. A `movie` frame at index `i` has nominal time `i / fps`. Motion blur can combine different cells within that frame. Per-sprite offsets and rates affect the selected cell independently of the object's transform. Missing media and image dimensions that do not fit the sheet grid can pass structural validation. A visible, loaded asset is required for a render to test those dimensions.
