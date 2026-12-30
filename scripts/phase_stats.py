"""Recheck the task-owner joins and actual downstream consumers."""
from live_stats import bounds

HEADER = 'ms pid mode mask ordinal luid active fail'.split()
FIELDS = ('launch run_ns jobs repeat timeouts mismatch stale early missing_join '
          'state_join market_join stats_join country_join state_count state_rows terms '
          'market_count links pop pop_miss refresh stats country country_miss ai ai_miss '
          'weighted tables already wait_ns publish_ns rejected state_applied market_applied '
          'stats_applied country_applied ai_applied').split()
INCREMENTAL = ('captured captured_rows captured_terms captured_items kept_terms added_terms removed_terms '
               'changed_rows same_rows oversized oversized_rows validated uncaptured collect_ns '
               'reference_ns original_ns lead_ns complete_writes intent_writes marked '
               'scanned missed_writes refresh_candidates ww21 ww22 ww121 ww122').split()
CAPACITY = ['row_capacity', 'item_capacity', 'allocation_misses']
CHANGES = ['row_pairs', 'reordered', 'resized', 'reweighted', 'rebuilt_terms']
PRODUCTION = ('w_groups w_levels w_source_terms w_alternatives w_group_ns '
              'w_level_ns w_table_hits w_table_misses w_copied w_direct w_fallback').split()
SHARING = ['w_repeat_terms','w_repeat_edges','w_untracked']
PEAK = ['max_batch', 'peak_seq']
PUBLISH = dict(state_applied='state_count',market_applied='market_count',stats_applied='pop',
               country_applied='country',ai_applied='ai')


def parse(line,meta,mode):
    pairs = [part.split('=',1) for part in line.split()]
    row = {k:int(v) for k,v in pairs}
    if (len(row)!=len(pairs) or set(row) not in (
            set(HEADER+FIELDS+PEAK), set(HEADER+FIELDS+PEAK+INCREMENTAL),
            set(HEADER+FIELDS+PEAK+INCREMENTAL+CAPACITY+CHANGES),
            set(HEADER+FIELDS+PEAK+INCREMENTAL+CAPACITY+CHANGES+PRODUCTION),
            set(HEADER+FIELDS+PEAK+INCREMENTAL+CAPACITY+CHANGES+PRODUCTION+SHARING)) or min(row.values())<0
            or row['pid']!=meta['pid'] or row['mode']!=mode or row['mask']!=5
            or row['ordinal']!=meta['upstream_device'] or row['active']>1
            or any(row[k] for k in ('fail','early','missing_join','timeouts','stale','mismatch'))
            or (mode==44 and any(row[k] for k in PUBLISH))):
        raise ValueError('Invalid phase, early access, numerical or join failure')
    if CAPACITY[0] in row and (row['row_capacity'] < 65536 or row['item_capacity'] < 524288):
        raise ValueError('Invalid phase expansion counters')
    if mode==45 and any(row[k] for k in ('luid','launch','run_ns','jobs','repeat','wait_ns','tables')):
        raise ValueError('Unexpected device work on CPU')
    return row


def settled(x):
    # A sampling interrupt can split a state's incremental update or native return.
    if 'w_repeat_terms' in x and (x['w_repeat_terms'] > x['w_source_terms'] or x['w_repeat_edges'] > x['w_alternatives']):
        return False
    if 'w_copied' in x and (x['w_copied'] != x['captured_items']
                           or x['w_direct'] + x['w_fallback'] != x['w_table_hits'] + x['w_table_misses']
                           or x['w_table_hits'] + x['w_table_misses'] < x['captured_rows']):
        return False
    return (x['captured'] == x['validated']
            and x['captured_terms'] == x['kept_terms'] + x['added_terms']
            and x['captured_rows'] <= x['changed_rows'] + x['same_rows']
            and x['captured_rows'] >= x['row_pairs'] >= x['same_rows']
            and x['row_pairs'] >= max(x['reordered'], x['resized'], x['reweighted'])
            and x['captured_terms'] >= x['rebuilt_terms']
            and x['state_rows'] <= x['captured_rows']
            and x['state_count'] <= x['captured'])


def evidence(folder,meta,mode):
    start,end=bounds(folder,meta)
    origin=int((folder/'clock_ms.txt').read_text())
    previous=None
    samples=[]
    for line in (folder/'engine.csv.upstream').read_text('ascii').splitlines():
        x=parse(line,meta,mode)
        extra = INCREMENTAL if INCREMENTAL[0] in x else []
        if CAPACITY[0] in x:
            extra = extra + CHANGES + ['allocation_misses']
            if PRODUCTION[0] in x:
                extra += PRODUCTION
                if SHARING[0] in x:
                    extra += SHARING
        peaks = PEAK + (CAPACITY[:2] if CAPACITY[0] in x else [])
        if previous and (x.keys()!=previous.keys() or any(x[k]<previous[k] for k in ['ms',*FIELDS,*peaks,*extra])):
            raise ValueError('Phase counter regression')
        previous=x
        if not start*1000<=x['ms']-origin<=end*1000:
            continue
        if not x['active'] or (samples and samples[0]['luid']!=x['luid']):
            raise ValueError('Changed phase adapter')
        if mode == 44 and 'row_pairs' in x and not settled(x):
            continue
        if mode==44 or all(x[k]==x[v] for k,v in PUBLISH.items()):
            samples.append(x)
    if len(samples)<2 or samples[0]['ms']>=samples[-1]['ms']:
        raise ValueError('Missing phase samples')
    a,b=samples[0],samples[-1]
    out={k:b[k]-a[k] for k in FIELDS+extra}
    out.update({k:b[k] for k in peaks})
    out.update(ordinal=b['ordinal'],luid=f"{b['luid']:016x}",uses_mapping=int(mode!=45),
               samples=len(samples),duration_ms=b['ms']-a['ms'],session_tables=previous['tables'])
    if (not all(out[k] for k in ('state_join','market_join','stats_join','country_join','state_count',
                                  'state_rows','terms','market_count','links','pop','stats','country',
                                  'ai','weighted','publish_ns')) or out['max_batch']<2
            or (mode!=45 and (not b['luid'] or not out['launch'] or not out['jobs'] or
                             not out['repeat'] or out['peak_seq']<2))
            or bool(out['session_tables'])!=bool(mode!=45 and meta.get('ai_schedule'))):
        raise ValueError('Missing phase coverage or unverified AI table')
    if mode == 44 and 'row_pairs' in out:
        if (not settled(out) or not settled(previous) or not out['validated']
                or not all(out[k] for k in ('ww21', 'ww22', 'ww121', 'ww122', 'captured_terms'))):
            raise ValueError('Incomplete incremental shadow or native readback')
    return out


def weight_evidence(folder, meta, mode):
    """Only the isolated goods bounds and presence loop, never an AI result."""
    fields = ('groups levels queries attempts edges visited present checked applied fallback ns').split()
    header = 'ms pid mode mask ordinal active fail'.split()
    first, last = bounds(folder, meta)
    origin = int((folder/'clock_ms.txt').read_text())
    samples = []
    prev = None
    for line in (folder/'engine.csv.upstream').read_text('ascii').splitlines():
        pairs = [item.split('=', 1) for item in line.split()]
        x = {k: int(v) for k, v in pairs}
        if not prev and 'shared' in x:
            fields.append('shared')
        if (len(x) != len(pairs) or set(x) != set(header+fields)
                or min(x.values()) < 0 or x['mode'] != mode or mode not in (47, 48)
                or x['mask'] != 1 or x['pid'] != meta['pid'] or x['ordinal'] != meta['upstream_device']
                or x['active'] > 1 or x['fail'] or x['applied' if mode == 47 else 'checked']
                or prev and any(x[k] < prev[k] for k in fields+['ms'])):
            raise ValueError('Invalid weight producer counters or arithmetic mismatch')
        prev = x
        if first*1000 <= x['ms']-origin <= last*1000 and x['active'] and (
                x['attempts'] == x['applied']+x['checked']+x['fallback']
                and x['present'] <= x['visited']+x.get('shared', 0) <= x['edges'] and x['queries'] <= x['levels']):
            samples.append(x)
    if len(samples) < 2 or samples[0]['ms'] >= samples[-1]['ms']:
        raise ValueError('Missing weight producer samples')
    result = {k: samples[-1][k]-samples[0][k] for k in fields}
    if (not all(result[k] for k in ('groups', 'levels', 'edges', 'queries', 'ns',
                                    'checked' if mode == 47 else 'applied'))
            or result['queries'] > result['levels']
            or not result['present'] <= result['visited']+result.get('shared', 0) <= result['edges']):
        raise ValueError('Incomplete weight producer work')
    return dict(**result, samples=len(samples), duration_ms=samples[-1]['ms']-samples[0]['ms'],
                ordinal=meta['upstream_device'], luid='0000000000000000', uses_mapping=0)


def diagnostic(reference, experiment):
    """Compare a sealed shadow run with an unmodified control. Never time A/B."""
    import json
    import compare
    base, audit = (json.loads((folder/'run.json').read_text('utf-8'))
                   for folder in (reference, experiment))
    if (base.get('profile') != 'base' or base.get('files_verified') or base.get('session_active')
            or audit.get('profile') != 'tuned' or not audit.get('session_active')
            or audit.get('upstream') != 'phase-check' or audit.get('ai_schedule')
            or not audit.get('render_on_cuda') or not audit.get('adapter_check')
            or not audit.get('files_verified') or base.get('days') != 120
            or any('failure' in m for m in (base, audit))):
        raise ValueError('Require sealed base and same-adapter phase-check processes')
    flags = ('save_sha256', 'content_sha256', 'settings_sha256', 'mods_sha256',
             'days', 'start', 'end', 'checkpoint', 'exe_sha256', 'command')
    if any(k not in base or base[k] != audit.get(k) for k in flags):
        raise ValueError('Different diagnostic input, settings or execution window')
    left, e1 = compare.inspect_run(reference, base)
    right, e2 = compare.inspect_run(experiment, audit)
    keys = ('simulation_sha256', 'state_sha256', 'renderer', 'workers', 'mods', 'dlc', 'mounted_dlc')
    different = [k for k in keys if left[k] != right[k]]
    m = audit['upstream_metrics']
    if not m.get('row_pairs') or not settled(m):
        raise ValueError('Require complete handle-matched captures')
    if m['luid'] != audit['adapter_check']['render_luid'] or int(m['luid'], 16) == 0:
        raise ValueError('Rendering and compute identifiers differ')
    wall = [m[f'ww{t}']/1e6 for t in (21, 22, 121, 122)]
    return dict(different=different, added=sum((e2-e1).values()), removed=sum((e1-e2).values()),
                equivalent=not different and e1 == e2,
                phases_ms=wall, window_ms=m['duration_ms'],
                diagnostic_share=sum(wall)/m['duration_ms'],
                state_rows=m['state_rows'], captured_rows=m['captured_rows'],
                submitted_share=m['state_rows']/m['captured_rows'],
                exact_term_share=m['kept_terms']/m['captured_terms'],
                weight_change_share=m['reweighted']/m['row_pairs'],
                size_change_share=m['resized']/m['row_pairs'],
                row_reorder_share=m['reordered']/m['row_pairs'],
                refresh_candidates=m['refresh_candidates'], reference_scans=m['scanned'],
                missed=m['missed_writes'], uncaptured=m['uncaptured'],
                allocation_misses=m['allocation_misses'], rejected=m['rejected'])


if __name__ == '__main__':
    import argparse
    import json
    from pathlib import Path
    parser = argparse.ArgumentParser(description='Verify native readbacks without claiming speedup')
    parser.add_argument('base', type=Path)
    parser.add_argument('phase_check', type=Path)
    args = parser.parse_args()
    try:
        result = diagnostic(args.base, args.phase_check)
    except (ValueError, KeyError, TypeError, OSError) as error:
        parser.exit(2, f'Incomplete phase diagnostics: {error}\n')
    print(json.dumps(result, indent=2))
    if not result['equivalent']:
        raise SystemExit(1)
