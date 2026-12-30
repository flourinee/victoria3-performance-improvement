"""Re-read local P7/P8 evidence. Timing is only one part of release acceptance."""
import argparse
import json
import math
from fractions import Fraction
import statistics
from pathlib import Path

import compare
import compare_patches as patches
import dual_stats
import live_stats
from queue_fixtures import HASHES
import vram
from v3 import digest


def coverage(metrics):
    tasks = {}
    for task in dual_stats.TASKS:
        row = metrics[task]
        adopted = row['g0'] + row['g1']
        total = row['total']
        if not total or not 0 <= row['reused'] <= adopted <= row['eligible'] <= total:
            raise ValueError(f'Incomplete work ledger at {task}')
        tasks[task] = dict(total=total, eligible=row['eligible'], gpu=adopted,
                           initial=row['g0'] / total, waited=row['g1'] / total,
                           adoption=adopted / total, cpu=total-adopted, reused=row['reused'],
                           p95_upper_us=row.get('wait_p95_us'), p99_upper_us=row.get('wait_p99_us'))
    return tasks


def joint(meta):
    m = meta['upstream_metrics']
    if (meta['upstream'] != 'chain-prefer' or meta['upstream_mask'] != 5 or m['driver']
            or not m['waves'] or not int(m['luid'], 16) or m['luid'] != meta['adapter_check']['render_luid']):
        raise ValueError('Require GPU-first dual execution on the rendering adapter')
    tasks = coverage(m)
    if (not all(t['gpu'] for t in tasks.values()) or
            not all(tasks[t]['reused'] for t in ('t22', 't122'))):
        raise ValueError('Missing production or same-version consumption')
    return tasks


def read(path, build, mode, seen):
    folder = Path(path)
    m = json.loads((folder/'run.json').read_text(encoding='utf8'))
    if (m.get('upstream') != mode or 'adapter_check' not in m or not m.get('custom_save')
            or m['files_verified'] != build or m['days'] != 120 or m.get('ai_schedule')
            or any(k in m for k in ('ordered_batch', 'live_market', 'post_study', 'scope_study'))
            or (mode and (m['upstream_mask'] != 5 or m['upstream_copy']))
            or (bool(build) != bool(m.get('session_active')))):
        raise ValueError('Unexpected build, backend or fixture')
    config = compare.conditions(m)
    stats, errors = compare.inspect_run(folder, m)
    key = digest(folder/'ticks.csv')
    if key in seen:
        raise ValueError('Duplicate run')
    seen.add(key)
    window = patches.window_times(folder, stats)
    selected = m['adapter_check']
    boards = vram.summary(folder, *live_stats.bounds(folder, m), m['adapters'])
    if (window['intervals']['coalesced'] or stats.get('renderer') != 'DX11'
            or not any(x['luid'] == selected['luid'] and x['complete'] for x in boards)):
        raise ValueError('Incomplete timing or adapter evidence')
    board = tuple(selected['board'][k] for k in ('pci', 'name', 'total', 'driver'))
    common = (config, board, stats['mods'], stats['mods_sha256'], stats['dlc'], stats['mounted_dlc'],
              stats['simulation_sha256'], stats['state_sha256'], errors)
    return m, stats, common, window['elapsed_ns']


def paired(times):
    """Concatenated ABBA and BAAB, ratios always control / candidate."""
    if len(times) != 8 or any(t <= 0 for t in times):
        raise ValueError('Expected eight positive durations')
    ratios = [times[i] / times[j] for i, j in ((0, 1), (3, 2), (5, 4), (6, 7))]
    median = statistics.median(ratios)
    return dict(ratios=ratios, median=median, screen=median >= 1.03 and sum(r > 1 for r in ratios) >= 3
                and min(statistics.median(ratios[:2]), statistics.median(ratios[2:])) > 1)


def repeatability(times):
    """Two complete ABBA+BAAB series. Classification uses exact elapsed-ns ratios."""
    if len(times) != 16 or any(type(t) is not int or t <= 0 for t in times):
        raise ValueError('Require two independent eight-run series')
    r = [Fraction(times[o+i], times[o+j]) for o in (0, 8)
         for i, j in ((0, 1), (3, 2), (5, 4), (6, 7))]
    repeats = [statistics.median(r[:4]), statistics.median(r[4:])]
    orders = [statistics.median(r[:2] + r[4:6]), statistics.median(r[2:4] + r[6:])]
    median = statistics.median(r)
    stable = all(v < 1 for v in repeats + orders)
    verdict = 'regression' if stable else 'inconclusive' if median < 1 else 'clear'
    return dict(ratios=list(map(float, r)), repeats=list(map(float, repeats)),
                orders=list(map(float, orders)), median=float(median), verdict=verdict,
                exact=[median.numerator, median.denominator])


def cohort(cases, frozen):
    """Campaign IDs and holdout selection belong to the evaluation manifest only."""
    public = set(HASHES.values())
    if not public.issubset(cases) or set(frozen) != set(cases):
        raise ValueError('Changed or incomplete scenario list')
    campaigns = {}
    for key, case in cases.items():
        info = frozen[key]
        role, campaign = info['role'], info['campaign']
        if (not compare.valid_hash(key) or role not in ('holdout', 'regression')
                or not isinstance(campaign, str) or not campaign.strip()
                or (key in public and role != 'regression')
                or info['mods_sha256'] != case['mods_sha256']
                or info['mod_names'] != case['mod_names']):
            raise ValueError('Inconsistent frozen campaign or playset')
        if campaign in campaigns and (role == 'holdout' or campaigns[campaign] != role):
            raise ValueError('The same campaign cannot provide independent evidence twice')
        campaigns[campaign] = role
    independent = {k for k in cases if frozen[k]['role'] == 'holdout'}
    if {bool(cases[k]['mod_names']) for k in independent} != {False, True}:
        raise ValueError('Require independent unmodified and modded campaigns')
    return independent


def verdict(reports, independent):
    if not independent or not independent.issubset(reports):
        raise ValueError('Incomplete holdout')
    ratios = [Fraction(*reports[k]['main']['exact']) for k in sorted(independent)]
    slow = sorted(k for k, r in reports.items() if r['main']['verdict'] == 'regression')
    unclear = sorted(k for k, r in reports.items() if r['main']['verdict'] == 'inconclusive')
    passed = math.prod(ratios) > Fraction(103, 100)**len(ratios)
    return dict(geometric_mean=statistics.geometric_mean(ratios),
                regressions=slow, inconclusive=unclear, performance_target=passed and not (slow or unclear))


def evaluate(spec, frozen=None):
    if frozen is None and set(spec['cases']) != set(HASHES.values()):
        raise ValueError('Require the five frozen public .v3 payloads')
    if frozen is not None and frozen['builds'] != spec['builds']:
        raise ValueError('Builds or allowed differences changed after freeze')
    independent = cohort(spec['cases'], frozen['cases']) if frozen is not None else set()
    builds = spec['builds']
    patches.pairing(builds['main'], builds['candidate'], builds['allow'])
    main, candidate = (builds[k]['files'] for k in ('main', 'candidate'))
    seen, reports = set(), {}
    device = None
    for save, case in spec['cases'].items():
        base, vanilla, reference, _ = read(case['base'], {}, None, seen)
        if (save != base['save_sha256'] or (save in HASHES.values() and not vanilla['mods']) or
                case['mods_sha256'] != vanilla['mods_sha256'] or
                case['mod_names'] != [name for name, _ in vanilla['mods']]):
            raise ValueError('Fixture or actual load order differs from the frozen case')
        m, _, proof, _ = read(case['joint'], candidate, 'chain-prefer', seen)
        if reference != proof:
            raise ValueError('Dual chains differ from unpatched reference')
        report = reports[save] = dict(joint=joint(m))
        identity = proof[1], m['adapter_check']['luid']
        if device is None:
            device = identity
        if device != identity:
            raise ValueError('Changed hardware or driver across fixtures')
        for name, control, mode in [('main', main, None), ('cpu', candidate, 'chain-cpu')]:
            durations, adopted = [], []
            worker = None
            order = 'abbabaab' * (2 if independent else 1)
            for arm, path in zip(order, case[name], strict=True):
                config, stats, common, ns = read(path, control if arm == 'a' else candidate,
                                                mode if arm == 'a' else 'chain-auto', seen)
                if common != reference or not stats['workers'] or (worker and stats['workers'] != worker):
                    raise ValueError('Different simulation, save, errors, settings, workers or loadout')
                worker = stats['workers']
                durations.append(ns)
                if arm == 'b':
                    actual = coverage(config['upstream_metrics'])
                    adopted.append(sum(x['gpu'] for x in actual.values()))
            measure = repeatability(durations) if independent else paired(durations)
            report[name] = dict(**measure, adopted=adopted)
    if independent:
        result = verdict(reports, independent)
        result['holdout'] = sorted(independent)
    else:
        result = dict(geometric_mean=statistics.geometric_mean(r['main']['median'] for r in reports.values()),
                      performance_target=False, regression_only=True)
    return dict(cases=reports, **result, device=device,
                release='Separate physical hardware, frame, pause and rollback review required')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('matrix', type=Path)
    parser.add_argument('--frozen', type=Path, help='Independent campaign and build manifest, frozen before testing')
    options = parser.parse_args()
    try:
        frozen = json.loads(options.frozen.read_text(encoding='utf-8-sig')) if options.frozen else None
        if options.frozen and not isinstance(frozen, dict):
            raise ValueError('Invalid frozen manifest')
        result = evaluate(json.loads(options.matrix.read_text(encoding='utf-8-sig')), frozen)
        print(json.dumps(result, indent=2))
        if options.frozen and not result['performance_target']:
            raise SystemExit(1)
    except (KeyError, TypeError, ValueError, OSError) as exc:
        parser.exit(2, f'Incomplete dual-chain evidence: {exc}\n')
