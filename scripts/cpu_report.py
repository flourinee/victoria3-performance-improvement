"""Frozen, mirrored 120-day CPU comparisons with leave-one-out attribution."""
from pathlib import Path
from statistics import median
import argparse
import json
import sys

from cpu_suite import SUITE, TRIAL
from cpu_bench import inspect, manifest

SINGLES = [0, 1, 2, 4, 8, 16]


def order(arms):
    if len(arms) < 2 or len(arms) != len(set(arms)) or any(not 0 <= x <= 31 for x in arms):
        raise ValueError('Need distinct CPU masks')
    reverse = arms[::-1]
    return arms + reverse + reverse + arms


def compare_pair(rows, control, trial):
    pair = [(m,t) for m,t in rows if m in (control,trial)]
    halves = {}
    for four in (pair[:4],pair[4:]):
        keys = ''.join('A' if m == control else 'B' for m,t in four)
        if keys not in ('ABBA','BAAB') or keys in halves or any(t <= 0 for m,t in four):
            raise ValueError('Incomplete or repeated ordering')
        a,b,c,d = (t for m,t in four)
        halves[keys] = [a/b,d/c] if keys=='ABBA' else [b/a,c/d]
    ab,ba = halves['ABBA'],halves['BAAB']
    ratios = ab + ba
    speed = median(ratios)
    wins = sum(x > 1 for x in ratios)
    stable = wins >= 3 and min(median(ab),median(ba)) > 1
    return dict(control=control, trial=trial, ratios=ratios, abba=median(ab), baab=median(ba),
                median=speed, wins=wins, positive=speed>1, consistent=stable,
                screen=stable and speed>=1.03, goal=stable and speed>=1.10)


def combinations(results):
    # Include even fragile positive medians, then measure them again on
    # the combined path. Do not assume effects add or multiply.
    bits=[r['trial'] for r in results if r['positive']]
    if not bits:
        raise ValueError('No positive median in the independent comparisons')
    full=sum(bits)
    return list(dict.fromkeys([0,*(full ^ bit for bit in bits),full]))


def summary(rows, arms):
    if [k for k,t in rows] != order(arms):
        raise ValueError('Expected chronological mirror runs')
    if arms[0] != 0:
        if len(arms) != 2:
            raise ValueError('A non-author control requires one direct comparison')
        return dict(direct=compare_pair(rows, *arms))
    full=arms[-1]
    results=[compare_pair(rows,0,k) for k in arms[1:]]
    if arms==SINGLES:
        return dict(singles=results, positive_mask=sum(r['trial'] for r in results if r['positive']))
    return dict(against_author=results,
                leave_one_out={full ^ k: compare_pair(rows,k,full) for k in arms[:-1]
                               if (full ^ k).bit_count()==1},
                removal={full ^ k: compare_pair(rows,full,k) for k in arms[:-1]
                         if (full ^ k).bit_count()==1})


def review(ref, folders, arms):
    sys.path.insert(0,str(TRIAL/'scripts'))
    import compare
    pins=json.loads((SUITE/'pins.json').read_text())
    if pins != manifest():
        raise ValueError('Installation no longer matches the frozen builds')
    before=json.loads((ref/'run.json').read_text())
    if before['profile']!='base' or before['files_verified']:
        raise ValueError('Expected the unpatched reference')
    common=compare.conditions(before)
    seen=set()
    origin=-1
    adapter=None
    samples=[]
    load=[]
    sampled=None
    for folder,mask in zip(folders,order(arms),strict=True):
        receipt=json.loads((folder/'cpu-check.json').read_text())
        current=inspect(folder,ref,mask,False,pins,receipt['dxgi'])
        meta=json.loads((folder/'run.json').read_text())
        if (receipt != current | {'dxgi':receipt['dxgi']} or common!=compare.conditions(meta)
                or current['ticks'] in seen or current['origin']<=origin):
            raise ValueError('Invalid controls, edited evidence or nonchronological run')
        if adapter is None:
            adapter=current['luid']
        if current['luid']!=adapter:
            raise ValueError('DX11 device changed')
        origin=current['origin']
        seen.add(current['ticks'])
        samples.append((mask,current['elapsed_ns']))
        path=folder/'load-check.json'
        if sampled is None:
            sampled=path.is_file()
        if sampled!=path.is_file():
            raise ValueError('Do not mix monitored and ordinary trials')
        if sampled:
            import cpu_load
            import live_stats
            record=json.loads(path.read_text())
            if record!=cpu_load.measure(folder,*live_stats.bounds(folder,meta),record['before']):
                raise ValueError('Background CPU observations changed')
            load.append((mask,record))
    return dict(author=pins['author'],renderer_luid=adapter,windows=samples,load=load,**summary(samples,arms))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('reference',type=Path)
    p.add_argument('runs',nargs='+',type=Path)
    p.add_argument('--arms',default='0,1,2,4,8,16')
    a=p.parse_args()
    print(json.dumps(review(a.reference,a.runs,list(map(int,a.arms.split(',')))),indent=2))
