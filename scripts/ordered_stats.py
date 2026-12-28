"""Validate final counters from the isolated investment and market experiment."""

from v3 import ORDERED, validate_ordered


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
                     meta.get('post_study'), meta.get('producer_window'))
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
    if (not counts['batches'] <= counts['computed'] <= counts['queued'] or
            not 168 * counts['computed'] <= counts['h2d'] <= 1960 * counts['queued']):
        raise ValueError('Invalid ordered batch sizes')
    if mode not in ('gpu', 'verify') and any(counts.get(k) != 0 for k in
            ('scores', 'forecasts', 'predicted', 'countries', 'prefetch_sent', 'prefetch_used')):
        raise ValueError('Unexpected ordered speculation')
    return counts
