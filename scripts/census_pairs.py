"""Compact reports for a fixed CPU/GPU game crossover. Never promote a failed control."""
import argparse
import json
from pathlib import Path
from statistics import median

import census_compare
import compare
import compare_patches
from v3 import digest

ARMS = {None: 'A', 'census-mask-cpu': 'B', 'census-mask-gpu': 'C'}
LABEL = {'A': 'default_cpu', 'B': 'same_algorithm_cpu', 'C': 'cuda'}
IDENTITY = ('save_sha256', 'content_sha256', 'settings_sha256', 'mods_sha256', 'exe_sha256',
            'command', 'start', 'end', 'checkpoint', 'days')
ENVIRONMENT = ('mods', 'renderer', 'workers', 'dlc', 'mounted_dlc')
WORK = ('seen', 'checked', 'prefix', 'repair', 'rounded', 'timeouts', 'omitted', 'invalid',
        'spans', 'type_hits', 'read_rows', 'delta_words', 'suffix_rows', 'qual_changed',
        'packs', 'sent_states', 'run_count', 'patched', 'reused', 'retained',
        'bytes_in', 'bytes_out', 'pack_ns', 'driver_ns', 'alloc_failed')


def summarize(rows):
    order = ''.join(r['arm'] for r in rows)
    if order not in (census_compare.ORDER, 'BCCBCBBC'):
        raise ValueError('Require ABCCBA CBAABC or BCCB CBBC, with no retries or substitutions')
    groups = {}
    for key in sorted(set(order)):
        arm = [row for row in rows if row['arm'] == key]
        ns = [row['elapsed_ns'] for row in arm]
        report = groups[LABEL[key]] = dict(seconds=[t/1e9 for t in ns], median_s=median(ns)/1e9)
        if key != 'A':
            totals = {k:sum(row['work'].get(k, 0) for row in arm) for k in WORK}
            if not totals['seen'] or not totals['packs'] or not totals['prefix']:
                raise ValueError('No observed CPU/GPU publication')
            report.update(work=totals, delivered=totals['prefix']/totals['seen'],
                          pack_ms_per_wave=totals['pack_ns']/1e6/totals['packs'],
                          service_ms_per_wave=totals['driver_ns']/1e6/totals['packs'])
    problems = [{'run':i+1, **r['issues']} for i,r in enumerate(rows) if r['issues']]
    contrast = {}
    for baseline in ('B', 'A'):
        if baseline not in order:
            continue
        match = census_compare.compare_times(rows, baseline, 'C')
        contrast[LABEL[baseline]] = dict(ratios=match['ratios'], wins=match['wins'],
                                         median=match['median'], abba=match['abba'], baab=match['baab'])
    return dict(order=order, comparable=not problems, problems=problems, groups=groups,
                gpu_vs=contrast, use='timing_only' if problems else 'paired_screen')


def read_meta(folder):
    m=json.loads((folder/'run.json').read_text(encoding='utf8'))
    if m.get('failure') or m.get('exit_code') != 0 or m.get('days') != 120 or not m.get('custom_save'):
        raise ValueError('Incomplete game process')
    return m


def evaluate(base, runs):
    ref = read_meta(base)
    if ref['profile'] != 'base' or ref['files_verified'] or ref.get('session_active'):
        raise ValueError('Expected unpatched reference')
    control, errors = compare.inspect_run(base, ref)
    rows, seen = [], set()
    fixed, last = None, -1
    for folder in runs:
        m = read_meta(folder)
        arm = ARMS[m.get('upstream')]
        if (m['profile'] != 'tuned' or not m['files_verified'] or not m.get('session_active')
                or not m.get('render_on_cuda') or m.get('ai_schedule')
                or any(k in m for k in ('ordered_batch','live_market','post_study','scope_study','producer_window'))
                or any(ref[k] != m[k] for k in IDENTITY)):
            raise ValueError('Changed conditions or unrelated experiment')
        stats, issues = compare.inspect_run(folder, m)
        card=m['adapter_check']
        identity=(m['files_verified'],compare.conditions(m),card['render_luid'],card['board']['driver'],
                  card['board']['pci'],m.get('upstream_device',card['ordinal']))
        if fixed is None:
            fixed=identity
        if (fixed!=identity or any(stats[k]!=control[k] for k in ENVIRONMENT)
                or not stats['workers'] or stats['renderer']!='DX11'):
            raise ValueError('Different build, renderer, workers, playset, DLC or adapter')
        clock=int((folder/'clock_ms.txt').read_text())
        trace=digest(folder/'ticks.csv')
        if clock<=last or trace in seen:
            raise ValueError('Repeated measurement or non-chronological sequence')
        last=clock
        seen.add(trace)
        timing=compare_patches.window_times(folder,stats)
        work=m.get('upstream_metrics',{})
        if arm!='A' and ('run_count' not in work or m['upstream_mask']!=4 or
                         work['checked'] or work['mismatch']):
            raise ValueError('Missing production evidence')
        if arm=='C' and (not m['upstream_copy'] or work['uses_mapping'] or
                         work['luid']!=card['render_luid'] or not work['waves']):
            raise ValueError('Expected actual same-adapter CUDA copy')
        problem={}
        if timing['intervals']['coalesced']:
            problem['coalesced']=True
        if issues!=errors:
            problem.update(added=sum((issues-errors).values()), removed=sum((errors-issues).values()))
        if any(stats[k]!=control[k] for k in ('state_sha256','simulation_sha256')):
            problem['checkpoint']=True
        rows.append(dict(arm=arm,elapsed_ns=timing['elapsed_ns'],issues=problem,work=work))
    return summarize(rows)


def brief(report):
    lines = [f"{report['use']}  order={report['order']}  flagged={len(report['problems'])}"]
    for name, arm in report['groups'].items():
        line = f"{name}  median={arm['median_s']:.3f}s"
        if 'work' in arm:
            work = arm['work']
            line += (f"  delivered={arm['delivered']:.2%}  timeouts={work['timeouts']}"
                     f"  pack={arm['pack_ms_per_wave']:.3f}ms  service={arm['service_ms_per_wave']:.3f}ms")
        lines.append(line)
    for name, ratio in report['gpu_vs'].items():
        lines.append(f"GPU vs {name}  change={ratio['median']-1:+.2%}  wins={ratio['wins']}/4"
                     f"  ABBA={ratio['abba']:.5f}x  BAAB={ratio['baab']:.5f}x")
    return '\n'.join(lines)


if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--brief', action='store_true', help='Print only aggregate timings, coverage and verdict')
    parser.add_argument('base',type=Path)
    parser.add_argument('runs',type=Path,nargs='+')
    options=parser.parse_args()
    try:
        result=evaluate(options.base,options.runs)
    except (OSError, KeyError, ValueError, TypeError) as exc:
        parser.exit(2, f'Invalid crossover: {exc}\n')
    print(brief(result) if options.brief else json.dumps(result, indent=2))
    if not result['comparable']:
        raise SystemExit(1)
