"""Compare depth/stream pairs on a single pinned ordered GPU build."""

import argparse
import json
from pathlib import Path
import statistics

import compare_patches as patches
from benchmark_install import _file_hash


def sweep(builds, folders):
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
        rows.append(dict(depth=meta['ordered_depth'], streams=meta['ordered_streams'],
                         elapsed_ns=stats['elapsed_ns'], timely=w['timely'], first_timely=w['first_timely'],
                         sent_cross=w['sent_cross'], used_cross=w['used_cross'], first_cross=w['first_cross'],
                         span_ms=w['span_ms'], first_total=w['first_total'], h2d=w['h2d'],
                         late=w['late'], no_slot=w['no_slot'], conflicts=w['conflicts']))
    controls = [r for r in rows if (r['depth'], r['streams']) == (0, 3)]
    if not controls or len(controls) == len(rows):
        raise ValueError('Include depth 0 with three streams and at least one other configuration')
    base = statistics.median(r['elapsed_ns'] for r in controls)
    rate = statistics.median(r['timely'] for r in controls)
    summary = []
    for d, s in sorted({(r['depth'], r['streams']) for r in rows}):
        group = [r for r in rows if (r['depth'], r['streams']) == (d, s)]
        duration = statistics.median(r['elapsed_ns'] for r in group)
        coverage = statistics.median(r['timely'] for r in group)
        summary.append(dict(depth=d, streams=s, runs=len(group), seconds=duration/1e9, timely=coverage,
                            first_timely=statistics.median(r['first_timely'] for r in group),
                            delta_pp=100*(coverage-rate), speedup=base/duration))
    return dict(rows=rows, summary=summary, build=builds['candidate']['commit'],
                note='Screening only. Repeat shortlisted configurations in reverse order.')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('manifest', type=Path)
    p.add_argument('runs', nargs='+', type=Path)
    a = p.parse_args()
    print(json.dumps(sweep(json.loads(a.manifest.read_text(encoding='utf-8-sig')), a.runs), indent=2))
