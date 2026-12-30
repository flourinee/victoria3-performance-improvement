"""Multi-consumer resident pages. Distinguish submitted words from accepted results."""
from live_stats import bounds

FIELDS = ('population markets_seen members_seen words_seen patches pop_jobs sum_jobs blend_jobs '
          'unchanged batches launches upload download pack_ns service_ns wait_ns timeouts '
          'contention invalid stale mismatch estimates subscribed ai_reused market_reads').split()
PATHS = ('need', 'market', 'statistics', 'investment')
META = 'ms pid mode mask ordinal luid active fail'.split()
CHANGES = ('intents merged repairs seeds delta_rows delta_jobs delta_bytes delta_batches '
           'state_marks state_rows state_skip deferred blocked peak_wait_ns publish_ns').split()
HOST = (33, 37)
CHECK = (32, 36)


def parse(line, meta, mode):
    pairs = [part.split('=', 1) for part in line.split()]
    data = dict(pairs)
    fields = META + FIELDS + (CHANGES if mode >= 36 else [])
    if len(data) != len(pairs) or set(data) != set(fields).union(PATHS):
        raise ValueError('Inconsistent resident fields')
    sample = {k: int(data[k]) for k in fields}
    if (sample['pid'] != meta['pid'] or sample['mode'] != mode or sample['mask'] != 5
            or sample['ordinal'] != meta['upstream_device'] or min(sample.values()) < 0
            or sample['active'] not in (0, 1) or sample['fail'] or sample['mismatch']
            or (mode in HOST and any(sample[k] for k in ('luid','batches','launches','upload','download')))):
        raise ValueError('Resident device, process or numerical mismatch')
    for path in PATHS:
        counters = list(map(int, data[path].split(',')))
        if len(counters) != 4 or min(counters) < 0 or counters[2 if mode in CHECK else 1]:
            raise ValueError('Invalid resident publication')
        sample[path] = counters
    return sample


def evidence(folder, meta, mode):
    fields = FIELDS + (CHANGES if mode >= 36 else [])
    start, end = bounds(folder, meta)
    origin = int((folder/'clock_ms.txt').read_text())
    samples = []
    prev = None
    for line in (folder/'engine.csv.upstream').read_text(encoding='ascii').splitlines():
        row = parse(line, meta, mode)
        if prev and (row['ms'] < prev['ms'] or any(row[k] < prev[k] for k in fields)
                     or any(a < b for name in PATHS for a,b in zip(row[name],prev[name]))):
            raise ValueError('Resident counters went backwards')
        prev = row
        if start*1000 <= row['ms']-origin <= end*1000:
            if not row['active'] or (samples and row['luid'] != samples[0]['luid']):
                raise ValueError('Device changed during resident interval')
            # Cut at a fully copied packet. A report can race the service thread.
            # Fused population packets replace the ordinary header and job keys.
            packets = row['batches'] - row.get('delta_batches', 0)
            jobs = row['pop_jobs'] - row.get('delta_jobs', 0)
            upload = 16*(packets+row['patches']+jobs+row['sum_jobs']+row['blend_jobs']) + row.get('delta_bytes', 0)
            if mode not in HOST and (min(packets,jobs)<0 or row['upload'] != upload or
                    row['download'] != 8*(2*row['pop_jobs']+row['sum_jobs']+row['blend_jobs'])):
                continue
            samples.append(row)
    if len(samples) < 2 or samples[0]['ms'] >= samples[-1]['ms']:
        raise ValueError('Missing complete resident window')
    a, b = samples[0], samples[-1]
    out = {k:b[k]-a[k] for k in fields}
    if mode >= 36:
        out['peak_wait_ns'] = b['peak_wait_ns']  # Process high-water mark, not an interval delta.
        n, count = out['delta_jobs'], out['delta_batches']
        if (not count or not out['intents'] or not out['state_marks'] or not out['deferred']
                or n < count or n > out['delta_rows'] or n > out['pop_jobs']
                or out['merged'] > out['intents'] or out['blocked'] > out['deferred']
                or not 20*n + 32*count <= out['delta_bytes'] <= 20*n + 44*count):
            raise ValueError('Missing or inconsistent change-driven work')
    out.update(samples=len(samples), duration_ms=b['ms']-a['ms'], ordinal=b['ordinal'],
               luid=f"{b['luid']:016x}", uses_mapping=0)
    if (out['stale'] or (mode not in HOST and (not b['luid'] or not out['batches']))
            or out['patches'] > out['words_seen'] or not out['market_reads'] or not out['blend_jobs']):
        raise ValueError('Incomplete resident producer or consumer evidence')
    for name in PATHS:
        values = [x-y for x,y in zip(b[name],a[name])]
        out[name] = dict(zip(('calls','checked','used','fallback'), values))
        if not values[1 if mode in CHECK else 2] or values[0] != sum(values[1:]):
            raise ValueError('Missing or incomplete resident work: ' + name)
    return out
