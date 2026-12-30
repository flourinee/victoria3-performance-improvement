"""Reconcile the three read-only producer probes with 120-day task profiles."""
import argparse
import json
import math
from pathlib import Path

import weekly_profile as weekly
from weekly_profile import require, section
from v3 import VALUE_STUDIES

STAGES = ('prepare', 'copy', 'scale', 'maps', 'before', 'after', 'need', 'init_ex_quote',
          'quote', 'adjust', 'finish', 'tail')
KINDS = ('trade', 'world', 'investment')
LANES = ('orders', 'state_merge', 'potential')


def numbers(line):
    pairs = [s.split('=') for s in line.split()]
    values = {k: float(v) if '.' in v else int(v) for k, v in pairs}
    require(len(values) == len(pairs) and all(math.isfinite(x) and x >= 0 for x in values.values()),
            'Invalid counter, timer or diagnostic error')
    return values


def vector(line, name, size):
    label, *items = line.split(',')
    require(label == name and len(items) == size and all(x.isdecimal() for x in items),
            'Invalid histogram')
    return list(map(int, items))


def device(text, adapter, terms, prices):
    counters, bits = text.split('[value.device]\n')[1].split('\n\n')[0].splitlines()
    dev = numbers(counters)
    masks = vector(bits, 'goods_masks', 8)
    require(sum(masks) == 128 and dev['error'] == 0 and dev['finalized'] == 1 and dev['drop'] == 0 and
            dev['head'] == dev['tail'] and dev['waves'] > 0 and 0 < dev['peak'] <= 4096 and
            dev['mixed'] <= dev['waves'], 'Incomplete CUDA diagnostic')
    require(dev['ordinal'] == adapter['ordinal'] and dev['luid'] == int(adapter['luid'], 16)
            and adapter['render_luid'] == adapter['luid'], 'Different render or compute adapter')
    paths = [{k:int(v) for k,v in r.items()} for r in section(text, 'value.paths')]
    require([p['kind'] for p in paths] == [0,1,2], 'Invalid path order')
    for p in paths:
        require(min(p.values()) >= 0 and p['offered'] == p['checked'] > 0 and
                p['resident_errors'] == p['full_errors'] == p['cpu_errors'] == 0 and
                p['retained'] + p['within'] <= p['checked'], 'Missing or different native answers')
    require(sum(p['checked'] for p in paths) == dev['head'] and dev['down'] == dev['head'] * 8,
            'Reply volume differs from device evidence')
    require(paths[1]['checked'] <= terms and paths[2]['checked'] <= prices, 'Invalid source counts')
    return dict(**dev, masks=masks, paths=dict(zip(KINDS, paths)))


def columns(text, adapter, route=False):
    dev = numbers(text.split('[producer.device]\n')[1].splitlines()[0])
    require(dev['error'] == 0 and dev['finished'] == 1 and dev['ordinal'] == adapter['ordinal'] and
            dev['luid'] == int(adapter['luid'],16) and adapter['render_luid'] == adapter['luid'],
            'Unconfirmed column device or pending transfers')
    rows = [{k:float(v) if k.endswith('_ms') else int(v) for k,v in row.items()}
            for row in section(text,'producer.lanes')]
    require([row['lane'] for row in rows] == ([1] if route else [0,1,2]), 'Missing column group')
    for r in rows:
        require(all(math.isfinite(v) and v>=0 for v in r.values()), 'Invalid column counters')
        require(r['published']==r['rows']==r['head']-r['cancelled'] and r['head']==r['tail']
                and r['dropped']==0 and r['batches']>0 and 0<r['peak']<=8192,
                'Incomplete column group')
        require(r['cpu_diff']==r['staged_diff']==r['direct_diff']==0, 'Column output differs')
    return dict(device=dev, lanes=dict(zip(('overlay',) if route else LANES,rows)))


def producers(text, n, world_ms, weekly_calls, mode, adapter):
    items = section(text,'producer.regions')
    regions = {r['name']:dict(calls=int(r['calls']),ms=float(r['ms']),peak_ms=float(r['peak_ms']),
                              objects=int(r['objects'])) for r in items}
    require(len(regions)==len(items)==26 and
            all(math.isfinite(v) and v>=0 for s in regions.values() for v in s.values()),
            'Invalid producer counters')
    data = numbers(text.split('[producer.inputs]\n')[1].splitlines()[0])
    require(regions['output_c848e0']['calls']==regions['clean_c861e0']['calls']==n,
            'Incomplete worksheet coverage')
    require(regions['tail_d1a1b0']['calls']==regions['dispatch_d27fb0']['calls']==weekly_calls and
            regions['dispatch_d27fb0']['ms']<=regions['tail_d1a1b0']['ms']+0.001 and
            regions['tail_d1a1b0']['ms']<=world_ms[-1]+0.001, 'Tail attribution mismatch')
    require(data['gates']>=data['allowed'] and data['cost']==regions['cost_native']['calls'],
            'Incomplete potential trace')
    dispatch = [r for k,r in regions.items() if k.startswith('dispatch_') and k!='dispatch_d27fb0']
    require(len(dispatch)==6 and sum(d['ms'] for d in dispatch)<=world_ms[2]+0.001,
            'World dispatch overlap')
    result = dict(regions=regions,inputs=data)
    if '[producer.assembly]' in text:
        assembly = numbers(text.split('[producer.assembly]\n')[1].splitlines()[0])
        require(assembly['calls']==n and assembly['ms']>=assembly['outer_copy_ms'],
                'Inconsistent work-table constructor timers')
        result['assembly']=assembly
    if mode == 6:
        overlay = numbers(text.split('[routes.counts]\n')[1].splitlines()[0])
        nested = {r['name']:dict(calls=int(r['calls']),ms=float(r['ms']))
                  for r in section(text,'routes.regions')}
        result.update(columns(text,adapter,route=True))
        lane = result['lanes']['overlay']
        require(overlay['eligible']==overlay['compared']>0 and overlay['bad']==overlay['missing']==0
                and overlay['tables']==overlay['copies']==overlay['compared']*8
                and lane['rows']==2*overlay['compared'] and len(nested)==9
                and nested['b_da4650']['calls']==overlay['eligible']+overlay['bypassed'],
                'Unconfirmed two-cell overlay')
        maps=[{k:float(v) if k.endswith('ms') else int(v) for k,v in r.items()}
              for r in section(text,'routes.maps')]
        require([r['path'] for r in maps]==[0,1] and
                all(r['same']+r['changed']<=r['lookups'] and r['samples']<=r['lookups'] for r in maps),
                'Invalid normalization lookup observations')
        result.update(overlay=overlay, nested=nested, maps=maps)
    elif mode == 5:
        require(data['uncaptured']==0 and data['factor_reads']+data['reuse']==data['cost'] and
                sum(data[k] for k in ('lt1','lt5','lt20','ge20'))==data['lag_count'],
                'Unaccounted work in column run')
        result.update(columns(text,adapter))
    else:
        require('[producer.device]' not in text, 'Unexpected device work')
    return result


def inspect(folder):
    meta, tasks, groups, _, stages, scale, span, _, _ = weekly.load(folder)
    raw = (folder/weekly.WALL).read_text(encoding='utf8')
    require(raw.count('[value.study]') == 1 and 'w8_score=1 full_inner=0' in raw,
            'Missing score probes')
    a, b, c, d = raw.split('[value.study]\n')[1].split('\n\n')[0].splitlines()
    counts = numbers(a)
    queries = numbers(d)
    widths = vector(b, 'width', 10)
    leads = vector(c, 'first_read', 5)
    n = counts['sampled']
    require(counts['mode'] in VALUE_STUDIES.values() and counts['done'] == 1 and
            0 < n == sum(widths) <= counts['estimates'] and
            sum(leads) == counts['gap_cases'] == n - counts['no_gap'], 'Incomplete estimates')
    key = 'w8_kind1_0c86710'
    require(counts['estimates'] == int(stages[key]['calls']) - int(stages[key+'_empty']['calls']),
            'Mismatch in valuation count')
    require(queries['market_hits'] <= queries['market'] and queries['cost_hits'] <= queries['cost'],
            'Hits exceed lookups')
    entries = section(raw,'value.segments')
    require([r['name'] for r in entries] == [*STAGES,'world1','world2','world3','world4'],
            'Unknown or missing stage')
    calls = {r['name']:int(r['calls']) for r in entries}
    ms = {r['name']:float(r['ms']) for r in entries}
    require(all(x>=0 and math.isfinite(x) for x in ms.values()) and calls['prepare']==n and
            calls['before']==calls['after'] and calls['scale']==calls['copy']==2*n,
            'Unexpected branch or incomplete probes')
    require(calls['before'] >= sum(i*v for i,v in enumerate(widths)), 'Goods count underflow')
    world = next(items for k,items in groups.items() if tasks[k]['注册名']=='UpdateWorldMarket')
    require(all(calls['world'+str(i)] == len(world) for i in range(1,5)), 'World stage coverage')
    outer = sum(v[2] for v in world)*scale
    rest = outer-sum(ms['world'+str(i)] for i in range(1,5))
    require(rest>=-0.001, 'World stage overlap')
    total = sum(ms[name] for name in STAGES)
    residual = total-ms['quote']-ms['need']
    require(residual>0 and counts['gap_cases']>0, 'Empty timing sample')
    parts = [dict(name=k, calls=calls[k], ms=ms[k], sample_pct=100*ms[k]/total,
                  remainder_pct=100*ms[k]/residual if k not in ('quote','need') else None) for k in STAGES]
    data = dict(year=meta['year'], mode=counts['mode'], build=meta['queue_sha256'], wall_ms=span,
                counts=counts, widths=widths, lead_hist=leads,
                avg_first_us=1000*scale*counts['gap_ticks']/counts['gap_cases'],
                trade_and_world=queries, world_ms=[*(ms['world'+str(i)] for i in range(1,5)),rest],
                sample_ms=total, sample_remainder_ms=residual, stages=parts,
                all_estimate_ms=float(stages[key]['total_ms']),
                all_need_ms=float(stages[key+'_1043ce0']['total_ms']),
                all_quote_ms=float(stages[key+'_0c8d1d0']['total_ms']))
    extra = 0
    if counts['mode']==3:
        detail, masks, sources = raw.split('[value.shared]\n')[1].split('\n\n')[0].splitlines()
        extended = numbers(detail)
        extra = extended['terms']
        require(extended['assembled']==n and extended['assemble_ms'] <= ms['prepare'] and
                extended['nested_ms'] <= extended['assemble_ms'], 'Nested assembly mismatch')
        extended['state_good'] = vector(masks, 'state_good', 8)
        extended['sources'] = vector(sources, 'source', 4)
        lookups = section(raw, 'value.lookups')
        require([int(r['path']) for r in lookups] == list(range(4)), 'Missing lookup categories')
        extended['lookups'] = [dict(path=int(r['path']), samples=int(r['samples']), ms=float(r['ms']))
                               for r in lookups]
        data['shared'] = extended
    if counts['mode'] in (2,3):
        data['device']=device(raw,meta['adapter_check'],queries['terms']+extra,calls['before']+calls['after'])
        if counts['mode']==3:
            require(sum(extended['sources']) == data['device']['paths']['world']['checked'],
                    'World row totals differ')
    else:
        require('[value.device]' not in raw, 'CUDA present in timing-only run')
    if counts['mode'] in (4,5,6):
        require(VALUE_STUDIES.get(meta.get('value_study'))==counts['mode'], 'Wrong producer mode')
        data['producer']=producers(raw,n,data['world_ms'],len(world),counts['mode'],meta['adapter_check'])
    return data


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('folders', nargs='+', type=Path)
    p.add_argument('--output', type=Path, required=True)
    args=p.parse_args()
    result=[inspect(f) for f in args.folders]
    require(len({x['build'] for x in result})==1, 'Mixed builds')
    require(len({(x['year'],x['mode']) for x in result})==len(result), 'Duplicate diagnostic arm')
    args.output.mkdir(parents=True,exist_ok=True)
    (args.output/'values.json').write_text(json.dumps(result,indent=2),encoding='utf8')
    weekly.write_csv(args.output/'segments.csv',
        [dict(year=d['year'],mode=d['mode'],**s) for d in result for s in d['stages']])
    for field in ('regions','lanes','nested'):
        rows=[dict(year=d['year'],mode=d['mode'],name=k,**s) for d in result
              for k,s in d.get('producer',{}).get(field,{}).items()]
        if rows:
            weekly.write_csv(args.output/(field+'.csv'),rows)
    for r in result:
        checked=sum(s['rows'] for s in r.get('producer',{}).get('lanes',{}).values())
        print(r['year'],r['mode'],r['counts']['sampled'],r['device']['head'] if 'device' in r else checked)


if __name__=='__main__':
    main()
