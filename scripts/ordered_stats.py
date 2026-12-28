"""Validate final counters from the isolated investment and market experiment."""

import live_stats
from v3 import ORDERED, PIPELINES, validate_ordered


def ordered_evidence(meta, *, allow_shadow=False):
    mode = meta.get('ordered_batch')
    line = meta.get('ordered_counters')
    if (not isinstance(mode, str) or mode not in ORDERED or
            not isinstance(line, str) or not line.startswith('[ordered] ')):
        raise ValueError('Missing ordered batch evidence')
    shadow = mode.endswith('verify')
    if shadow and not allow_shadow:
        raise ValueError('Shadow runs are not performance evidence')
    validate_ordered(mode, meta.get('custom_save') and meta.get('vram_stats') and
                     meta.get('profile') == 'tuned', meta.get('cuda_capture'), meta.get('live_market'),
                     meta.get('market_device', 0), meta.get('pop_jobs', 0), meta.get('scope_study'),
                     meta.get('post_study'), meta.get('producer_window'),
                     depth=meta.get('ordered_depth', 0), streams=meta.get('ordered_streams', 3),
                     pipeline=meta.get('ordered_pipeline', 'plain'))
    counts = {}
    for pair in line.split()[1:]:
        key, _, value = pair.partition('=')
        if not key or key in counts or not value.isdecimal():
            raise ValueError('Invalid ordered counter')
        counts[key] = int(value)
    if (counts.get('mode') != ORDERED[mode] or any(counts.get(k) != 0 for k in
            ('error', 'mismatch', 'bad_order', 'stale')) or not counts.get('vectors') or
            not counts.get('decoded') or (shadow and not counts.get('nonzero'))):
        raise ValueError('Wrong ordered mode, unsafe data or no work')
    consumed = 0
    for item in ('price', 'market'):
        count = counts.get(item + ('s_checked' if shadow else 's_used'), 0)
        other = counts.get(item + ('s_used' if shadow else 's_checked'))
        if not 0 < count <= counts.get(item, 0) or other != 0:
            raise ValueError('Missing or mixed ordered checks and writeback')
        consumed += count
    if counts.get('late') != counts['price'] + counts['market'] - consumed:
        raise ValueError('Incomplete ordered consumption')
    for k in ('batches', 'computed', 'queued', 'h2d'):
        if k not in counts or bool(counts[k]) != (mode != 'cpu'):
            raise ValueError('Missing or unexpected CUDA work')
    phase = PIPELINES.index(meta.get('ordered_pipeline', 'plain'))
    if 'ordered_pipeline' in meta or 'pipeline' in counts:
        if ('ordered_pipeline' not in meta or counts.get('pipeline') != phase
                or not set(EXTRA) <= counts.keys()):
            raise ValueError('Pipeline identity or counter mismatch')
        validate_split(counts, phase)
    low, high = (112, 2032) if phase else (168, 1960)
    if (not counts['batches'] <= counts['computed'] <= counts['queued'] or
            not low * counts['computed'] <= counts['h2d'] <= high * counts['queued']):
        raise ValueError('Invalid ordered batch sizes')
    if mode not in ('gpu', 'verify') and any(counts.get(k) != 0 for k in
            ('scores', 'forecasts', 'predicted', 'countries', 'prefetch_sent', 'prefetch_used')):
        raise ValueError('Unexpected ordered speculation')
    if any(k in meta for k in ('ordered_depth', 'ordered_streams')) or 'depth' in counts or 'streams' in counts:
        depth, streams = meta.get('ordered_depth'), meta.get('ordered_streams')
        if (depth is None or streams is None or counts.get('depth') != depth or counts.get('streams') != streams
                or not set(SAMPLED) <= counts.keys() or counts.get('peak', streams+1) > streams
                or counts['first_cross'] > counts['first_ready'] or counts['first_ready'] > counts['first_total']
                or counts['first_cross'] > counts['used_cross'] or counts['sent_cross'] > counts['queued']
                or counts['no_slot'] > counts['late'] or counts['first_total'] * 2 != counts['price']):
            raise ValueError('Invalid ordered pipeline evidence')
        if depth:
            if (not 0 < counts.get('ahead', 0) <= depth or not counts['pools']
                    or counts['candidates'] != counts['visited'] or not counts['sent_cross']):
                raise ValueError('Missing candidate coverage or no speculative GPU work')
        elif any(counts.get(k) != 0 for k in ('ahead', 'pools', 'visited', 'candidates', 'sent_cross',
                                             'used_cross', 'first_cross', 'forecasts_cross')):
            raise ValueError('Unexpected cross-candidate work')
    return counts


SAMPLED = ('price', 'market', 'late', 'first_total', 'first_ready', 'no_slot', 'queued', 'computed',
           'batches', 'h2d', 'pools', 'visited', 'candidates', 'forecasts_cross', 'sent_cross',
           'used_cross', 'first_cross', 'saturated', 'reordered', 'conflicts')


EXTRA = ('warm_prices', 'warm_needs', 'refs', 'delta_only', 'dense', 'mirror_before', 'mirror_after',
         'refreshed', 'rebase_hits', 'delta_hits', 'urgent', 'mixed', 'edits', 'patches', 'right', 'wrong')


def validate_split(counts, phase):
    if phase:
        if (not counts['patches'] or not counts['dense'] or not counts['warm_prices'] or
                counts['warm_needs'] > counts['refs'] or counts['warm_prices'] > counts['queued'] or
                counts['delta_only'] > counts['warm_prices'] or counts['refs'] > 2 * counts['queued'] or
                counts['edits'] > 16 * counts['refs'] or counts['rebase_hits'] > counts['right'] or
                counts['mirror_before'] > counts.get('first_ready', 0) or
                counts['mirror_after'] > counts.get('first_total', 0)):
            raise ValueError('Invalid resident basis evidence')
    elif any(counts[k] for k in EXTRA[:-2]):
        raise ValueError('Unexpected resident work')
    if ((phase < 2 and (counts['refreshed'] or counts['rebase_hits'] or counts['delta_hits'])) or
            bool(counts['urgent']) != (phase >= 3) or (phase < 3 and counts['mixed']) or
            bool(counts['mirror_before'] + counts['mirror_after']) != (phase == 4)):
        raise ValueError('Pipeline stages differ from declared mode')


def ordered_window(folder, meta):
    """Counters between the first and last engine samples inside the timed window."""
    first, last = live_stats.bounds(folder, meta)
    start = int((folder/'clock_ms.txt').read_text())
    extended = 'ordered_pipeline' in meta
    sampled = SAMPLED + EXTRA if extended else SAMPLED
    phase = PIPELINES.index(meta['ordered_pipeline']) if extended else None
    points = []
    for line in (folder/'engine.csv.ordered').read_text(encoding='ascii').splitlines():
        fields = line.split()
        if fields.count('[ordered]') != 1:
            raise ValueError('Missing ordered sample marker')
        row = {}
        for part in fields:
            if part == '[ordered]':
                continue
            key, _, val = part.partition('=')
            if not val.isdecimal() or key in row:
                raise ValueError('Invalid ordered sample')
            row[key] = int(val)
        if (row.get('pid') != meta['pid'] or row.get('mode') != ORDERED[meta['ordered_batch']]
                or row.get('depth') != meta['ordered_depth'] or row.get('streams') != meta['ordered_streams']
                or row.get('pipeline') != phase
                or not set(sampled + ('ms', 'epoch', 'active')) <= row.keys()
                or any(row.get(k) != 0 for k in ('error', 'bad_order', 'stale', 'mismatch'))):
            raise ValueError('Wrong ordered session or unsafe results')
        if first <= (row['ms'] - start) / 1000 <= last:
            if not row['active'] or (points and (row['epoch'] != points[-1]['epoch'] or
                    any(row[k] < points[-1][k] for k in sampled + ('ms',)))):
                raise ValueError('Inactive, reset or out-of-order sample')
            points.append(row)
    if len(points) < 2 or points[-1]['ms'] <= points[0]['ms']:
        raise ValueError('Missing ordered window data')
    result = {k: points[-1][k] - points[0][k] for k in sampled}
    total = result['price'] + result['market']
    if not total or not result['first_total'] or result['late'] > total:
        raise ValueError('Empty ordered window')
    result.update(span_ms=points[-1]['ms']-points[0]['ms'], samples=len(points),
                  timely=1-result['late']/total, first_timely=result['first_ready']/result['first_total'])
    if extended:
        mirrors = result['mirror_before'] + result['mirror_after']
        direct = total - result['late'] - mirrors
        if direct < 0 or result['mirror_before'] > result['first_ready']:
            raise ValueError('Inconsistent hybrid reads')
        result.update(full_ready=direct/total,
                      full_first=(result['first_ready']-result['mirror_before'])/result['first_total'],
                      d2h=result['computed'] * (48 if phase == 4 else 24))
    return result
