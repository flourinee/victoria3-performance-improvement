"""Compare unmodified game, upstream patch and candidate on this machine."""
import argparse
import json
from pathlib import Path
import statistics

import compare
import compare_patches
import vram
import live_stats


def triplet(base, upstream, candidate, manifest):
    vanilla = json.loads((base/'run.json').read_text(encoding='utf8'))
    if (vanilla.get('profile') != 'base' or vanilla.get('custom_save') is not True
            or vanilla.get('files_verified') != {} or vanilla.get('live_market')
            or (base/'engine.csv.live').exists() or (base/'engine.csv.queue').exists()):
        raise ValueError('Require a bare, unmonitored-by-patch vanilla install')
    for run in (upstream, candidate):
        meta = json.loads((run/'run.json').read_text(encoding='utf8'))
        if vanilla.get('adapters') != meta.get('adapters'):
            raise ValueError('Adapter map changed')
    pair = compare_patches.compare_enabled(upstream, candidate, manifest)
    left = compare.compare(base, upstream)
    right = compare.compare(base, candidate)
    if any(not result['same_simulation'] or result['added_errors'] or result['removed_errors']
           for result in (left, right, pair)):
        raise ValueError('Different simulation or error history; no speed comparison')
    stats = left['baseline']
    stats.update(compare_patches.window_times(base, stats))
    if vanilla.get('vram_stats'):
        stats['vram'] = vram.summary(base, *live_stats.bounds(base, vanilla), vanilla['adapters'])
        if not all(row['complete'] for row in stats['vram']):
            raise ValueError('Incomplete vanilla memory samples')
    t = stats['elapsed_ns']
    return dict(vanilla=stats, main=pair['main'], candidate=pair['candidate'],
                main_over_vanilla=t/pair['main']['elapsed_ns'],
                candidate_over_vanilla=t/pair['candidate']['elapsed_ns'],
                candidate_over_main=pair['speedup'])


def series(runs, manifest):
    if not runs or len(runs)%3 or len(set(p.resolve() for p in runs)) != len(runs):
        raise ValueError('Pass distinct triplets in vanilla/main/candidate order')
    groups = []
    reference = None
    for index in range(0, len(runs), 3):
        base, main, candidate = runs[index:index+3]
        group = triplet(base, main, candidate, manifest)
        meta = json.loads((base/'run.json').read_text(encoding='utf8'))
        stats = group['vanilla']
        backend = group['candidate']['backend']
        identity = (compare.conditions(meta), meta.get('adapters'), stats['simulation_sha256'],
                    stats['renderer'], stats['workers'], stats['dlc'], stats['mounted_dlc'],
                    stats['mods_sha256'], backend.get('backend'), backend.get('device'),
                    backend.get('pop_jobs', 0), backend.get('post_study'), backend.get('scope_study'))
        if reference is None:
            reference = identity
        elif identity != reference:
            raise ValueError('Triplet conditions or state changed')
        groups.append(group)
    medians = {k:statistics.median(g[k] for g in groups) for k in
               ('main_over_vanilla','candidate_over_vanilla','candidate_over_main')}
    return dict(builds=manifest, groups=groups, median_paired_ratios=medians)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('manifest', type=Path)
    parser.add_argument('runs', type=Path, nargs='+', help='vanilla main candidate, repeat for each round')
    args = parser.parse_args()
    try:
        print(json.dumps(series(args.runs, json.loads(args.manifest.read_text(encoding='utf-8-sig'))),
                         indent=2))
    except (OSError, ValueError, KeyError, IndexError, TypeError) as exc:
        parser.exit(1, f'Unverified comparison: {exc}\n')
