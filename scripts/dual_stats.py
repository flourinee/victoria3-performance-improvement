"""Dual simulation chains. Count work in the common interior clock window only."""

TASKS = {'t21': 1, 't22': 1, 't121': 4, 't122': 4}
FIELDS = ('calls unknown total eligible checked submitted g0 g1 host late reused verified '
          'mismatch pack_ns wait_ns use_ns native_ns probe busy').split()
GLOBAL = 'waves grouped large input output stale'.split()
HIST = ('w0', 'w1', 'w2', 'w3')
LIMIT_US = (1, 2, 4, 8, 16, 32, 50, 64, 128, 256, 512, 1000, 2000, 4000, 8000, None)


def upper(hist, percent):
    needed = (sum(hist) * percent + 99) // 100
    if not needed:
        return None
    for n, limit in zip(hist, LIMIT_US, strict=True):
        needed -= n
        if needed <= 0:
            return limit


def parse(line, meta, mode):
    pairs = [x.split('=', 1) for x in line.split()]
    d = dict(pairs)
    if len(pairs) != len(d):
        raise ValueError('Duplicate dual field')
    row = {k: int(v) for k, v in d.items() if k not in TASKS and k != 'cuts' and k not in HIST}
    if any(k in d for k in HIST):
        for k in HIST:
            row[k] = list(map(int, d[k].split(',')))
            if len(row[k]) != len(LIMIT_US) + 1 or min(row[k]) < 0:
                raise ValueError('Invalid wait histogram')
    if (row['mode'] != mode or row['pid'] != meta['pid'] or row['mask'] != meta['upstream_mask']
            or row['ordinal'] != meta.get('upstream_device', 0) or row['fail']
            or row['uses_mapping'] not in (0, 1) or (meta.get('upstream_copy') and row['uses_mapping'])
            or row['active'] != 1 or any(v < 0 for k, v in row.items() if k != 'driver' and k not in HIST)):
        raise ValueError('Invalid dual configuration or hook failure')
    row['cuts'] = list(map(int, d['cuts'].split(',')))
    if len(row['cuts']) != 14 or min(row['cuts']) < 0:
        raise ValueError('Invalid dual range counters')
    for task, bit in TASKS.items():
        c = dict(zip(FIELDS, map(int, d[task].split(',')), strict=True))
        if (min(c.values()) < 0 or c['mismatch'] or (not row['mask'] & bit and any(c.values()))
                or (mode in (18, 20) and (c['g0'] or c['g1'] or c['host'] or c['reused']))
                or (mode < 20 and (c['submitted'] or c['g0'] or c['g1'] or c['verified']))
                or (task in ('t21', 't121') and c['reused'])):
            raise ValueError('Invalid dual work or numerical mismatch')
        row[task] = c
    return row


def settled(row, mode):
    # A cumulative sample taken during a launch can charge submission to one
    # window and adoption to the next. Use common settled endpoints only.
    if HIST[0] not in row:
        return True
    for task in TASKS:
        c = row[task]
        if mode in (18, 19) and c['eligible'] != c['checked'] + c['host']:
            return False
        if mode >= 20 and mode != 22:
            if c['submitted'] != c['verified'] + c['g0'] + c['g1'] + c['late']:
                return False
    return True


def evidence(folder, meta, mode):
    from live_stats import bounds
    start, end = bounds(folder, meta)
    origin = int((folder / 'clock_ms.txt').read_text(encoding='ascii'))
    points = []
    last = None
    for line in (folder / 'engine.csv.upstream').read_text(encoding='ascii').splitlines():
        row = parse(line, meta, mode)
        if last and (row['ms'] < last['ms'] or any(row[k] < last[k] for k in GLOBAL)
                     or any(row[t][f] < last[t][f] for t in TASKS for f in FIELDS)
                     or any(a < b for a, b in zip(row['cuts'], last['cuts']))):
            raise ValueError('Dual trace counters went backwards')
        if start * 1000 <= row['ms'] - origin <= end * 1000 and settled(row, mode):
            points.append(row)
        last = row
    if len(points) < 2 or points[-1]['ms'] <= points[0]['ms']:
        raise ValueError('Insufficient dual samples')
    a, b = points[0], points[-1]
    out = {k: b[k] - a[k] for k in GLOBAL}
    out.update(duration_ms=b['ms'] - a['ms'], samples=len(points), ordinal=b['ordinal'],
               uses_mapping=b['uses_mapping'], luid=f"{b['luid']:016x}", driver=last['driver'],
               cuts=[x - y for x, y in zip(b['cuts'], a['cuts'])])
    if out['stale'] or any(p['luid'] != b['luid'] or p['uses_mapping'] != b['uses_mapping'] for p in points):
        raise ValueError('Session or device changed in the measurement window')
    if mode >= 20 and mode != 22 and (not b['luid'] or last['driver']):
        raise ValueError('Missing CUDA device or driver failure')
    for i, (task, bit) in enumerate(TASKS.items()):
        c = out[task] = {k: b[task][k] - a[task][k] for k in FIELDS}
        key = HIST[i]
        if key in b:
            hist = [x - y for x, y in zip(b[key][1:], a[key][1:])]
            if min(hist) < 0:
                raise ValueError('Wait histogram went backwards')
            c.update(wait_p95_us=upper(hist, 95), wait_p99_us=upper(hist, 99),
                     process_peak_ns=last[key][0], wait_hist=hist)
        if not b['mask'] & bit:
            continue
        gpu = c['g0'] + c['g1']
        if (not c['total'] or (not c['eligible'] and mode != 22) or c['reused'] > gpu
                or gpu > c['submitted']
                or (mode in (18, 20) and not c['checked'])
                or (mode == 19 and not c['host']) or (mode == 20 and not c['verified'])):
            raise ValueError('Incomplete dual work evidence for ' + task)
    return out
