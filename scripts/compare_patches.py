"""Compare two enabled, rendered, no-Mod custom runs against frozen builds."""
import argparse
import json
from pathlib import Path
import re
import sys

from benchmark_install import MODULES, _file_hash
from compare import conditions, inspect_run, valid_hash

QUEUE = str(Path("V3Performance/V3TaskQueue.dll"))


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


def compare_enabled(main, candidate, builds):
    pairing(builds['main'], builds['candidate'], builds['allow'])
    if main.samefile(candidate):
        raise ValueError("Same run supplied twice")
    archives = []
    for folder, kind in ((main, 'main'), (candidate, 'candidate')):
        meta = json.loads((folder / 'run.json').read_text(encoding='utf8'))
        if (meta.get('custom_save') is not True or meta.get('profile') != 'tuned' or
                meta.get('session_active') is not True or not meta.get('allocator') or
                (folder / 'engine.csv.market').exists() or
                meta.get('files_verified') != builds[kind]['files']):
            raise ValueError(f"Invalid {kind} installation, capture or session")
        config = conditions(meta)
        stats, errors = inspect_run(folder, meta)
        if (not stats.get('renderer') or not stats['workers'] or stats['mods'] or
                not stats.get('max_ideal_cores') or stats['seconds'] <= 0):
            raise ValueError("Require a rendered, enabled, no-Mod run with worker evidence")
        inputs = (config, (folder / 'content_load.json').read_bytes(), stats['renderer'],
                  stats['workers'], stats['dlc'], stats['mounted_dlc'], stats['mods_sha256'])
        archives.append((inputs, stats, errors))
    (a, x, before), (b, y, after) = archives
    if a != b:
        raise ValueError("Different settings, inputs, loadout, renderer, workers or window")
    same = x['simulation_sha256'] == y['simulation_sha256']
    return dict(main=x, candidate=y, main_commit=builds['main']['commit'],
                candidate_commit=builds['candidate']['commit'], same_simulation=same,
                same_save_state=x['state_sha256'] == y['state_sha256'],
                added_errors=after-before, removed_errors=before-after,
                speedup=x['seconds']/y['seconds'] if same and before == after else None,
                attribution='Whole builds only. Check per-path hit and fallback counters separately.')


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
    args = parser.parse_args()
    try:
        if args.mode == 'pin':
            result = pairing(manifest(args.main_dist, args.main_commit),
                             manifest(args.candidate_dist, args.candidate_commit),
                             list(map(str, args.allow)) if args.allow else [QUEUE])
        else:
            result = compare_enabled(args.main_run, args.candidate_run,
                                     json.loads(args.manifest.read_text(encoding='utf-8-sig')))
        print(json.dumps(result, indent=2))
        return int(args.mode == 'pair' and result['speedup'] is None)
    except (OSError, ValueError, TypeError, KeyError, IndexError) as exc:
        parser.exit(2, f'Invalid comparison: {exc}\n')


if __name__ == '__main__':
    sys.exit(main())
