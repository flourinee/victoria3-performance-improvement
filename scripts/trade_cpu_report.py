"""Summarize opposite-order CPU screens, keeping strict state and error failures."""
import argparse
import csv
import json
import math
from pathlib import Path
from statistics import median

SINGLES = ('1','2','4')
SEQUENCES = (('0','1','2','4','4','2','1','0'),('4','2','1','0','0','1','2','4'))


def require(value,message):
    if not value:
        raise ValueError(message)


def rows_from(path):
    rows=[json.loads(line) for line in Path(path).read_text(encoding='utf8').splitlines() if line.strip()]
    require(len(set(r['folder'] for r in rows))==len(rows),'Duplicate phase or process')
    return rows


def ratios(rows, control, candidate):
    """Pair control and target on the same half, after removing other arms."""
    pair=[r for r in rows if r['arm'] in (control,candidate)]
    require(len(pair) in (4,8), 'Expected two or four pairs')
    out=[]
    for i in range(0,len(pair),4):
        group=pair[i:i+4]
        seq=[r['arm'] for r in group]
        require(seq in ([control,candidate,candidate,control],[candidate,control,control,candidate]),
                'Unbalanced run order')
        for left,right in (group[:2],group[2:]):
            a,b=(left,right) if left['arm']==control else (right,left)
            for key in ('year','renderer','workers','mods','dlc','cmd'):
                require(a[key]==b[key],f'Conditions differ: {key}')
            require(a['build']==b['build'] if control=='0' else a['build']!=b['build'],'Unexpected build identities')
            for r in (a,b):
                require(r['build'] and all(math.isfinite(r[k]) and r[k]>0 for k in ('seconds','weekly')),
                        'Invalid timing')
                if r['arm']!='up':
                    n=int(r['arm'])
                    w=r['work']
                    require(w['mask']==n and 0<=n<=7 and not w['bad'],'Unverified CPU mode')
                    for bit,label in zip((1,2,4),('empty','factor','pair')):
                        require(bool(n&bit)==(w[label]>0),'Unexpected coverage')
            out.append((a,b))
    return out


def summarize(rows,control,candidate):
    pairs=ratios(rows,control,candidate)
    elapsed=[a['seconds']/b['seconds'] for a,b in pairs]
    weekly=[a['weekly']/b['weekly'] for a,b in pairs]
    ok=all(r['same'] and not r['added'] and not r['removed'] for p in pairs for r in p)
    return dict(speed=median(elapsed),week_speed=median(weekly),wins=sum(x>1 for x in elapsed),
                count=len(pairs),strict=ok,ratios=elapsed,week_ratios=weekly)


def screen(rows):
    require(len(rows) in (8,16) and all(tuple(r['arm'] for r in rows[i:i+8]) in SEQUENCES
                                         for i in range(0,len(rows),8)), 'Incomplete screening')
    if len(rows)==16:
        require(rows[0]['arm']!=rows[8]['arm'],'Repeat in the opposite order')
    return {k:summarize(rows,'0',k) for k in SINGLES}


def selected(results):
    # A positive screen selects an experiment only, never a release.
    return sum(int(k) for k,s in results.items() if s['speed']>1)


def write_summary(rows,output):
    output.mkdir(exist_ok=True,parents=True)
    result={}
    for year in sorted({r['year'] for r in rows}):
        data=[r for r in rows if r['year']==year]
        trials=[r for r in data if r['phase'].startswith('screen')]
        if not trials:continue
        report=screen(trials)
        candidate=selected(report)
        final=[r for r in data if r['phase']=='final']
        entry=dict(screen=report,selected=candidate)
        if final:
            arms={r['arm'] for r in final}-{'up'}
            require(len(arms)==1 and 'up' in {r['arm'] for r in final},'Wrong final arms')
            arm=arms.pop()
            entry.update(final_arm=arm,final=summarize(final,'up',arm))
        result[year]=entry
    (output/'summary.json').write_text(json.dumps(result,indent=2),encoding='utf8')
    fields=('year','phase','arm','seconds','weekly','week_max','cycles','same','added','removed','errors')
    with (output/'runs.csv').open('w',encoding='utf-8-sig',newline='') as f:
        writer=csv.writer(f)
        writer.writerow([*fields,'ship_lines','other_lines','empty','factor','pair','bad','dll_sha256'])
        for r in rows:
            diff=r.get('diff',{})
            writer.writerow([*(r.get(k) for k in fields),diff.get('ship'),diff.get('other'),
                             *(r.get('work',{}).get(k) for k in ('empty','factor','pair','bad')),r['build']])
    return result


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('index',type=Path)
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    print(json.dumps(write_summary(rows_from(args.index),args.output),indent=2))
