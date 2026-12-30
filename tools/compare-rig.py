"""Compare two builds of test-qa-rig-intervals --benchmark in alternating order."""
import argparse
from hashlib import sha256
from pathlib import Path
import re
from statistics import median
import subprocess


def measure(exe):
    output = subprocess.check_output([exe, "--benchmark"], text=True, timeout=90,
                                     creationflags=subprocess.CREATE_NO_WINDOW)
    # All lines except time fields must match, including retained storage,
    # analytic checks, the complete geometry digest and the fixture size.
    scores = re.findall(r"input[s]? median ([0-9.]+) us/pose, p95 ([0-9.]+) us/pose", output)
    if len(scores) != 2 or "analytic components" not in output:
        raise ValueError("Incomplete rig benchmark")
    signature = re.sub(r"(median |p95 )[0-9.]+ us/pose", r"\1<time>", output)
    return [[float(x) for x in pair] for pair in scores], signature


def pairs(binaries, count):
    for name, exe in zip(("Before", "After"), binaries):
        print(name, sha256(exe.read_bytes()).hexdigest())
    runs = []
    reference = None
    for i in range(count + 1):
        pair = [None, None]
        for j in ((0, 1) if i % 2 else (1, 0)):
            pair[j], signature = measure(binaries[j])
            if reference is None:
                print(signature.strip())
                reference = signature
            if signature != reference:
                raise ValueError("Fixture, memory or geometry changed between builds")
        if i == 0:
            continue
        runs.append(pair)
        print(f"Pair {i:02} {'AB' if i%2 else 'BA'} "
              + " ".join("/".join(f"{x:.4f}" for x in pair[side][mode])
                         for mode in range(2) for side in range(2)), flush=True)
    print("Rows list shared baseline, shared candidate, distinct baseline, distinct candidate.")
    print("Each column is median/p95 in microseconds per pose. One warmup pair excluded.")
    for mode, name in enumerate(("Shared", "Distinct")):
        winning = sum(p[1][mode][0] < p[0][mode][0] for p in runs)
        for field, label in enumerate(("medians", "95th percentiles")):
            a, b = (median(p[side][mode][field] for p in runs) for side in (0, 1))
            print(f"{name} median of {label} {a:.4f} to {b:.4f} us/pose, "
                  f"{(b/a-1)*100:+.2f}%")
        print(f"Candidate median lower in {winning} of {count} {name.lower()} pairs.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--pairs", type=int, default=20)
    args = parser.parse_args()
    if not 2 <= args.pairs <= 100 or args.pairs % 2:
        parser.error("Use an even count from 2 through 100.")
    pairs([args.baseline.resolve(strict=True), args.candidate.resolve(strict=True)], args.pairs)
