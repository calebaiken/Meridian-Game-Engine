"""Compare offscreen lighting cost on two builds with alternating run order.

Pass the two meridian-cli executables and a new output JSON path. Run from
the project root on an otherwise idle system. No external Python modules.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
from statistics import median
import subprocess
import tempfile


STUDIO = Path('docs/checks/studio.meridian')
CASES = ('studio', 'off', 'sparse', 'realistic')
TIMES = ('gpuMs', 'cpuMs', 'prepareMs')


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def case_scene(name, scene):
    doc = scene.copy()
    if name == 'off':
        doc['environment'] = dict(scene['environment'], ambient=0)
    elif name == 'realistic':
        doc['style'] = 'realistic'
    elif name == 'sparse':
        doc['entities'] = [scene['entities'][3]]
        doc['environment'] = dict(scene['environment'], shadows=False)
    return doc


def profile(exe, source, args):
    command = [exe, 'profile', source, '--width', str(args.width), '--height', str(args.height),
               '--fps', '60', '--frames', str(args.frames), '--warmup', str(args.warmup)]
    if args.warp:
        command.append('--warp')
    run = subprocess.run(command, timeout=120, capture_output=True)
    require(run.returncode == 0 and not run.stderr, f'Profiler failed with code {run.returncode}')
    data = json.loads(run.stdout)
    require(data['ok'] and data['software'] == args.warp and data['adapter'], 'Unexpected adapter')
    samples = data['timings']
    require(data['gpuStates']['ready'] == len(samples) == data['frames'] == args.frames,
            'Missing GPU timings')
    stats = samples[0]['stats']
    require(all(row['stats'] == stats for row in samples), 'Workload varied during a run')
    require(stats['instances'] > 0 and stats['triangles'] > 0, 'Empty workload')
    times = {}
    for key in TIMES:
        seq = sorted(row[key] for row in samples)
        require(all(math.isfinite(t) and t >= 0 for t in seq), 'Invalid timing')
        center, tail = median(seq), seq[math.ceil(.95 * len(seq)) - 1]
        summary = data['summary'][key]
        require(summary['median'] == center and summary['p95'] == tail, 'Summary disagrees with frames')
        times[key] = [center, tail]
    return data['adapter'], stats, times


def summarize(case):
    # A ratio of medians need not equal the median paired ratio.
    for key in TIMES:
        for i, stat in enumerate(('median', 'p95')):
            a, b = [[pair[role][key][i] for pair in case['runs']] for role in ('baseline', 'candidate')]
            ratio = median(after / before for before, after in zip(a, b)) if min(a) > 0 else None
            case[key + '_' + stat] = [median(a), median(b), ratio]


def measure(args):
    exes = {role: getattr(args, role).resolve(strict=True) for role in ('baseline', 'candidate')}
    engines = {k: v.with_name('Meridian.exe') if v.suffix.lower() == '.exe' else v for k, v in exes.items()}
    scene = json.loads(STUDIO.read_bytes())
    result = dict(resolution=[args.width, args.height], samples=args.frames, warmup=args.warmup,
                  pairs=args.trials, machine='Shared host, offscreen draw, alternating executable order',
                  engine={k: digest(p) for k, p in engines.items()}, studio=digest(STUDIO), cases={})
    with tempfile.TemporaryDirectory() as tmp:
        for name in args.cases:
            source = Path(tmp) / 'fixture.meridian'
            source.write_bytes(json.dumps(case_scene(name, scene)).encode('utf8'))
            case = result['cases'][name] = dict(inputs=digest(source), runs=[])
            for index in range(args.trials):
                pair = {}
                for role in (reversed(exes) if index % 2 else exes):
                    adapter, stats, pair[role] = profile(exes[role], source, args)
                    require(result.setdefault('adapter', adapter) == adapter, 'Adapter changed')
                    require(case.setdefault(role, stats) == stats, 'Workload changed across runs')
                case['runs'].append(pair)
            # The contact pass changes target storage. All other counters should match.
            a, b = ({k: v for k, v in case[role].items() if k != 'targetBytes'} for role in exes)
            require(a == b, 'Workloads differ between builds')
            summarize(case)
            print(name, 'GPU median, p95', case['gpuMs_median'], case['gpuMs_p95'],
                  'CPU median', case['cpuMs_median'], flush=True)
    require(result['engine'] == {k: digest(p) for k, p in engines.items()}, 'Binary changed')
    with args.out.open('x', encoding='utf8') as stream:
        json.dump(result, stream, indent=2, allow_nan=False)
        stream.write('\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for field in ('baseline', 'candidate', 'out'):
        parser.add_argument(field, type=Path)
    for field, default in (('width', 1280), ('height', 720), ('trials', 6), ('frames', 48), ('warmup', 8)):
        parser.add_argument('--' + field, type=int, default=default)
    parser.add_argument('--warp', action='store_true')
    parser.add_argument('--cases', nargs='+', choices=CASES, default=CASES)
    args = parser.parse_args()
    if args.out.exists() or args.trials < 2 or args.trials % 2 or args.frames <= 0 or args.warmup < 0:
        parser.error('Use a new output path, positive even pair count, positive frames and nonnegative warmup.')
    try:
        measure(args)
    except (OSError, ValueError, KeyError, subprocess.TimeoutExpired) as error:
        parser.exit(2, f'Could not compare runs. {error}\n')
