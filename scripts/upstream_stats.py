"""Read the isolated upstream trace. Verification is never speed evidence."""

MODES = {'verify': 1, 'cpu': 2, 'gpu': 3, 'adaptive': 4,
         'fused-verify': 5, 'fused': 6, 'gated': 7,
         'wide-verify': 8, 'hot-profile': 9, 'stance': 10,
         'score-cpu': 11, 'score-gpu': 12, 'mod-profile': 13, 'mod-empty': 14,
         'ready': 15, 'reply-cpu': 16, 'nowait': 17,
         'chain-trace': 18, 'chain-cpu': 19, 'chain-check': 20, 'chain-prefer': 21,
         'chain-auto': 22, 'chain-nowait': 23, 'chain-short': 24,
         'census-check': 25, 'census-cpu': 26, 'census-gpu': 27, 'census-local': 28,
         'census-mask-check': 29, 'census-mask-cpu': 30, 'census-mask-gpu': 31,
         'resident-check': 32, 'resident-cpu': 33, 'resident-gpu': 34, 'resident-full': 35,
         'change-check': 36, 'change-cpu': 37, 'change-gpu': 38,
         'needs-check': 39, 'needs-cpu': 40, 'needs-gpu': 41,
         'persistent-check': 42, 'persistent-gpu': 43,
         'phase-check': 44, 'phase-cpu': 45, 'phase-gpu': 46,
         'weight-check': 47, 'weight-cpu': 48}
DIAGNOSTIC_PHASE = 'phase-check'
DIAGNOSTICS = {'verify', 'fused-verify', 'wide-verify', 'hot-profile', 'mod-profile'}
DIAGNOSTICS.update(('chain-trace', 'chain-check', 'census-check', 'census-mask-check'))
DIAGNOSTICS.update(('resident-check', 'change-check', 'needs-check', 'persistent-check'))
DIAGNOSTICS.update((DIAGNOSTIC_PHASE, 'weight-check'))
HOT_FIELDS = ('ranges outside overflow overlap_rows bound_us scoped score_checked score_cpu '
              'score_gpu score_late invalid lookups defs matches builds index_checked index_used '
              'index_skips merges sampled items passing same_source same_target new_target mod_skips '
              'empty_masks sample_us packets large mixed wide_rows peak_rows dropped families '
              'wide_mapped ai_rows market_rows growth_rows factor_rows contribution_rows').split()
EXTRA_FIELDS = ('large_mixed actions actions39 action39_us action39_max_us node_calls node_merges '
                'node_samples node_reuse node_passing node_empty empty_seen empty_checked empty_used '
                'peak_pending pending ms').split()
KINDS = ('market', 'navy', 'stats', 'world', 'growth', 'modifier')
FIELDS = ('seen', 'checked', 'fallback', 'cpu', 'gpu', 'compared',
          'mismatch', 'rows', 'work', 'reuse', 'timeout')


def validate(mode, mask, allowed, device=0, force_copy=False):
    if type(force_copy) is not bool or (force_copy and mode not in
                                      ('fused-verify', 'fused', 'gated', 'wide-verify', 'score-gpu',
                                       'ready', 'nowait') and MODES.get(mode, 0) < 20):
        raise ValueError('Only grouped submissions support --upstream-copy')
    if mode is not None and (type(device) is not int or not 0 <= device <= 9):
        raise ValueError('Invalid upstream device ordinal')
    if mode is None:
        if mask != 63:
            raise ValueError('--upstream-mask requires --upstream')
        return
    if mode not in MODES or type(mask) is not int or not 1 <= mask <= 63 or not allowed:
        raise ValueError('Upstream trials require an isolated tuned custom-save run and mask 1..63')
    if mode in ('wide-verify', 'ready', 'nowait') and mask & 2:
        raise ValueError('Use --upstream-mask 49 for market, growth and consumption or 61 with statistics/world')
    if MODES[mode] >= 47:
        if mask != 1 or force_copy:
            raise ValueError('Isolated weight production needs mask 1 and no copy option')
        return
    if MODES[mode] >= 44:
        if mask != 5 or force_copy:
            raise ValueError('Joint phases require mask 5 and mapped commands')
        return
    if MODES[mode] >= 39:
        if mask != 1 or (force_copy and MODES[mode] not in (39,41)):
            raise ValueError('Task 21 requires mask 1. Only the batch GPU supports forced copies.')
        return
    if MODES[mode] >= 32:
        if mask != 5 or force_copy:
            raise ValueError('Resident trials require both chains (mask 5) and use device memory')
        return
    if MODES[mode] >= 18 and mask not in (1, 4, 5):
        raise ValueError('Dual chains require mask 1 (needs), 4 (statistics) or 5 (both)')
    if MODES[mode] >= 25 and (mask != 4 or (force_copy and MODES[mode] in (26, 28, 30))):
        raise ValueError('Population census needs mask 4. Only the CUDA modes accept copy')
    if 8 < MODES[mode] < 15 and mask != 63:
        raise ValueError('Single hotspot experiments do not use an upstream mask')
    if mode == 'reply-cpu' and not mask & 48:
        raise ValueError('CPU reply control needs growth or consumption')
    if mode == 'nowait' and not mask & 49:
        raise ValueError('No-wait trials need market or population work')


def check_options(mode, schedule, ordered):
    if MODES.get(mode, 0) >= 47:
        if schedule is not None or ordered is not None:
            raise ValueError('Isolate the weight producer from other experiments')
        return
    if MODES.get(mode, 0) >= 44:
        expected = 'region-check-cpu' if mode == DIAGNOSTIC_PHASE else 'region-cpu'
        if schedule not in (None,expected):
            raise ValueError('Joint phase AI mode inconsistent with publication policy')
    elif MODES.get(mode, 0) >= 32:
        if schedule is not None and (mode not in ('resident-gpu', 'change-gpu') or schedule != 'region-cpu'):
            raise ValueError('Only applied resident GPU modes can pair with region-cpu')
    elif MODES.get(mode, 0) >= 18 and schedule is not None:
        raise ValueError('Measure dual chains without additional AI changes')
    if MODES.get(mode, 0) >= 8 and ordered is not None:
        raise ValueError('Do not mix an ordered investment pipeline with hotspot experiments')
    if mode == 'wide-verify' and schedule != 'region-check-cpu':
        raise ValueError('Wide verification requires --ai-schedule region-check-cpu')
    if mode == 'stance' and schedule != 'region-cpu':
        raise ValueError('Stance filtering requires --ai-schedule region-cpu')


def hot_evidence(fields, mode, copy):
    h = {k: int(fields[k]) for k in HOT_FIELDS}
    if 'large_mixed' in fields:
        h.update({k: int(fields[k]) for k in EXTRA_FIELDS})
        if mode in DIAGNOSTICS and h['empty_used']:
            raise ValueError('Unexpected empty merge shortcut')
    if (min(h.values()) < 0 or h['wide_mapped'] not in (0, 1) or (copy and h['wide_mapped'])
            or h['peak_rows'] > 8192 or h['families'] > 31):
        raise ValueError('Invalid hotspot counters')
    for name in ('site0', 'site1'):
        data = list(map(int, fields[name].split(',')))
        if len(data) != 10 or min(data) < 0:
            raise ValueError('Invalid action 39 histogram')
        h[name] = data
    if mode in DIAGNOSTICS and (h['score_cpu'] or h['score_gpu'] or h['index_used']):
        raise ValueError('Unexpected application in a diagnostic run')
    return h


def window(points, folder, meta):
    """Only the part between complete in-window samples. Never sum per-shard wall times."""
    from live_stats import bounds
    start, end = bounds(folder, meta)
    origin = int((folder / 'clock_ms.txt').read_text(encoding='ascii'))
    # The periodic and detailed reports may sample the same millisecond.
    # Keep the last cumulative record at that time, never reorder the series.
    rows = []
    for v in points:
        if start * 1000 <= v['ms'] - origin <= end * 1000:
            if rows and rows[-1]['ms'] == v['ms']:
                rows[-1] = v
            else:
                rows.append(v)
    if len(rows) < 2 or any(x['ms'] > y['ms'] for x, y in zip(rows, rows[1:])):
        raise ValueError('Insufficient distinct hotspot samples')
    counters = ('ranges', 'actions', 'actions39', 'action39_us', 'scoped', 'outside',
                'score_checked', 'score_cpu', 'score_gpu', 'score_late',
                'lookups', 'defs', 'matches', 'index_used', 'node_calls', 'node_merges',
                'empty_seen', 'empty_used', 'packets', 'mixed', 'large', 'large_mixed', 'wide_rows')
    diff = {k: rows[-1][k] - rows[0][k] for k in counters}
    if min(diff.values()) < 0:
        raise ValueError('Hotspot counters went backwards')
    for site in ('site0', 'site1'):
        # The fourth field is a process high-water mark, not a counter.
        diff[site] = [b - a for i, (a, b) in enumerate(zip(rows[0][site], rows[-1][site])) if i != 3]
        if min(diff[site]) < 0:
            raise ValueError('Score histogram went backwards')
    return dict(samples=len(rows), duration_ms=rows[-1]['ms']-rows[0]['ms'], **diff)


def evidence(folder, meta):
    path = folder / 'engine.csv.upstream'
    if 'upstream' not in meta:
        if path.exists() or 'upstream_metrics' in meta:
            raise ValueError('Undeclared upstream experiment')
        return None
    validate(meta['upstream'], meta['upstream_mask'], meta.get('profile') == 'tuned',
             meta.get('upstream_device', 0), meta.get('upstream_copy', False))
    mode = meta['upstream']
    check_options(mode, meta.get('ai_schedule'), meta.get('ordered_batch'))
    if MODES[mode] >= 47:
        import phase_stats
        return phase_stats.weight_evidence(folder, meta, MODES[mode])
    if MODES[mode] >= 44:
        import phase_stats
        return phase_stats.evidence(folder, meta, MODES[mode])
    if MODES[mode] >= 39:
        import need_stats
        return need_stats.evidence(folder, meta, MODES[mode])
    if MODES[mode] >= 32:
        import resident_stats
        return resident_stats.evidence(folder, meta, MODES[mode])
    if MODES[mode] >= 25:
        import census_stats
        return census_stats.evidence(folder, meta, MODES[mode])
    if MODES[mode] >= 18:
        import dual_stats
        return dual_stats.evidence(folder, meta, MODES[mode])
    last = None
    points = []
    for line in path.read_text(encoding='ascii').splitlines():
        fields = dict(x.split('=', 1) for x in line.split())
        if (int(fields['pid']) != meta['pid'] or int(fields['mode']) != MODES[meta['upstream']]
                or int(fields['mask']) != meta['upstream_mask'] or int(fields['fail'])):
            raise ValueError('Upstream configuration, driver or numerical mismatch')
        last = {k: int(fields[k]) for k in ('active', 'stale', 'h2d', 'd2h')}
        if 'ordinal' in fields:
            last.update(ordinal=int(fields['ordinal']), uses_mapping=int(fields['uses_mapping']))
            if (last['ordinal'] != meta.get('upstream_device', 0)
                    or (meta.get('upstream_copy') and last['uses_mapping'])):
                raise ValueError('Upstream device or transfer mode differs')
        elif meta.get('upstream_device', 0) or meta.get('upstream_copy'):
            raise ValueError('Missing upstream device evidence')
        if 'factor_hits' in fields:
            last['factor_hits'] = int(fields['factor_hits'])
        if 'page_hits' in fields:
            last['page_hits'] = int(fields['page_hits'])
        if 'waves' in fields:
            last.update({k: int(fields[k]) for k in ('waves', 'grouped', 'largest', 'skipped', 'tail',
                         'mapped', 'market_ns', 'navy_ns', 'stats_ns', 'world_ns')})
        if mode in ('ready', 'nowait'):
            keys = ('ready_rows', 'ready_peak', 'ready_mixed', 'ready_large', 'ready_mask')
            last.update({k: int(fields[k]) for k in keys})
            if 'ready_slots' in fields:
                last['ready_slots'] = int(fields['ready_slots'])
                if last['ready_slots'] != 64:
                    raise ValueError('Unexpected ready queue depth')
            if (min(last[k] for k in keys) < 0 or last['ready_peak'] > 8192
                    or last['ready_mask'] & ~14):
                raise ValueError('Invalid ready batch counters')
        elif 8 <= MODES[mode] <= 14:
            last['hot'] = hot_evidence(fields, mode, meta.get('upstream_copy', False))
            last['uses_mapping'] = last['hot']['wide_mapped']
            if 'ms' in last['hot']:
                points.append(last['hot'])
        for index, name in enumerate(KINDS):
            data = dict(zip(FIELDS, map(int, fields[name].split(',')), strict=True))
            if data['mismatch'] or min(data.values()) < 0:
                raise ValueError('Invalid upstream counter')
            if not meta['upstream_mask'] & (1 << index) and any(data.values()):
                raise ValueError('Activity outside upstream mask')
            if mode in DIAGNOSTICS and (data['cpu'] or data['gpu']):
                raise ValueError('Unexpected upstream write during verification')
            if mode in ('cpu', 'reply-cpu') and (data['gpu'] or data['compared']):
                raise ValueError('Unexpected GPU work during CPU control')
            if mode == 'nowait' and (data['timeout'] or (index < 4 and data['gpu'])
                                     or (index in (2, 3) and data['cpu'])):
                raise ValueError('No-wait path attempted to offload a synchronous matrix')
            last[name] = data
    if not last or not last['active']:
        raise ValueError('Missing active upstream samples')
    if mode == 'reply-cpu' and not any(last[k]['reuse'] for k in ('growth', 'modifier')):
        raise ValueError('No CPU reply reuse')
    if mode == 'nowait':
        if last['ready_mask'] & 2 or (meta['upstream_mask'] & 1 and not last['market']['cpu']):
            raise ValueError('Missing CPU market reduction or unexpected matrix transfer')
        if meta['upstream_mask'] & 48 and not any(last[k]['gpu'] for k in ('growth', 'modifier')):
            raise ValueError('Missing asynchronous population reuse')
    if mode == 'ready' and (not last['ready_rows'] or not last['waves'] or
                           not any(last[k]['gpu'] for k in KINDS)):
        raise ValueError('No ready device result was consumed')
    if 'hot' in last:
        h = last['hot']
        if points:
            last['hot_window'] = window(points, folder, meta)
        field = {'wide-verify': 'packets', 'hot-profile': 'ranges', 'stance': 'index_used',
                 'score-cpu': 'score_cpu', 'score-gpu': 'score_gpu', 'mod-profile': 'sampled',
                 'mod-empty': 'empty_used'}[mode]
        if not h.get(field):
            raise ValueError('Missing actual hotspot work: ' + field)
        if mode == 'wide-verify' and (not h['index_checked'] or not h['sampled'] or
                not any(last[k]['checked'] for k in KINDS)):
            raise ValueError('Missing ordered CPU shadow checks')
        return last
    if meta['upstream'] == 'gated' and last.get('skipped', 0):
        return last
    if not any(last[k]['checked'] or last[k]['cpu'] or last[k]['gpu'] for k in KINDS):
        raise ValueError('No eligible upstream work')
    return last
