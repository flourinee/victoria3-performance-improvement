"""Read only the declared market backend's in-window evidence."""
import datetime as dt

PIPE_MODES = tuple(f'{kind}-{suffix}' for kind in ('pipe', 'graph', 'auto')
                   for suffix in ('gpu', 'verify'))
MODES = ('cpu', 'gpu', 'verify', 'full-cpu', 'full-gpu', 'full-verify') + PIPE_MODES
PIPE_COUNTERS = ('refs', 'updates', 'graphs', 'replays', 'cpu_items', 'cpu_batches',
                 'cpu_us', 'device_hits', 'submit_us')
JOBS = ('qual', 'mig', 'pol')
JOB_COUNTERS = ('calls', 'submitted', 'published', 'hits', 'verified', 'applied', 'launches', 'us')
COUNTERS = ('requests', 'misses', 'matches', 'shadow', 'applied', 'busy', 'waiting',
            'submitted', 'bypass', 'stale', 'zero', 'rows', 'changed', 'collisions',
            'batches', 'items', 'published', 'total_us', 'checked', 'mismatch', 'rejected')


def validate_jobs(mode, mask):
    if (type(mask) is not int or not 0 <= mask <= 7 or
            (mask and mode not in ('full-verify', 'full-gpu'))):
        raise ValueError('Invalid population jobs for this backend')


def job_deltas(points, mode, mask):
    selected = {key for bit, key in enumerate(JOBS) if mask & (1 << bit)}
    if any(set(row).intersection(JOBS) != selected for row in points):
        raise ValueError('Population jobs differ from declared mask')
    jobs = {}
    for key in JOBS:
        if key not in selected:
            continue
        series = [tuple(map(int, p[key].split(','))) for p in points]
        if (any(len(row) != len(JOB_COUNTERS) or min(row) < 0 for row in series) or
                any(x > y for a, b in zip(series, series[1:]) for x, y in zip(a, b))):
            raise ValueError('Invalid population counters')
        forbidden = 'applied' if mode.endswith('verify') else 'verified'
        if series[-1][JOB_COUNTERS.index(forbidden)]:
            raise ValueError('Population shadow and consumption cannot overlap')
        # Sampling is concurrent. A result can be submitted before the window
        # and applied inside it. Keep zero-hit jobs visible as negative evidence.
        jobs[key] = dict(zip(JOB_COUNTERS, (b-a for a,b in zip(series[0], series[-1]))))
    return jobs


def bounds(folder, meta):
    start, end = (dt.datetime.fromisoformat(meta[k]) for k in ('start', 'end'))
    selected = {}
    for line in (folder/'ticks.csv').read_text(encoding='utf-8').splitlines():
        if 'Processing Tick:' in line:
            date = dt.datetime(*map(int, line.split()[-1].split('.')))
            if date in (start, end):
                selected[date] = float(line.partition(',')[0])
    return selected[start], selected[end]


def inspect(folder, meta):
    source = folder/'engine.csv.live'
    mask = meta.get('pop_jobs', 0)
    validate_jobs(meta.get('live_market'), mask)
    if not meta.get('live_market'):
        if source.exists():
            raise ValueError('Undeclared market backend')
        return {}
    mode = meta['live_market']
    if mode not in MODES or not meta.get('custom_save') or meta.get('profile') != 'tuned':
        raise ValueError('Unexpected market mode')
    first, last = bounds(folder, meta)
    epoch = int((folder/'clock_ms.txt').read_text())
    points = []
    for line in source.read_text(encoding='ascii').splitlines():
        row = dict(x.split('=', 1) for x in line.split())
        if (row['mode'] != mode or int(row['pid']) != meta['pid'] or
                int(row['device']) != meta['market_device'] or int(row['error']) or int(row['mismatch'])):
            raise ValueError('Live market mismatch, driver failure or invalid run identity')
        stamp = (int(row['ms'])-epoch)/1000
        if first <= stamp <= last:
            if row['active'] != '1':
                raise ValueError('Backend inactive in measurement window')
            # engine.cpp samples extra counters for the 10 s A* check and
            # again for engine.csv, sometimes in the same clock quantum.
            if not points or row != points[-1]:
                points.append(row)
    if len(points) < 2 or points[0]['ms'] == points[-1]['ms'] or len({p['generation'] for p in points}) != 1:
        raise ValueError('Missing live measurements or changed generation')
    for a,b in zip(points,points[1:]):
        if int(a['ms']) > int(b['ms']) or any(int(a[k]) > int(b[k]) for k in COUNTERS):
            raise ValueError('Inconsistent backend counters')
    d = {k:int(points[-1][k])-int(points[0][k]) for k in COUNTERS}
    if mode in PIPE_MODES:
        if any(not set(PIPE_COUNTERS + ('peak', 'h2d', 'd2h', 'cold')) <= row.keys()
               for row in points):
            raise ValueError('Missing pipeline evidence')
        if any(not 0 <= int(row['peak']) <= 3 or any(int(row[k]) < 0 for k in PIPE_COUNTERS)
               for row in points):
            raise ValueError('Invalid pipeline dimensions')
        if any(int(a[k]) > int(b[k]) for a, b in zip(points, points[1:])
               for k in PIPE_COUNTERS + ('peak',)):
            raise ValueError('Nonmonotonic pipeline counters')
        d.update({k: int(points[-1][k])-int(points[0][k]) for k in PIPE_COUNTERS})
        d['peak_flight'] = int(points[-1]['peak'])
        if not d['refs'] or not d['peak_flight'] or not d['device_hits']:
            raise ValueError('No live device reuse in pipeline window')
        if mode.startswith('pipe-'):
            if int(points[-1]['graphs']) or int(points[-1]['replays']):
                raise ValueError('Unexpected graph launches')
        elif not d['replays'] or not int(points[-1]['graphs']):
            raise ValueError('Missing graph replay')
        if not mode.startswith('auto-') and int(points[-1]['cpu_items']):
            raise ValueError('Unexpected CPU scheduling')
    jobs = job_deltas(points, mode, mask)
    if mask:
        d.update(pop_jobs=mask, population=jobs)
    extra = ('h2d','d2h','cold')
    if any(key in row for row in points for key in extra):
        if any(key not in row for row in points for key in extra):
            raise ValueError('Incomplete transfer counters')
        if any(int(a[k]) > int(b[k]) for a,b in zip(points,points[1:]) for k in extra):
            raise ValueError('Invalid transfer counter order')
        d.update({k:int(points[-1][k])-int(points[0][k]) for k in extra})
        if not mode.endswith('cpu') and (d['h2d'] <= 0 or d['d2h'] <= 0):
            raise ValueError('Missing CUDA transfer counters')
        if mode.endswith('cpu') and (d['h2d'] or d['d2h']):
            raise ValueError('Unexpected CPU control transfer')
        d['transfer_source'] = 'observed'
    elif not mode.endswith('cpu'):
        # V1 transferred complete structs even when fewer than 16 rows were active.
        d.update(h2d=d['items']*912, d2h=d['items']*800, transfer_source='legacy-fixed')
    else:
        d.update(h2d=0,d2h=0,transfer_source='cpu')
    if (int(points[0]['ms'])-epoch-first*1000 > 2200 or
            last*1000+epoch-int(points[-1]['ms']) > 2200 or
            any(int(b['ms'])-int(a['ms']) > 2200 for a,b in zip(points,points[1:]))):
        raise ValueError('Sparse live sampling')
    if not d['requests'] or not d['matches']:
        raise ValueError('No matched requests in timed window')
    if mode.endswith('verify'):
        if d['applied'] or not d['shadow']:
            raise ValueError('Invalid shadow results')
    elif not d['applied'] or d['shadow']:
        raise ValueError('No live results applied')
    if not mode.endswith('cpu') and not (d['checked'] and d['batches'] and d['published']):
        raise ValueError('No CUDA completions in timed window')
    if mode.endswith('cpu') and (d['published'] or d['batches']):
        raise ValueError('Unexpected device activity in CPU control')
    d.update(backend=mode, device=meta['market_device'], samples=len(points),
             span_ms=int(points[-1]['ms'])-int(points[0]['ms']),
             hit_fraction=d['matches']/d['requests'],
             mean_batch=d['items']/d['batches'] if d['batches'] else None)
    return d
