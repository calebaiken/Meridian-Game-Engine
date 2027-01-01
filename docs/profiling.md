# Measure a viewport draw

Use the [Performance pane](workbench.md#inspecting-viewport-performance) to investigate a costly edit. Use the [profile command](automation.md#profile-an-offscreen-sequence) to repeat a specific camera move. Both read the same renderer counters. They cover the viewport portion of the work. A displayed frame also depends on simulation, editing tools, composition, presentation and the display.

## Repeat a measurement

For example, run this from the repository root with the portable command line on your path.

```text
meridian-cli profile docs/checks/studio.meridian --time 0 --width 1280 --height 720 --frames 24 --fps 24 --warmup 3
```

1. Record the revision, adapter, backend, dimensions, view, scene and command. Use `--warp` to measure the software renderer separately.
2. Separate the cost of the first draw from a warmed run. Warmup draws repeat the start time. The measured sequence advances by `1 / fps` seconds per draw without waiting for a display.
3. Compare the median and 95th percentile across repeated, alternating runs on the same machine. Check how many GPU intervals were usable. A timing distribution based on only the first few draws can miss a spike late in a shot.
4. Start with an expensive serial. Compare preparation time with draw count, geometry, uploads, poses and target storage. Recheck at a lower resolution without changing the path or frame count. A reduction primarily on the GPU points toward work that scales with pixels.

Use a separate export trial to measure motion blur, depth of field or encoding. Profiling uses the sharp viewport path. The CLI allocates one query set per measured draw where supported, then reads the final image once outside all measured intervals. It never saves a frame or modifies the input scene.

## Read the timings

| Value | What the clock measures |
| --- | --- |
| CPU | Elapsed time from the start of a valid draw through renderer submission. This includes query polling, driver calls and stalls inside the draw. |
| Prepare | The first part of CPU time, through target and view setup, visibility, animation, batching and instance upload. |
| GPU | Time between device timestamps enclosing the draw. Queue gaps can enter this interval. CPU and GPU execution can overlap. |

Do not add these columns. Prepare is already part of CPU time. None of these clocks alone gives an end-to-end frame rate.

| GPU state | Interpretation |
| --- | --- |
| `ready` | The timestamps have arrived and their clock is valid. Use `gpuMs`. |
| `pending` | A later poll may fill in this serial. |
| `busy` | All reserved query sets were in use. This draw has no interval. |
| `disjoint` | The clock was discontinuous, its frequency was zero or the timestamps reversed. |
| `unavailable` | No complete query set could be allocated or a query failed. |

The pane leaves gaps in the GPU trace. The CLI emits `null` for missing readings. Only ready values enter the GPU mean and distribution. The footer always follows the live viewport. Pinning holds one serial in the pane, including the dimensions and counters recorded with it. A late GPU result can still fill that row.

## Native integration

On the immediate context thread, after `Renderer::init`, start one session and inspect its history.

```cpp
renderer.setProfiling(true);
renderer.draw(scene, 1280, 720, false);
for (const meridian::FrameTiming& frame : renderer.profile()) {
    // Copy any values needed beyond this inspection.
    if (frame.gpu == meridian::GpuTiming::Ready) {
        // frame.gpuMs is valid for frame.serial.
    }
}
renderer.setProfiling(false);
```

The default is off. Starting a session reserves up to 16 GPU intervals. Pass a second argument from 1 through 240 to choose a different queue depth at startup. Repeating the current enable state is a no-op. Disable and re-enable to change the queue depth or discard the history. Disabling releases query sets and frame storage.

Each successful ordinary `draw` gets a serial starting at 1. Failed draws, stills and multi-view exposures add no rows. `profile()` polls available results and returns a borrowed read-only span of the newest 240 rows in chronological order. Treat the next renderer mutation, including another poll, as the end of the borrow. A mirrored ring keeps the span contiguous after wrapping. A late interval is discarded if its serial has already rolled out.

The [collector](../engine/d3d11/profile.cpp) records a pair of [D3D11 timestamps](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/ne-d3d11-d3d11_query) inside a [frequency and validity interval](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/ns-d3d11-d3d11_query_data_timestamp_disjoint). It polls with [DONOTFLUSH](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/ne-d3d11-d3d11_async_getdata_flag) and stops on the first unfinished interval. It never waits for the GPU to make a missing sample appear. An application that does not present or otherwise submit its buffered work can retain pending results.

## Reproduce the checks

Run `ctest --test-dir build -C Release -R "profiler|profile-editor|profile-cli" --output-on-failure`. The [renderer test](../tests/qa-profiler.cpp) checks the timing history and image preservation. The [native editor test](../tests/qa-profile-editor.cpp) exercises pinning, resizing and idle behavior on Windows. For a packaged build, run `python tests/profile-cli.py path/to/meridian-cli` and repeat with `--hardware` on a machine with a supported GPU.
