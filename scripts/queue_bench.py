"""Paired offline queue benchmarks against an independent upstream worktree."""
import argparse
import json
import math
from pathlib import Path
import statistics
import subprocess

from queue_fixtures import HASHES, YEARS
from v3 import ROOT, LOCAL, digest

SOURCE = ROOT/'native/economy/queue_replay.cpp'
HEADER = Path('native/economy/queue_eval_fast.hpp')
OPTIONS = dict(control=[], runs=['-DV3_QUEUE_RUNS'], ranges=['-DV3_QUEUE_RANGES'],
               both=['-DV3_QUEUE_RUNS', '-DV3_QUEUE_RANGES'])
MEASURES = ('build', 'mixed')


def inputs(folder):
    data = json.loads((folder/'fixtures.json').read_text(encoding='utf8'))
    result = []
    for year in YEARS:
        item = data['saves'][str(year)]
        path = folder/f'{year}.rows'
        if item['source'] != HASHES[year] or digest(path) != item['rows']:
            raise ValueError(f'{year}: wrong input or changed rows')
        result.append(path)
    return result


def summarize(pairs):
    if not pairs:
        raise ValueError('Missing pairs')
    totals = {}
    for name in MEASURES:
        scores = []
        for year in YEARS:
            times = [pair[name][str(year)] for pair in pairs]
            if any(not (math.isfinite(t) and t > 0) for row in times for t in row):
                raise ValueError('Invalid duration')
            scores.append(statistics.median(a/b for a, b in times))
        totals[name] = dict(by_year=dict(zip(YEARS, scores)), equal=statistics.geometric_mean(scores),
                            pairs=[statistics.geometric_mean(a/b for a, b in pair[name].values())
                                   for pair in pairs])
    for scenario in ('repeated', 'churn'):
        totals[scenario] = statistics.median(a/b for a, b in (pair[scenario] for pair in pairs))
    return totals


def compile_runner(compiler, root, name, flags):
    exe = LOCAL/f'queue_bench_{name}.exe'
    cmd = [compiler, '-std=c++20', '-O3', '-Wall', '-Wextra', '-static', '-I', str(root/'native'),
           *flags, str(SOURCE), '-o', str(exe)]
    subprocess.run(cmd, check=True)
    return exe


def run(exe, files):
    lines = subprocess.check_output([exe, *files], text=True, timeout=120).splitlines()
    if len(lines) != len(YEARS)+1:
        raise ValueError('Missing fixture output')
    rows = [line.split(',') for line in lines[:-1]]
    stress = list(map(float, lines[-1].split(',')))
    return rows, stress


def compare(executables, files, rounds):
    trials = []
    reference = None
    for j in range(rounds):
        order = executables if j % 2 == 0 else executables[::-1]
        sides = [run(exe, files) for exe in order]
        if j % 2:
            sides.reverse()
        meta = [[row[:6] for row in rows] for rows, _ in sides]
        reference = reference or meta[0]
        if reference != meta[0] or reference != meta[1]:
            raise ValueError('Results or workloads differ')
        pair = {name: {str(y): [float(rows[i][6+k]) for rows, _ in sides]
                       for i, y in enumerate(YEARS)} for k, name in enumerate(MEASURES)}
        pair.update(repeated=[s[0] for _, s in sides], churn=[s[1] for _, s in sides])
        trials.append(pair)
    return dict(scores=summarize(trials), raw_us=trials, workload=dict(zip(YEARS, reference)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--main', type=Path, required=True, help='Clean, pinned upstream worktree')
    parser.add_argument('--compiler', default='g++')
    parser.add_argument('--input', type=Path, default=LOCAL/'queue-data')
    parser.add_argument('--rounds', type=int, default=8)
    parser.add_argument('--variants', nargs='+', choices=OPTIONS, default=list(OPTIONS))
    parser.add_argument('--output', type=Path, default=LOCAL/'queue-results.json')
    args = parser.parse_args()
    if args.rounds < 2 or args.rounds % 2:
        parser.error('use an even number of paired rounds')
    files = inputs(args.input)
    git = ['git', '-C', str(args.main)]
    if not (args.main/HEADER).is_file() or subprocess.check_output(git+['status','--porcelain']):
        parser.error('Expected clean upstream source')
    revision = subprocess.check_output(git+['rev-parse','HEAD'], text=True).strip()
    version = subprocess.check_output([args.compiler, '--version'], text=True).splitlines()[0]
    report = dict(main=revision, compiler=version, main_header=digest(args.main/HEADER),
                  candidate_header=digest(ROOT/HEADER), harness=digest(SOURCE),
                  fixture_manifest=digest(args.input/'fixtures.json'), variants={})
    main_exe = compile_runner(args.compiler, args.main, 'ref', [])
    for name in args.variants:
        flags = OPTIONS[name]
        if flags:
            flags = [*flags, '-DV3_QUEUE_METRICS']
        other = main_exe if name == 'control' else compile_runner(args.compiler, ROOT, name, flags)
        result = compare((main_exe, other), files, args.rounds)
        report['variants'][name] = result
        args.output.write_text(json.dumps(report, indent=2), encoding='utf8')
        print(name, json.dumps(result['scores']), flush=True)


if __name__ == '__main__':
    main()
