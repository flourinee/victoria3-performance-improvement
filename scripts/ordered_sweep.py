"""Compare depth/stream pairs on a single pinned ordered GPU build."""

import argparse
import json
from pathlib import Path
import statistics

import compare_patches as patches
from benchmark_install import _file_hash


def sweep(builds, folders, *, pipelines=False):
    patches.pairing(builds['main'], builds['candidate'], builds['allow'])
    seen = set()
    rows = []
    reference = None
    for folder in folders:
        inputs, stats, errors = patches.enabled_run(folder, 'candidate', builds)
        meta = json.loads((folder/'run.json').read_text(encoding='utf8'))
        if (meta.get('ordered_batch') != 'gpu' or 'ordered_window' not in meta
                or stats['intervals']['coalesced']):
            raise ValueError('Need rendered ordered GPU runs with distinct tick measurements')
        identity = (_file_hash(folder/'engine.csv'), _file_hash(folder/'ticks.csv'))
        if identity in seen:
            raise ValueError('Duplicate measurement')
        seen.add(identity)
        signature = (inputs, stats['simulation_sha256'], stats['state_sha256'], errors)
        if reference is None:
            reference = signature
        if signature != reference:
            raise ValueError('Settings, simulation, checkpoint or errors differ')
        w = meta['ordered_window']
        phase = meta.get('ordered_pipeline', 'plain')
        if not pipelines and phase != 'plain':
            raise ValueError('Use --pipelines to compare resident stages')
        if pipelines and ('ordered_pipeline' not in meta or 'full_ready' not in w):
            raise ValueError('Missing split pipeline evidence')
        rows.append(dict(depth=meta['ordered_depth'], streams=meta['ordered_streams'], pipeline=phase,
                         full_ready=w.get('full_ready', w['timely']), warm_prices=w.get('warm_prices', 0),
                         warm_needs=w.get('warm_needs', 0), refs=w.get('refs', 0),
                         delta_only=w.get('delta_only', 0), dense=w.get('dense', 0), d2h=w.get('d2h', 0),
                         elapsed_ns=stats['elapsed_ns'], timely=w['timely'], first_timely=w['first_timely'],
                         sent_cross=w['sent_cross'], used_cross=w['used_cross'], first_cross=w['first_cross'],
                         span_ms=w['span_ms'], first_total=w['first_total'], h2d=w['h2d'],
                         late=w['late'], no_slot=w['no_slot'], conflicts=w['conflicts']))
    if pipelines and len({(r['depth'], r['streams']) for r in rows}) != 1:
        raise ValueError('Hold depth and streams constant in pipeline trials')
    controls = [r for r in rows if (r['pipeline'] == 'plain' if pipelines else
                                    (r['depth'], r['streams']) == (0, 3))]
    if not controls or len(controls) == len(rows):
        raise ValueError('Include the plain control and at least one other configuration')
    base = statistics.median(r['elapsed_ns'] for r in controls)
    rate = statistics.median(r['timely'] for r in controls)
    summary = []
    def identity(r):
        return r['depth'], r['streams'], r['pipeline']
    for d, s, p in sorted({identity(r) for r in rows}):
        group = [r for r in rows if identity(r) == (d, s, p)]
        duration = statistics.median(r['elapsed_ns'] for r in group)
        coverage = statistics.median(r['timely'] for r in group)
        summary.append(dict(depth=d, streams=s, pipeline=p, runs=len(group), seconds=duration/1e9,
                            timely=coverage, full_ready=statistics.median(r['full_ready'] for r in group),
                            first_timely=statistics.median(r['first_timely'] for r in group),
                            delta_pp=100*(coverage-rate), speedup=base/duration))
    return dict(rows=rows, summary=summary, build=builds['candidate']['commit'],
                note='Screening only. Repeat shortlisted configurations in reverse order.')


def paired(rows, order, *, pipelines=False):
    """A is the plain control. B must stay fixed for the entire series."""
    if order not in ('abba', 'baab') or not rows or len(rows) % 4:
        raise ValueError('Expected chronological four-run blocks')
    if pipelines and len({(r['depth'], r['streams']) for r in rows}) != 1:
        raise ValueError('Changing pipeline dimensions')
    a, b, ratios, deltas = 'plain' if pipelines else (0, 3), None, [], []
    for i, r in enumerate(rows):
        setting = r['pipeline'] if pipelines else (r['depth'], r['streams'])
        if order[i % 4] == 'b' and b is None:
            b = setting
        if b == a or setting != (a if order[i % 4] == 'a' else b):
            raise ValueError('Changing parameters or incorrect order in paired runs')
    for i in range(0, len(rows), 2):
        control, candidate = rows[i:i+2]
        if order[i % 4] == 'b':
            control, candidate = candidate, control
        ratios.append(control['elapsed_ns']/candidate['elapsed_ns'])
        deltas.append(100*(candidate['timely']-control['timely']))
    return dict(ratios=ratios, paired_delta_pp=deltas, speedup=statistics.median(ratios),
                delta_pp=statistics.median(deltas), order=order)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('manifest', type=Path)
    p.add_argument('runs', nargs='+', type=Path)
    p.add_argument('--paired', choices=('abba', 'baab'))
    p.add_argument('--pipelines', action='store_true', help='Compare stages at one fixed depth and stream count')
    a = p.parse_args()
    result = sweep(json.loads(a.manifest.read_text(encoding='utf-8-sig')), a.runs, pipelines=a.pipelines)
    if a.paired:
        result['paired'] = paired(result['rows'], a.paired, pipelines=a.pipelines)
    print(json.dumps(result, indent=2))
