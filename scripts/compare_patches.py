"""Compare two enabled, rendered, no-Mod custom runs against frozen builds."""
import argparse
from datetime import datetime
import json
from pathlib import Path
import re
import sys
import statistics

from benchmark_install import MODULES, _file_hash
from compare import conditions, inspect_run, valid_hash
from mp_compare import pace
import live_stats
import vram

QUEUE = str(Path("V3Performance/V3TaskQueue.dll"))


BACKEND_PAIRS = {
    'basis': ('cpu', 'gpu'),
    'full': ('full-cpu', 'full-gpu'),
    'pipe': ('full-gpu', 'pipe-gpu'),
    'graph': ('pipe-gpu', 'graph-gpu'),
    'auto': ('graph-gpu', 'auto-gpu'),
    'serial-graph': ('full-gpu', 'graph-gpu'),
    'serial-auto': ('full-gpu', 'auto-gpu'),
    'ordered': ('eager', 'gpu'),
    'ordered-cpu': ('cpu', 'gpu'),
    'ready-nowait': ('ready', 'nowait'),
    'chain-nowait-prefer': ('chain-nowait', 'chain-prefer'),
    'chain-short-prefer': ('chain-short', 'chain-prefer'),
    'chain-cpu-auto': ('chain-cpu', 'chain-auto'),
    'census-local': ('stock-loop', 'census-local'),
    'census-cpu-gpu': ('census-cpu', 'census-gpu'),
    'census-stock-gpu': ('stock-loop', 'census-gpu'),
    'census-stock-copy': ('stock-loop', 'census-gpu'),
    'census-stock-mask-cpu': ('stock-loop', 'census-mask-cpu'),
    'census-stock-mask-gpu': ('stock-loop', 'census-mask-gpu'),
    'census-mask-cpu-gpu': ('census-mask-cpu', 'census-mask-gpu'),
    'census-dense-mask-gpu': ('census-gpu', 'census-mask-gpu'),
    'census-dense-mask-cpu': ('census-cpu', 'census-mask-cpu'),
    'cpu-reply': ('cpu', 'reply-cpu'),
    'stance': ('region-cpu', 'stance'),
    'mod-empty': ('stock-loop', 'mod-empty'),
}


def hotspot_pair(name, expected, live):
    """Return the fixed protocol for a same-DLL upstream comparison."""
    fields = {'upstream', 'upstream_mask', 'upstream_device', 'upstream_copy', 'uses_mapping'}
    if name.startswith('census-'):
        if expected == 'stock-loop':
            if live:
                raise ValueError('Control must use unmodified task 121')
            return ()
        if set(live) != fields or live['upstream'] != expected or live['upstream_mask'] != 4:
            raise ValueError('Wrong census order or additional tasks')
        if live['upstream_copy'] != (name == 'census-stock-copy'):
            raise ValueError('Separate forced transfer trials from automatic ones')
        return () if BACKEND_PAIRS[name][0] == 'stock-loop' else (live['upstream_device'],)
    if name in ('stance', 'mod-empty'):
        ai = 'region-cpu' if name == 'stance' else None
        if live.get('ai_schedule') != ai:
            raise ValueError('Unexpected AI schedule in hotspot comparison')
        live = {k: v for k, v in live.items() if k != 'ai_schedule'}
        if expected in ('stock-loop', 'region-cpu'):
            if live:
                raise ValueError('Control must not run another backend')
            return ()
    if set(live) != fields or live['upstream'] != expected:
        raise ValueError('Wrong order or additional backend in hotspot comparison')
    if name in ('stance', 'mod-empty'):
        if live['upstream_mask'] != 63 or live['upstream_copy'] or live['uses_mapping']:
            raise ValueError('Unexpected hotspot backend')
        return ()
    if name == 'ready-nowait' and not live['upstream_mask'] & 48:
        raise ValueError('Compare a common asynchronous population workload')
    if name.startswith('chain-'):
        if live['upstream_mask'] != 5:
            raise ValueError('Both numerical chains must be enabled')
        if name == 'chain-cpu-auto':
            if live['upstream_copy']:
                raise ValueError('Automatic route must be free to choose mapped transfers')
            return live['upstream_mask'], live['upstream_device']
    return tuple(live[k] for k in ('upstream_mask', 'upstream_device', 'upstream_copy', 'uses_mapping'))


def manifest(root, commit):
    if not re.fullmatch(r"[0-9a-f]{40}", commit):
        raise ValueError("Expected a full source revision")
    return dict(commit=commit, files={str(p): _file_hash(root / p) for p in MODULES})


def pairing(left, right, allow):
    """Freeze both file lists before starting the trials."""
    required = set(map(str, MODULES))
    for item in (left, right):
        if (not re.fullmatch(r"[0-9a-f]{40}", item["commit"]) or
                set(item["files"]) != required or not all(map(valid_hash, item["files"].values()))):
            raise ValueError("Invalid build manifest")
    changed = {k for k in required if left["files"][k] != right["files"][k]}
    if set(allow) != changed or not changed:
        raise ValueError(f"Declare exactly these differing modules: {sorted(changed)}")
    return dict(main=left, candidate=right, allow=sorted(changed))


def window_times(folder, stats):
    """After measure() has validated cadence, report unrounded monotonic endpoints."""
    first, last = (datetime.fromisoformat(stats[k]) for k in ('start', 'end'))
    times = {}
    for line in (folder/'ticks.csv').read_text(encoding='utf-8').splitlines():
        if 'Processing Tick:' not in line:
            continue
        date = datetime(*map(int, line.split()[-1].split('.')))
        if first <= date <= last:
            times[date] = (round(float(line.partition(',')[0]) * 1e9),)
    if len(times) != 4*stats['days']+1:
        raise ValueError('Expected every tick in the verified window')
    span = times[last][0]-times[first][0]
    if span <= 0 or abs(span/1e9-stats['seconds']) > 0.00051:
        raise ValueError('Inconsistent measurement endpoints')
    return dict(elapsed_ns=span, intervals=pace(list(times), times))


def enabled_run(folder, kind, builds):
    meta = json.loads((folder / 'run.json').read_text(encoding='utf8'))
    if (meta.get('custom_save') is not True or meta.get('profile') != 'tuned' or
            meta.get('session_active') is not True or not meta.get('allocator') or
            (folder / 'engine.csv.market').exists() or (folder / 'engine.csv.queue').exists() or
            meta.get('files_verified') != builds[kind]['files']):
        raise ValueError(f"Invalid {kind} installation, capture or session")
    config = conditions(meta)
    stats, errors = inspect_run(folder, meta)
    if (not stats.get('renderer') or not stats['workers'] or stats['mods'] or
            not stats.get('max_ideal_cores') or stats['seconds'] <= 0):
        raise ValueError("Require a rendered, enabled, no-Mod run with worker evidence")
    stats.update(window_times(folder, stats))
    stats['backend'] = live_stats.inspect(folder, meta)
    if 'ordered_batch' in meta:
        stats['backend']['ordered_batch'] = meta['ordered_batch']
        if 'ordered_pipeline' in meta:
            stats['backend']['ordered_pipeline'] = meta['ordered_pipeline']
        if 'ordered_depth' in meta:
            stats['backend'].update(ordered_depth=meta['ordered_depth'], ordered_streams=meta['ordered_streams'])
    if 'scope_study' in meta:
        if not meta.get('study_counters', '').startswith(f"[scope_study] mode={meta['scope_study']} "):
            raise ValueError('Wrong scope experiment counters')
        stats['backend']['scope_study'] = meta['scope_study']
    if 'upstream' in meta:
        stats['backend'].update(upstream=meta['upstream'], upstream_mask=meta['upstream_mask'])
        stats['backend'].update(upstream_device=meta.get('upstream_device',0),
                                upstream_copy=meta.get('upstream_copy',False),
                                uses_mapping=meta['upstream_metrics'].get('uses_mapping'))
        stats['upstream_metrics'] = meta['upstream_metrics']
    if 'ai_schedule' in meta:
        stats['backend']['ai_schedule'] = meta['ai_schedule']
    if 'post_study' in meta:
        stats['backend']['post_study'] = meta['post_study']
    if meta.get('vram_stats'):
        stats['vram'] = vram.summary(folder, *live_stats.bounds(folder, meta), meta['adapters'])
        if not all(row['complete'] for row in stats['vram']):
            raise ValueError('Incomplete VRAM series')
        backend = stats['backend']
        if backend.get('ordered_batch') in ('eager', 'gpu') and not any(
                row['adapter'] == 0 and row['dedicated_peak'] for row in stats['vram']):
            raise ValueError('Missing ordered CUDA adapter memory evidence')
        if backend.get('backend') and not backend['backend'].endswith('cpu') and not any(
                row['adapter'] == backend['device'] and row['dedicated_peak'] for row in stats['vram']):
            raise ValueError('Missing CUDA adapter memory evidence')
    elif stats['backend']:
        raise ValueError('Live market trials require VRAM sampling')
    inputs = (config, bool(meta.get('vram_stats')), meta.get('adapters'),
              (folder / 'content_load.json').read_bytes(), stats['renderer'],
              stats['workers'], stats['dlc'], stats['mounted_dlc'], stats['mods_sha256'])
    return inputs, stats, errors


def compare_enabled(main, candidate, builds):
    pairing(builds['main'], builds['candidate'], builds['allow'])
    if main.samefile(candidate):
        raise ValueError("Same run supplied twice")
    a, x, before = enabled_run(main, 'main', builds)
    b, y, after = enabled_run(candidate, 'candidate', builds)
    if a != b:
        raise ValueError("Different settings, inputs, loadout, renderer, workers or window")
    same = x['simulation_sha256'] == y['simulation_sha256']
    return dict(main=x, candidate=y, main_commit=builds['main']['commit'],
                candidate_commit=builds['candidate']['commit'], same_simulation=same,
                same_save_state=x['state_sha256'] == y['state_sha256'],
                added_errors=after-before, removed_errors=before-after,
                speedup=x['elapsed_ns']/y['elapsed_ns'] if same and before == after else None,
                attribution='Whole builds only. Check per-path hit and fallback counters separately.')


def series(folders, builds, order="abba", backend_pair=None):
    """Validate chronological blocks without treating individual ticks as replicates."""
    if order not in ('abba', 'baab'):
        raise ValueError('Expected abba or baab')
    pairing(builds['main'], builds['candidate'], builds['allow'])
    if not folders or len(folders) % 4 or len({p.resolve() for p in folders}) != len(folders):
        raise ValueError('Expected distinct four-run blocks')
    if backend_pair is not None and backend_pair not in BACKEND_PAIRS:
        raise ValueError('Unknown backend comparison')
    pair_device = None
    ref = None
    entries = []
    backends = {}
    seen = set()
    for i, folder in enumerate(folders):
        kind = 'main' if order[i % 4] == 'a' else 'candidate'
        # Opt in explicitly to a same-binary experiment. Both sides must
        # match the frozen candidate. Only the live mode is varied.
        inputs, stats, errors = enabled_run(folder, 'candidate' if backend_pair else kind, builds)
        live = stats['backend']
        if backend_pair in ('ready-nowait', 'cpu-reply', 'stance', 'mod-empty') or (
                backend_pair and backend_pair.startswith(('chain-', 'census-'))):
            kind = BACKEND_PAIRS[backend_pair][int(kind == 'candidate')]
            protocol = hotspot_pair(backend_pair, kind, live)
            if pair_device is not None and protocol != pair_device:
                raise ValueError('Changing mask, device or mapping across arms')
            pair_device = protocol
        elif backend_pair:
            if 'upstream' in live or 'ai_schedule' in live:
                raise ValueError('Additional task paths in isolated comparison')
            kind = BACKEND_PAIRS[backend_pair][int(kind == 'candidate')]
            ordered = backend_pair in ('ordered', 'ordered-cpu')
            if live.get('ordered_batch' if ordered else 'backend') != kind:
                raise ValueError('Unexpected backend order on the same candidate build')
            if ordered and (set(live) - {'ordered_batch', 'ordered_depth', 'ordered_streams', 'ordered_pipeline'}
                            or live.get('ordered_pipeline', 'plain') != 'plain'
                            or live.get('ordered_depth', 0) or live.get('ordered_streams', 3) != 3):
                raise ValueError('Ordered comparison requires isolated runs')
            if not ordered and backend_pair not in ('basis', 'full'):
                if pair_device is None:
                    pair_device = live.get('device')
                if (pair_device is None or live.get('device') != pair_device or
                        live.get('pop_jobs') or 'post_study' in live or 'scope_study' in live):
                    raise ValueError('Pipeline comparison requires one device and market-only runs')
        backend = (live.get('backend'), live.get('device'), live.get('pop_jobs', 0),
                   live.get('post_study'), live.get('scope_study'), live.get('ordered_batch'),
                   live.get('ordered_depth'), live.get('ordered_streams'), live.get('ordered_pipeline'),
                   live.get('upstream'), live.get('upstream_mask'), live.get('ai_schedule'),
                   live.get('upstream_device'), live.get('upstream_copy'), live.get('uses_mapping'))
        if backends.setdefault(kind, backend) != backend:
            raise ValueError('Changing backend within series')
        # Reject accidental re-use even if an archive was copied to another directory.
        identity = (_file_hash(folder/'engine.csv'), _file_hash(folder/'ticks.csv'))
        if identity in seen:
            raise ValueError('Duplicate measurement')
        seen.add(identity)
        if ref is None:
            ref = (inputs, stats['simulation_sha256'], errors, stats['state_sha256'])
        if inputs != ref[0]:
            raise ValueError('Changing inputs in series')
        if backend_pair and backend_pair.startswith(('chain-', 'census-')) and (
                stats['state_sha256'] != ref[3] or stats['intervals']['coalesced']):
            raise ValueError('Different save state or coalesced ticks in a dual-chain series')
        entries.append(dict(kind=kind, stats=stats,
                            same_simulation=stats['simulation_sha256'] == ref[1],
                            added_errors=errors-ref[2], removed_errors=ref[2]-errors))
    valid = all(x['same_simulation'] and not x['added_errors'] and not x['removed_errors'] for x in entries)
    durations = [x['stats']['elapsed_ns'] for x in entries]
    ratios = []
    if valid:
        for i in range(0, len(entries), 4):
            a, b, c, d = durations[i:i+4]
            ratios.extend([a/b, d/c] if order == 'abba' else [b/a, c/d])
    return dict(builds=builds, entries=entries, paired_ratios=ratios,
                speedup=statistics.median(ratios) if ratios else None,
                blocks=len(entries)//4, order=order, backend_pair=backend_pair,
                attribution='Screening only. Inspect hit counts, order effects and independent repeats.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='mode', required=True)
    pin = sub.add_parser('pin')
    pin.add_argument('main_dist', type=Path)
    pin.add_argument('main_commit')
    pin.add_argument('candidate_dist', type=Path)
    pin.add_argument('candidate_commit')
    pin.add_argument('--allow', action='append', type=Path, help='Relative changed module, repeatable')
    pair = sub.add_parser('pair')
    pair.add_argument('manifest', type=Path)
    pair.add_argument('main_run', type=Path)
    pair.add_argument('candidate_run', type=Path)
    for order in ('abba', 'baab'):
        block = sub.add_parser(order)
        block.add_argument('manifest', type=Path)
        block.add_argument('--backend-pair', choices=BACKEND_PAIRS,
                           help='Use the same candidate DLL and a fixed pair of experiment modes.')
        block.add_argument('runs', type=Path, nargs='+')
    args = parser.parse_args()
    try:
        if args.mode == 'pin':
            result = pairing(manifest(args.main_dist, args.main_commit),
                             manifest(args.candidate_dist, args.candidate_commit),
                             list(map(str, args.allow)) if args.allow else [QUEUE])
        elif args.mode in ('abba', 'baab'):
            result = series(args.runs, json.loads(args.manifest.read_text(encoding='utf-8-sig')), args.mode, args.backend_pair)
        else:
            result = compare_enabled(args.main_run, args.candidate_run,
                                     json.loads(args.manifest.read_text(encoding='utf-8-sig')))
        print(json.dumps(result, indent=2))
        return int(args.mode != 'pin' and result['speedup'] is None)
    except (OSError, ValueError, TypeError, KeyError, IndexError) as exc:
        parser.exit(2, f'Invalid comparison: {exc}\n')


if __name__ == '__main__':
    sys.exit(main())
