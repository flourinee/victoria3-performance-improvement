"""Run one explicitly selected arm on a separately installed v0.5.3 package.

No deployment or cleanup. Use one fresh interpreter per replay to isolate the
pinned author's Python modules from the working tree's benchmark modules.
"""
import argparse
import datetime as dt
import json
from pathlib import Path
import re
import sys

ROOT=Path(__file__).resolve().parents[1]
LAB=ROOT/'.local/trade-v053'


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('arm',choices=['base','up','15',*[str(i) for i in range(8)]])
    p.add_argument('--phase',choices=['ref','check','screen1','screen2','final','extra'],required=True)
    p.add_argument('--save',type=Path,required=True)
    p.add_argument('--game-dir',type=Path,required=True)
    p.add_argument('--user-dir',type=Path)
    args=p.parse_args()
    if (args.arm=='base')!=(args.phase=='ref') or (args.arm=='15')!=(args.phase=='check'):
        p.error('Use base only in ref and 15 only in check')
    # The upstream parser does not read SAV0105. Reuse this branch's date
    # reader before importing the upstream replay and strict comparator.
    import benchmark_save
    sys.path.insert(0,str(LAB/'candidate/scripts'))
    import benchmark as b
    import compare
    import v3
    if Path(v3.__file__).resolve()!=LAB/'candidate/scripts/v3.py':
        raise RuntimeError('Prepare both builds first')
    working=LAB/'runs'
    working.mkdir(exist_ok=True)
    v3.LOCAL=b.LOCAL=working
    v3.ROOT=LAB/('candidate' if args.arm.isdecimal() else 'author')
    v3.TRADE_TRIAL=int(args.arm) if args.arm.isdecimal() else None
    baseline=args.arm=='base'
    original=v3.digest(args.save)
    year=benchmark_save.read_date(args.save).year
    index=working/'index.jsonl'
    if not baseline:
        refs=[r for r in map(json.loads,index.read_text().splitlines()) if r['arm']=='base' and r['year']==year]
        if len(refs)!=1:
            raise ValueError('Need one unpatched reference per year')
        reference=working/refs[0]['folder']
        if json.loads((reference/'run.json').read_text())['save_sha256']!=original:
            raise ValueError('Wrong save for this reference')
    folder=b.replay('base' if baseline else 'tuned',game_dir=args.game_dir,save=args.save,user_dir=args.user_dir)
    if v3.digest(args.save)!=original:
        raise ValueError('Input changed')
    m=json.loads((folder/'run.json').read_text())
    s,errors=compare.inspect_run(folder)
    start=dt.datetime.fromisoformat(m['start'])
    times=b.tick_times(folder,start,120)
    if len(times)!=481 or any(x>=y for x,y in zip(times,times[1:])):
        raise ValueError('Missing or coalesced tick')
    days=(start.year+5000)*365+(start.replace(year=1)-dt.datetime.min).days
    weeks=[times[i+1]-times[i] for i in range(0,480,4) if (days+i//4)%7==2]
    result=dict(arm=args.arm,phase=args.phase,year=year,folder=folder.name,seconds=times[-1]-times[0],
                weekly=sum(weeks),week_max=max(weeks),errors=sum(errors.values()),sim=s['simulation_sha256'],
                state=s['state_sha256'],renderer=s['renderer'],workers=s['workers'],cmd=m['command'][1:],
                mods=len(s['mods']),dlc=len(s['mounted_dlc']),build=m.get('queue_sha256',''),
                cycles=s.get('process_cycles_per_second',0)*s['seconds'])
    if not baseline:
        check=compare.compare(reference,folder)
        result.update(same=check['same_simulation'],added=sum(check['added_errors'].values()),
                      removed=sum(check['removed_errors'].values()))
    if args.arm.isdecimal():
        last=(folder/'engine.csv.trade').read_text().splitlines()[-1]
        work={k:int(v) for k,v in re.findall(r'(\w+)=([0-9]+)',last)}
        if (work['pid']!=m['pid'] or work['mask']!=int(args.arm) or work['bad'] or
            any(bool(work[k])!=bool(work['mask']&i) for i,k in [(1,'empty'),(2,'factor'),(4,'pair')]) or
            (args.arm=='15' and work['empty_checked']!=work['empty'])):
            raise ValueError('Missing or inconsistent execution counters')
        result['work']=work
    with index.open('a',encoding='utf8') as out:
        print(json.dumps(result),file=out)
    print(folder.name, args.phase, args.arm, result['seconds'], result.get('same'))


if __name__=='__main__':
    main()
