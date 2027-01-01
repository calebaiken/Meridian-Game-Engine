# Comparing physics ticks across revisions

The [physics trace](../tests/physics-trace.cpp) records the public solver state after each fixed tick. It preserves the order of entities and contacts, every stored float bit and the sign of zero. Run it without arguments for checks and a summary on standard error. Only `--binary` writes to standard output. It refuses a terminal and accepts no file path.

## Reproduce the comparison

Use the same fixture, C++20 compiler, standard library, architecture and Release settings in two separate builds. Compile each executable with its **own revision's headers and engine library**. In the Windows comparison, `sizeof(Physics)` changed from 144 to 168 bytes while `sizeof(Entity)` stayed at 344.

Configure both trees with `BUILD_TESTING=ON`. For a revision predating this target, use a disposable source copy. Place the same fixture at `tests/physics-trace.cpp` and register it alongside the other tests with `add_executable(physics-trace EXCLUDE_FROM_ALL tests/physics-trace.cpp)` and `target_link_libraries(physics-trace PRIVATE meridian)`.

```sh
cmake --build build-reference --config Release --target physics-trace
cmake --build build-candidate --config Release --target physics-trace
```

Save the following as a new scratch file named `compare-traces.py`. It reads binary pipes directly, checks every byte and both exit codes, and keeps only one tick in memory. No trace files or shell redirection are needed.

```python
import hashlib, struct, subprocess, sys

def start(path):
    return subprocess.Popen([path, "--binary"], stdout=subprocess.PIPE, stderr=subprocess.PIPE)

digest = hashlib.sha256()
offset = 0
with start(sys.argv[1]) as a, start(sys.argv[2]) as b:
    def compare(size):
        global offset
        x, y = a.stdout.read(size), b.stdout.read(size)
        if x != y or len(x) != size:
            i = next((i for i, pair in enumerate(zip(x, y)) if pair[0] != pair[1]),
                     min(len(x), len(y)))
            raise SystemExit(f"Mismatch or short read at byte {offset + i}")
        digest.update(x)
        offset += size
        return x

    for _ in range(3888):
        entities, contacts = struct.unpack_from("<II", compare(84), 24)
        compare(64 * entities + 48 * contacts)
    if a.stdout.read(1) or b.stdout.read(1):
        raise SystemExit("Unexpected trailing bytes")
    for process in (a, b):
        sys.stderr.buffer.write(process.stderr.read())
    if (a.wait(), b.wait()) != (0, 0):
        raise SystemExit("Trace process failed")
print(offset, digest.hexdigest())
```

For a Visual Studio build, run the command below. With single-configuration Linux Release builds, use `python3` and the two `out/physics-trace` paths.

```sh
python -I -S -B compare-traces.py build-reference/out/Release/physics-trace.exe build-candidate/out/Release/physics-trace.exe
```

## Reading a tick

Each record starts immediately after the preceding one. All words are little-endian unsigned 32-bit integers unless specified. Vectors store three binary32 components in XYZ order. There is no padding, file header or trailer.

| Section | Bytes | Fields in order |
|---|---:|---|
| Tick header | 84 | Seed, active count, initial mode, iteration budget, zero-based tick, dimension, entity count, contact count, time in seconds (binary64, low word first), substeps, sweep events, angular sweeps, substep limit, sweep limit, spin limit, angular sweep limit, field bodies, contributions, limited contributions, aggregate limits |
| Each entity | 64 | ID, position, size, rotation, velocity, angular velocity, including inactive entities in scene order |
| Each contact | 48 | Lower ID, higher ID, normal, depth (binary32), point, point count, normal impulse (binary32), sensor flag. ID pairs strictly increase within the tick. |

## Recorded comparison and limits

The 0.13 reference and 0.14 candidate on Windows x64, MSVC 19.52.37029.0 Release, produced **44,877,744 identical bytes**. Both streams had SHA-256 `484a7d8410f7e43a109008511888b6ad2ab4515b98566d0dc4f25da38b0aae17`. Readback covered 3,888 ticks, 522,936 entity rows and 230,901 contacts, including 136,274 sensor pairs. The 9,691,248 float components included 995,111 negative zeros.

Two seeds cover three dimensions and six populations of active bodies (1, 63, 64, 65, 66 and 128). Scenes include 0, 13 or 197 inactive entities. The iteration budgets are 1, 7 and 32. Modes 0 through 5 begin with locked solids, rotation, static bodies, sensors, kinematic motion or continuous collision detection. Across six ticks at 64 Hz, the fixture shuffles and reverses entity order, changes body and sensor roles for active IDs with `id % 7 == 3`, and adds then clears fields.

This checks agreement on those short trajectories. Both solvers could share a defect. Use the [storage and load checks](../tests/qa-physics-storage.cpp) for separate physical assertions. Standard-library shuffle and floating-point behavior can vary across hosts, so compare revisions on each host separately. The Windows digest is a historical result.
