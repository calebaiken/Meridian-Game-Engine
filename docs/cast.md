# Cast a ray or sphere from the command line

Use `meridian-cli cast` to find the first collider along a straight path. It reads the saved transforms in the input scene. It never advances physics, samples animation keys, opens a window or writes an output file. To query a simulated pose, pass a scene previously saved with `step --out`.

## Example

Save this as `probe.meridian`. The static box spans X from 4 to 6 metres.

```json
{
  "version": 1,
  "dimension": "3D",
  "entities": [
    {"id": 9, "body": "static", "collider": "box", "position": [5, 0, 0], "size": [2, 2, 2]}
  ]
}
```

```text
meridian-cli cast probe.meridian --origin 0 0 0 --direction 3 0 0 --distance 10 --radius 0.5
```

The probe travels 3.5 metres. Its center stops half a metre before the near face. The expected report is

```json
{
  "ok": true,
  "dimension": "3D",
  "units": "m",
  "query": {
    "origin": [0, 0, 0], "direction": [3, 0, 0], "distance": 10, "radius": 0.5,
    "category": 2147483647, "mask": 2147483647, "ignore": null, "only": "all"
  },
  "hit": {
    "id": 9, "distance": 3.5, "center": [3.5, 0, 0], "point": [4, 0, 0],
    "normal": [-1, 0, 0], "sensor": false, "initialOverlap": false
  }
}
```

The exit code is 0 for a hit or a miss. A miss has `"hit": null` on stdout. Invalid arguments, unreadable scenes and invalid scene data return exit code 1 with `{"ok":false,"error":"..."}` on stderr and empty stdout. Check the exit code before reading `hit`.

## Arguments

Place the scene path immediately after `cast`. Options can follow in any order, at most once each. Read `meridian-cli schema` and use its `cast` object for bounds and defaults.

| Option | Default | Accepted values |
| --- | --- | --- |
| `--origin X Y Z` | Required | Probe center in world metres. Each component lies between −1,000,000 and 1,000,000. |
| `--direction X Y Z` | Required | Nonzero direction in the active dimensions. Magnitude does not scale travel. |
| `--distance M` | Required | Maximum center travel from 0 to 4,000,000 metres, including both endpoints. This covers the diagonal between the scene coordinate limits. |
| `--radius M` | 0 | Probe radius from 0 to 1,000,000 metres. Zero selects a ray. |
| `--category BITS` | 2147483647 | Query membership bits from 1 to 2147483647 |
| `--mask BITS` | 2147483647 | Accepted target categories from 0 to 2147483647. Zero always misses. |
| `--ignore ID` | None | Skip one entity ID from 1 to 2147483647. An absent ID has no effect. |
| `--only TYPE` | `all` | `all`, `solids` or `sensors` |

Filters and IDs use unsigned decimal integers. The command rejects nonfinite quantities, values outside the stated bounds and nonzero values that would round to zero in the native float API. The echoed `query` shows the accepted single-precision values before direction normalization and planar projection.

## Batch queries

Use `--queries FILE` to test several clearances against the same saved scene. Each array element uses the same keys as the scalar report's `query` object. The command loads the scene once and preserves the order of hits, misses and repeated requests.

For the box above, save this array as `clearance.json`.

```json
[
  {"origin": [0, 0, 0], "direction": [3, 0, 0], "distance": 10, "radius": 0.5},
  {"origin": [0, 0, 0], "direction": [1, 0, 0], "distance": 3}
]
```

```text
meridian-cli cast probe.meridian --queries clearance.json
```

The first probe reaches the box and the second falls short. The command writes one compact JSON object. This example adds spacing for readability.

```json
{
  "ok": true,
  "dimension": "3D",
  "units": "m",
  "queryCount": 2,
  "hitCount": 1,
  "hits": [
    {
      "id": 9, "distance": 3.5, "center": [3.5, 0, 0], "point": [4, 0, 0],
      "normal": [-1, 0, 0], "sensor": false, "initialOverlap": false
    },
    null
  ]
}
```

- Supply a UTF-8 JSON array of 0 to 4,096 objects. The 2,097,152-byte limit includes whitespace. An empty array returns zero counts and an empty `hits` array.
- Each row requires `origin`, `direction` and `distance`. Vectors are arrays of three numbers. Supply `radius` as a number, `category`, `mask` and `ignore` as unsigned integers, and `only` as a string. The scalar bounds and defaults apply. For `ignore`, JSON `null` is equivalent to omission. No other field accepts `null`.
- Pass `--queries` by itself after the scene path. Duplicate or unknown keys and extra command options are errors. The command validates the whole file before performing any casts. A bad row fails the entire command with empty stdout and a diagnostic such as `queries[3]: Invalid 31-bit integer for mask` on stderr. Indices start at zero.
- Pair `hits[i]` with input row `i`, including `null` misses. `queryCount` is the array length and `hitCount` counts entries with a hit. Inspect `schema.cast.batch` for the limits, accepted keys and indexing convention.

## Reading contacts

Only enabled physics bodies participate, including static and kinematic bodies. The collider defines contact geometry independently of the rendered mesh. A candidate must pass both bit tests. The query category must intersect the target mask, and the target category must intersect the query mask. For equal travel distances, the lower entity ID wins.

In 3D, a positive radius sweeps a sphere. In 2D and 2.5D it sweeps a disk in XY. Supply all three components in every dimension. Planar casts ignore direction Z and target layer depth, require nonzero XY direction, retain origin Z in `center` and `point`, and report zero Z in `normal`.

For a positive radius, `center` is the probe center at contact, `point` is the nearest point on the target surface and `normal` points outward from that surface. The normal is dimensionless. Tangency or overlap at the origin sets `initialOverlap` to true and `distance` to zero. A zero distance limit tests only the origin and still requires a valid direction.

A zero-radius cast follows the engine raycast. Its `point` equals `center`. When the ray starts inside or on a collider, both positions are the origin and the normal opposes the projected ray direction. A positive-radius probe starting inside a box instead reports the nearest face.

Run `python -B tests/cast-cli.py PATH_TO_MERIDIAN_CLI` and `python -B tests/cast-batch-cli.py PATH_TO_MERIDIAN_CLI` to exercise both contracts on Windows or Linux without a display.
