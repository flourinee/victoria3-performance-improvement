"""Summarize measured, per-game VRAM and market telemetry without timing shadow trials."""
import argparse
import csv
import json
from pathlib import Path
import sys

import compare
import live_stats
import vram


def collect(folder):
    meta = json.loads((folder/'run.json').read_text(encoding='utf8'))
    if (not meta.get('custom_save') or not meta.get('vram_stats') or
            meta.get('cuda_capture') or meta.get('exit_code') != 0):
        raise ValueError('Expected an isolated VRAM run with complete inputs')
    stats, errors = compare.inspect_run(folder, meta)
    if not stats.get('renderer') or stats['mods'] or not stats['workers']:
        raise ValueError('Missing rendered, no-Mod run evidence')
    start, end = live_stats.bounds(folder, meta)
    live = live_stats.inspect(folder, meta)
    shadow = str(meta.get('live_market')).endswith('verify')
    label = meta.get('live_market') or ('tuned' if meta['allocator'] else 'base')
    population = {f'{key}_{field}': live.get('population', {}).get(key, {}).get(field, '')
                  for key in live_stats.JOBS for field in live_stats.JOB_COUNTERS}
    data = vram.summary(folder,start,end,meta['adapters'])
    if not all(row['complete'] for row in data):
        raise ValueError('Incomplete memory counter coverage')
    if live and not label.endswith('cpu') and not any(
            row['adapter'] == live['device'] and row['dedicated_peak'] for row in data):
        raise ValueError('No dedicated CUDA memory observed for selected adapter')
    # Do not add independent adapter peaks: they need not be simultaneous.
    for row in data:
        def mib(field):
            return '' if row[field] is None else round(row[field]/1048576, 3)
        yield dict(run=folder.name, mode=label, seconds='' if shadow else stats['seconds'],
                   adapter=row['adapter'], luid=row['luid'], node=row['node'],
                   load_peak_mib=mib('preload_peak'), timed_median_mib=mib('dedicated_median'),
                   timed_peak_mib=mib('dedicated_peak'), whole_peak_mib=mib('whole_peak'),
                   shared_peak_mib=mib('shared_peak'), samples=row['samples'],
                   max_gap_s=row['max_gap_s'], requests=live.get('requests',''),
                   applied=live.get('applied',''), verified=live.get('shadow',''),
                   published=live.get('published',''), batches=live.get('batches',''),
                   cold_cpu=live.get('cold',''), h2d_bytes=live.get('h2d',''),
                   d2h_bytes=live.get('d2h',''), bytes_source=live.get('transfer_source',''),
                   mean_batch=round(live['mean_batch'],2) if live.get('mean_batch') else '',
                   state=stats['simulation_sha256'], errors=sum(errors.values()),
                   pop_jobs=live.get('pop_jobs', 0), **population)


if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('runs', type=Path, nargs='+')
    args=parser.parse_args()
    try:
        rows=[row for folder in args.runs for row in collect(folder)]
        writer=csv.DictWriter(sys.stdout,fieldnames=rows[0].keys(),lineterminator='\n')
        writer.writeheader()
        writer.writerows(rows)
    except (ValueError, OSError, KeyError, TypeError, IndexError) as exc:
        parser.exit(1,f'Invalid benchmark: {exc}\n')
