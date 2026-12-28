"""Read the isolated upstream trace. Verification is never speed evidence."""

MODES = {'verify': 1, 'cpu': 2, 'gpu': 3, 'adaptive': 4}
KINDS = ('market', 'navy', 'stats', 'world', 'growth', 'modifier')
FIELDS = ('seen', 'checked', 'fallback', 'cpu', 'gpu', 'compared',
          'mismatch', 'rows', 'work', 'reuse', 'timeout')


def validate(mode, mask, allowed):
    if mode is None:
        if mask != 63:
            raise ValueError('--upstream-mask requires --upstream')
        return
    if mode not in MODES or type(mask) is not int or not 1 <= mask <= 63 or not allowed:
        raise ValueError('Upstream trials require an isolated tuned custom-save run and mask 1..63')


def evidence(folder, meta):
    path = folder / 'engine.csv.upstream'
    if 'upstream' not in meta:
        if path.exists() or 'upstream_metrics' in meta:
            raise ValueError('Undeclared upstream experiment')
        return None
    validate(meta['upstream'], meta['upstream_mask'], meta.get('profile') == 'tuned')
    last = None
    for line in path.read_text(encoding='ascii').splitlines():
        fields = dict(x.split('=', 1) for x in line.split())
        if (int(fields['pid']) != meta['pid'] or int(fields['mode']) != MODES[meta['upstream']]
                or int(fields['mask']) != meta['upstream_mask'] or int(fields['fail'])):
            raise ValueError('Upstream configuration, driver or numerical mismatch')
        last = {k: int(fields[k]) for k in ('active', 'stale', 'h2d', 'd2h')}
        for name in KINDS:
            data = dict(zip(FIELDS, map(int, fields[name].split(',')), strict=True))
            if data['mismatch'] or min(data.values()) < 0:
                raise ValueError('Invalid upstream counter')
            last[name] = data
    if not last or not last['active']:
        raise ValueError('Missing active upstream samples')
    return last
