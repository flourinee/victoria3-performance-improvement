"""Task 121. Population rows, component values and actual writes are different units."""
from live_stats import bounds

COUNT = ('setup ranges states omitted packs rows values waves wide waits timeouts pack_ns driver_ns '
         'wait_ns bytes_in bytes_out stale seen prefix vectors classified selected rounded invalid '
         'checked mismatch').split()
HIGH = ('peak', 'state_peak')
MASK = ('candidates trimmed zero repair helpers parallel directory_ns dense_in dense_out').split()
BANK = 'cached patched reused retained skipped_jobs growth device_peak alloc_failed'.split()
NARROW = ['saved_in', 'saved_out']
RANGES = 'delta_words run_count spans type_hits read_rows suffix_rows qual_changed'.split()
IDENTITY = ('pid', 'mode', 'mask', 'ordinal', 'uses_mapping', 'luid', 'active', 'fail', 'ms')


def parse(line, meta, mode):
    items = [pair.split('=', 1) for pair in line.split()]
    p = {k: int(v) for k, v in items}
    expected = set(COUNT).union(HIGH, IDENTITY, MASK if mode >= 29 else ())
    if mode >= 29 and 'sent_states' in p:
        expected.add('sent_states')
        if 'device_peak' in p:
            expected.update(BANK)
            if 'saved_in' in p:
                expected.update(NARROW)
                if "run_count" in p:
                    expected.update(RANGES)
    if (len(items) != len(p) or set(p) != expected
            or min(p.values()) < 0 or p['pid'] != meta['pid'] or p['mode'] != mode
            or p['mask'] != 4 or p['ordinal'] != meta['upstream_device'] or p['active'] not in (0, 1)
            or p['uses_mapping'] not in (0, 1) or p['fail'] or p['mismatch']
            or (meta.get('upstream_copy') and p['uses_mapping'])
            or (mode in (25, 29) and p['prefix']) or (mode not in (25, 29) and p['checked'])
            or (mode in (26, 28, 30) and (p['luid'] or p['waves'] or p['uses_mapping']))
            or (mode == 28 and (p['prefix'] or p['rows'] or p['rounded']))):
        raise ValueError('Invalid task 121 receipt or native mismatch')
    return p


def evidence(folder, meta, mode):
    start, end = bounds(folder, meta)
    origin = int((folder/'clock_ms.txt').read_text(encoding='ascii'))
    points = []
    prev = None
    counters = COUNT + (MASK if mode >= 29 else [])
    for line in (folder/'engine.csv.upstream').read_text(encoding='ascii').splitlines():
        p = parse(line, meta, mode)
        if not prev and 'sent_states' in p:
            counters = counters + ['sent_states'] + (BANK if 'device_peak' in p else [])
            if 'saved_in' in p:
                counters += NARROW
                if "run_count" in p:
                    counters += RANGES
        if prev and (p.keys() != prev.keys() or p['ms'] < prev['ms'] or
                     any(p[k] < prev[k] for k in (*counters, *HIGH))):
            raise ValueError('Decreasing task 121 counters')
        prev = p
        if start*1000 <= p['ms']-origin <= end*1000 and (mode < 29 or settled(p, mode)):
            points.append(p)
    if len(points) < 2 or points[0]['ms'] == points[-1]['ms']:
        raise ValueError('Insufficient task 121 samples')
    a, b = points[0], points[-1]
    if any(not p['active'] or p['luid'] != a['luid'] or
           p['uses_mapping'] != a['uses_mapping'] for p in points):
        raise ValueError('Inconsistent task 121 device')
    out = {k: b[k]-a[k] for k in counters}
    if 'device_peak' in b:
        out['device_peak'] = b['device_peak']
    out.update(duration_ms=b['ms']-a['ms'], samples=len(points), ordinal=b['ordinal'],
               uses_mapping=b['uses_mapping'], luid=f"{b['luid']:016x}",
               process_peak_rows=prev['peak'], process_peak_state=prev['state_peak'])
    if (not out['states'] or not out['classified'] or out['stale']
            or out['prefix'] + out['checked'] > out['seen'] or out['rounded'] > out['selected']
            or out['selected'] > out['classified'] or out['wide'] > out['waves']
            or (mode in (25, 27, 29, 31) and (not out['waves'] or not b['luid']))
            or (mode != 28 and (not out['packs'] or not out['rows']
                                or not out['checked' if mode in (25, 29) else 'prefix']))):
        raise ValueError('Missing or inconsistent task 121 work')
    if mode >= 29 and (not settled(prev, mode) or not settled(out, mode)
                      or out['repair'] + out['rounded'] > out['selected']
                      or out['helpers'] < out['packs'] or out['parallel'] > out['packs']
                      or out['checked'] + out['prefix'] > out['rows']):
        raise ValueError('Incomplete or inconsistent masked population batch')
    return out


def settled(p, mode):
    # Reject partial counter snapshots while the last chunk publishes
    # the directory or the simulation is still consuming the rows.
    if (p['values'] + p['trimmed'] + p['zero'] != p['candidates']
            or p['rows'] > p['seen']):
        return False
    if 'run_count' in p:
        if (p['read_rows'] < p['rows'] or p['spans'] > p['read_rows']
                or p['type_hits'] > p['read_rows']-p['spans'] or p['suffix_rows'] > p['rows']
                or not 0 <= p['qual_changed'] <= min(p['values'], p['delta_words'])
                or p['delta_words'] > 3*p['rows']+p['values']):
            return False
        if mode == 30 and p['run_count']:
            return False
    if mode == 30:
        return not (p['waves'] or p['bytes_in'] or p['bytes_out'] or p.get('sent_states', 0)
                    or any(p.get(k) for k in BANK + NARROW if k != 'alloc_failed'))
    if 'device_peak' in p:
        # Full columns are either patched or retained. Prefix and qualification
        # outputs are counted separately from input storage and the job list.
        saved_in, saved_out = (p.get(k, 0) for k in NARROW)
        descriptor = 72 if 'run_count' in p else 40
        if 'run_count' in p and not 0 <= p['run_count'] <= p['delta_words'] <= p['patched']:
            return False
        return (p['waves'] + p['cached'] == p['packs']
                and 2*saved_in <= p['patched']
                and 2*saved_out <= 4*p['rows'] + p['values'] - p['retained']
                and p['waves'] <= p['sent_states'] <= p['rows']
                and p['skipped_jobs'] + p['sent_states'] <= p['rows']
                and p['patched'] + p['reused'] == 3*p['rows'] + p['values']
                and p['bytes_in'] == descriptor*p['sent_states'] + 8*(p['patched']+p.get('run_count', 0)-saved_in)
                and p['bytes_out'] + 8*(p['retained']+saved_out) == 8*(4*p['rows'] + p['values'])
                and (not p['waves'] or p['device_peak'] > 0))
    if 'sent_states' in p:
        if not p['waves'] <= p['sent_states'] <= 2048*p['waves']:
            return False
        directory = 12*(p['waves'] + p['sent_states'])
    else:
        directory = p['waves'] * 24592  # fixed-directory captures from earlier builds
    return (p['waves'] == p['packs'] and
            p['bytes_in'] == directory + (3*p['rows'] + p['values']) * 8 and
            p['bytes_out'] == (4*p['rows'] + p['values']) * 8)
