"""Resident experiment. One symmetric block and its reverse, all arms on one GPU."""
import argparse
import json
from pathlib import Path
from statistics import median

import compare
import compare_patches as patches
from dual_acceptance import paired
from resident_stats import PATHS, CHANGES
from v3 import digest

ARMS = {
    'S': (None, None),
    'C': ('resident-cpu', None),
    'G': ('resident-gpu', None),
    'A': (None, 'region-cpu'),
    'X': ('resident-gpu', 'region-cpu'),
    'D': ('change-cpu', None),
    'J': ('change-gpu', None),
    'N': ('needs-cpu', None),
    'P': ('needs-gpu', None),
    'R': ('persistent-gpu', None),
    'H': ('phase-cpu', 'region-cpu'),
    'B': ('phase-gpu', None),
    'F': ('phase-gpu', 'region-cpu'),
}
ORDER = 'SCGAXXAGCS' + 'XAGCSSCGAX'
CHANGE_ORDER = 'SGDJJDGS' + 'JDGSSGDJ'
NEED_ORDER = 'SNPPNS' + 'PNSSNP'
STREAM_ORDER = 'SNPRRPNS' + 'RPNSSNPR'
PHASE_ORDER = 'SAHBFFBHAS' + 'FBHASSAHBF'


def pair(rows, control, trial):
    filtered = [(k, t) for k, t, _ in rows if k in (control, trial)]
    if [k for k, _ in filtered] != [control if x == 'a' else trial for x in 'abbabaab']:
        raise ValueError('Expected an ABBA and a BAAB block')
    result = paired([t for _, t in filtered])
    ratios = result['ratios']
    return dict(**result, wins=sum(x > 1 for x in ratios),
                abba=median(ratios[:2]), baab=median(ratios[2:]))


def aggregate(samples):
    keys = ('population markets_seen members_seen words_seen patches pop_jobs sum_jobs blend_jobs '
            'unchanged batches launches upload download pack_ns service_ns wait_ns timeouts '
            'contention invalid stale estimates subscribed ai_reused market_reads').split()
    totals = {k: sum(s[k] for s in samples) for k in keys}
    if 'intents' in samples[0]:
        for k in CHANGES:
            totals[k] = (max if k == 'peak_wait_ns' else sum)(s[k] for s in samples)
    for path in PATHS:
        calls = sum(s[path]['calls'] for s in samples)
        used = sum(s[path]['used'] for s in samples)
        totals[path] = dict(calls=calls, used=used, adopted=used/calls if calls else 0)
    if totals['batches']:
        totals.update(upload_per_batch=totals['upload']/totals['batches'],
                      download_per_batch=totals['download']/totals['batches'],
                      service_us_per_batch=totals['service_ns']/1000/totals['batches'])
    return totals


def evaluate(pins, reference, folders, *, changes=False, needs=False, persistent=False, phases=False):
    if sum((needs, changes, persistent, phases)) > 1:
        raise ValueError('Choose one comparison')
    order = STREAM_ORDER if persistent else NEED_ORDER if needs else CHANGE_ORDER if changes else ORDER
    if phases:
        order=PHASE_ORDER
    if len(folders) != len(order):
        raise ValueError(f'Supply {len(order)} chronological measurements')
    if changes or needs or persistent or phases:
        # All arms use one binary, pinned before the first launch.
        item = pins['candidate']
        if (set(item['files']) != set(map(str, patches.MODULES))
                or not all(compare.valid_hash(x) for x in item['files'].values())):
            raise ValueError('Expected one complete six-file manifest')
    else:
        patches.pairing(pins['main'], pins['candidate'], pins['allow'])
    vanilla, errors = compare.inspect_run(reference)
    base = json.loads((reference/'run.json').read_text(encoding='utf8'))
    if (base['profile'] != 'base' or base['files_verified'] or vanilla['days'] != 120
            or patches.window_times(reference, vanilla)['intervals']['coalesced']):
        raise ValueError('Require an unpatched reference with all ticks')
    # The unpatched game may pick another board of the same name. It is
    # used for correctness only; every timed arm must use the one test LUID.
    controls = compare.conditions(base)[:5]
    fixed, last = None, -1
    rows, seen = [], set()
    transfer = None
    for arm, folder in zip(order, folders, strict=True):
        meta = json.loads((folder/'run.json').read_text(encoding='utf8'))
        if (not meta.get('render_on_cuda') or 'adapter_check' not in meta
                or ARMS[arm] != (meta.get('upstream'), meta.get('ai_schedule'))
                or any(k in meta for k in ('ordered_batch', 'live_market', 'post_study', 'scope_study'))):
            raise ValueError('Wrong backend order or additional experiment')
        tick_hash = digest(folder/'ticks.csv')
        origin = int((folder/'clock_ms.txt').read_text(encoding='ascii'))
        if tick_hash in seen or origin <= last:
            raise ValueError('Duplicate or out-of-order measurement')
        seen.add(tick_hash)
        last = origin
        config, stats, current = patches.enabled_run(folder, 'candidate', pins)
        if (config[0][:5] != controls or current != errors or stats['intervals']['coalesced']
                or stats.get('renderer') != 'DX11' or any(stats[k] != vanilla[k] for k in
                ('state_sha256','simulation_sha256','dlc','mounted_dlc','mods_sha256','mods','renderer'))):
            raise ValueError('Changed settings, content, simulation, errors or incomplete timing')
        device = meta['adapter_check']
        identity = config, tuple(device['board'][k] for k in ('pci','name','driver','total'))
        if fixed is None:
            fixed = identity
        if fixed != identity:
            raise ValueError('Device, input or worker mismatch across arms')
        work = stats.get('upstream_metrics', {})
        if arm in ('B','F') and (work['luid'] != device['render_luid'] or
                 work['ordinal'] != device['ordinal'] or not work['jobs']):
            raise ValueError('Expected same-adapter persistent GPU phases')
        if arm in ('P','R'):
            actual = (meta.get('upstream_copy'), work['uses_mapping'])
            if transfer is not None and transfer != actual:
                raise ValueError('Mixed transfer paths')
            transfer = actual
            if (work['luid'] != device['render_luid'] or work['ordinal'] != device['ordinal']
                    or not work['launches'] or not work['applied']):
                raise ValueError('Missing state demand GPU publications')
        if arm in ('G','X','J') and (work['luid'] != device['render_luid']
                or work['ordinal'] != device['ordinal'] or not work['batches']):
            raise ValueError('Missing same-adapter resident computation')
        rows.append((arm, stats['elapsed_ns'], work))
    if phases:
        from phase_stats import FIELDS, PEAK
        totals={}
        for key in 'HBF':
            data=[s for k,t,s in rows if k==key]
            totals[key]={name:sum(s[name] for s in data) for name in FIELDS+['session_tables']}
            totals[key].update({name:max(s[name] for s in data) for name in PEAK})
        return dict(timings=[(k,t) for k,t,_ in rows],work=totals,
                    comparisons={k:pair(rows,*k) for k in ('SA','SB','SH','SF','AH','AF','BF','HF')})
    if needs or persistent:
        from need_stats import FIELDS, PEAK, STREAM
        totals = {}
        for key in ('NPR' if persistent else 'NP'):
            work = [s for k,t,s in rows if k==key]
            totals[key] = {name:sum(s[name] for s in work) for name in FIELDS}
            totals[key].update({name:max(s[name] for s in work) for name in PEAK})
            if key=='R':
                totals[key].update({name:sum(s[name] for s in work) for name in STREAM})
                totals[key]['peak_serial']=max(s['peak_serial'] for s in work)
        pairs = ('SN','SP','NP','SR','NR','PR') if persistent else ('SN','SP','NP')
        return dict(timings=[(k,t) for k,t,_ in rows], transfer=transfer,
                    comparisons={k:pair(rows,*k) for k in pairs}, work=totals)
    pairs = ('SG','SD','SJ','GJ','DJ') if changes else ('SC','SG','SA','SX','CG','AX','GX')
    measured = ('G','D','J') if changes else ('C','G','X')
    return dict(timings=[(k,t) for k,t,_ in rows],
                comparisons={k: pair(rows,*k) for k in pairs},
                work={k: aggregate([s for arm,t,s in rows if arm==k]) for k in measured})


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('manifest', type=Path)
    parser.add_argument('base', type=Path)
    parser.add_argument('--changes', action='store_true')
    parser.add_argument('--needs', action='store_true')
    parser.add_argument('--persistent', action='store_true')
    parser.add_argument('--phases', action='store_true')
    parser.add_argument('runs', type=Path, nargs='+')
    args = parser.parse_args()
    try:
        builds = json.loads(args.manifest.read_text(encoding='utf-8-sig'))
        result = evaluate(builds, args.base, args.runs, changes=args.changes,
                          needs=args.needs, persistent=args.persistent, phases=args.phases)
        print(json.dumps(result, indent=2))
    except (TypeError, KeyError, ValueError, OSError) as exc:
        parser.exit(2, f'Invalid resident comparison: {exc}\n')
