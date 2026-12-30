"""Validate task 21 publications, including the device-only final vector layout."""
from live_stats import bounds

HEADER = 'ms pid mode mask ordinal luid active fail mapped'.split()
FIELDS = ('calls empty invalid busy stale timeouts mismatch checked applied fallback '
          'rows terms items columns launches combined submitted upload download '
          'pack_ns service_ns wait_ns').split()
PEAK = 'peak_rows peak_terms peak_states'.split()
STREAM = 'posted repeated ready_at_return late_cpu flight_ns'.split()


def parse(line, meta, mode):
    parts = [field.split('=', 1) for field in line.split()]
    x = {k:int(v) for k,v in parts}
    fields = HEADER + FIELDS + PEAK
    if mode >= 42:
        fields = fields + STREAM + ['peak_serial']
    if (len(parts) != len(x) or set(x) != set(fields)
            or min(x.values()) < 0 or x['pid'] != meta['pid'] or x['mode'] != mode
            or x['ordinal'] != meta['upstream_device'] or x['mask'] != 1 or x['fail']
            or x['mapped'] > 1 or x['active'] > 1 or x['mismatch'] or x['stale']
            or (meta.get('upstream_copy') and x['mapped'])
            or x['applied' if mode in (39,42) else 'checked']):
        raise ValueError('Invalid state demand trial or numerical mismatch')
    if mode == 40 and any(x[k] for k in ['mapped','luid','launches','combined','submitted',
                                         'upload','download','wait_ns','timeouts',*PEAK]):
        raise ValueError('Unexpected device metrics on CPU')
    return x


def complete(x, mode):
    # In-flight scopes have not published. A late reply may account for
    # extra traffic, never extra writes to the game.
    delivered = x['checked'] + x['applied']
    if (x['calls'] != delivered + x['fallback'] or x['items'] > x['terms']
            or x['fallback'] != x['empty'] + x['invalid'] + x['busy'] + x['timeouts']):
        return False
    if mode == 40:
        return True
    if mode >= 42:
        # Ticket and completion headers are control traffic. Here we measure
        # copies of the numeric payload and the final vector only.
        n = x['posted']
        return (n == x['submitted'] == delivered + x['timeouts']
                and x['ready_at_return'] <= delivered and x['repeated'] <= delivered
                and x['late_cpu'] == (x['timeouts'] if mode == 43 else 0)
                and x['upload'] == 40*n + 40*x['rows'] + 16*x['items']
                and 8*(x['columns']-128*x['timeouts']) <= x['download'] <= 8*x['columns']
                and x['download'] % 8 == 0)
    size = 32*48*x['launches'] + 40*x['rows'] + 16*x['items']
    if x['timeouts']:
        return (delivered <= x['submitted'] <= delivered + x['timeouts']
                and x['download'] >= 8*x['columns'] and x['upload'] >= size)
    return (delivered == x['submitted'] and x['download'] == 8*x['columns']
            and x['upload'] == size)


def evidence(folder, meta, mode):
    fields = FIELDS + (STREAM if mode >= 42 else [])
    peaks = PEAK + (['peak_serial'] if mode >= 42 else [])
    start, end = bounds(folder, meta)
    origin = int((folder/'clock_ms.txt').read_text())
    samples = []
    previous = None
    for line in (folder/'engine.csv.upstream').read_text('ascii').splitlines():
        x = parse(line, meta, mode)
        if previous and any(x[k] < previous[k] for k in ['ms',*fields,*peaks]):
            raise ValueError('Task 21 counter regression')
        previous = x
        if not start*1000 <= x['ms']-origin <= end*1000:
            continue
        if not x['active'] or (samples and any(x[k]!=samples[0][k] for k in ('mapped','luid'))):
            raise ValueError('Task 21 backend changed during replay')
        if complete(x, mode):
            samples.append(x)
    if len(samples)<2 or samples[-1]['ms']<=samples[0]['ms']:
        raise ValueError('Insufficient completed task 21 samples')
    a,b = samples[0],samples[-1]
    out = {k:b[k]-a[k] for k in fields}
    out.update({k:b[k] for k in peaks})
    out.update(ordinal=b['ordinal'], luid=f"{b['luid']:016x}", uses_mapping=b['mapped'],
               samples=len(samples), duration_ms=b['ms']-a['ms'])
    used = out['applied'] + out['checked']
    requests = out.get('posted',used)
    if (not used or not out['terms'] or not out['items'] or not out['pack_ns']
            or not out['service_ns'] or not requests <= out['rows'] <= requests*512
            or not requests <= out['columns'] <= requests*128 or out['items'] > out['terms']
            or (mode >= 42 and (not b['luid'] or not b['mapped'] or not out['launches']
                or not 0 < out['repeated'] <= used or out['peak_serial'] < 2
                or out['combined'] or out['peak_states'] or out['ready_at_return'] > used
                or out['flight_ns'] < out['wait_ns']))
            or (mode in (39,41) and (not b['luid'] or not out['launches'] or
                not 1 <= out['peak_states'] <= 32 or out['combined'] > out['launches'] or
                not out['launches'] <= out['submitted'] <= 32*out['launches']))):
        raise ValueError('Missing task 21 production or submission')
    return out
