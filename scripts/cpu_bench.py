"""Reproduce a CPU-only arm with the author's launcher and correctness checks."""
import argparse
import json
from pathlib import Path
import sys
import time
from datetime import datetime

from cpu_suite import AUTHOR, TRIAL, SUITE, UPSTREAM


def receipts(folder, pid, mask, audit):
    import action_batch
    path = folder/'engine.csv.cpu'
    if not mask:
        if path.exists() or audit:
            raise ValueError('Unexpected experiment on author reference')
        return {}
    rows = []
    tags = []
    for line in path.read_text(encoding='ascii').splitlines():
        if line.startswith('['):
            if not mask & 1:
                raise ValueError('AI outside the selected mask')
            tags.append(line)
            continue
        pairs = [field.split('=',1) for field in line.split()]
        p = {k:int(v) for k,v in pairs}
        if (len(pairs)!=len(p) or set(p)!=set('ms pid mask audit fault masked plain pop lanes growth factor refused'.split())
                or p['pid']!=pid or p['mask']!=mask or p['audit']!=int(audit) or p['fault']
                or min(p.values())<0 or (rows and any(p[k]<rows[-1][k] for k in p))):
            raise ValueError('Invalid CPU counters or native mismatch')
        rows.append(p)
    if not rows:
        raise ValueError('Missing CPU receipts')
    p=rows[-1].copy()
    for bit,names in ((2,('masked','plain')),(4,('pop','lanes')),(8,('growth',)),(16,('factor',))):
        if bool(sum(p[k] for k in names))!=bool(mask&bit):
            raise ValueError(f'Missing or unexpected work for bit {bit}')
    if mask&1:
        if len(tags)!=2*len(rows):
            raise ValueError('Missing AI records')
        values = {}
        for name, line in zip(('actions','region'),tags[-2:]):
            if not line.startswith('[action_batch] ' if name=='actions' else '[region_batch] '):
                raise ValueError('Missing AI summary')
            values[name]={k:int(v) for k,v in (f.split('=') for f in line.split()[1:])}
        actions=values['actions'] | {'region':values['region']}
        action_batch.validate(actions,'region-check-cpu' if audit else 'region-cpu')
        p['actions']=actions
    return p


def endpoints(folder, meta):
    start,end=(datetime.fromisoformat(meta[k]) for k in ('start','end'))
    ticks=[]
    for line in (folder/'ticks.csv').read_text(encoding='utf-8').splitlines():
        if 'Processing Tick:' in line:
            t=datetime(*map(int,line.split()[-1].split('.')))
            if start<=t<=end:
                ticks.append(round(float(line.split(',')[0])*1e9))
    if len(ticks)!=481 or any(t1>=t2 for t1,t2 in zip(ticks,ticks[1:])):
        raise ValueError('Incomplete or coalesced timing')
    return ticks[0],ticks[-1]


def manifest():
    import v3,benchmark_install as install
    def files(root):
        return {str(p):v3.digest(root/'dist'/p) for p in install.MODULES}
    a,b=files(AUTHOR),files(TRIAL)
    if {k for k in a if a[k]!=b[k]}!={str(Path('V3Performance/V3TaskQueue.dll'))}:
        raise ValueError('Only the task module may change')
    return dict(author=UPSTREAM, files=[a,b])


def inspect(folder, ref, mask, audit, pins, names):
    import v3,compare,vram
    meta=json.loads((folder/'run.json').read_text())
    if (meta['files_verified']!=pins['files'][int(bool(mask))] or meta.get('session_active') is not True
            or meta['profile']!='tuned' or meta['days']!=120 or not meta.get('custom_save')):
        raise ValueError('Unexpected install or timing protocol')
    check=compare.compare(ref,folder)
    if (not check['same_save_state'] or not check['same_simulation']
            or check['added_errors'] or check['removed_errors']):
        raise ValueError('Save, simulation or error multiset differs from unpatched reference')
    start,end=endpoints(folder,meta)
    metrics=receipts(folder,meta['pid'],mask,audit)
    sample=vram.render_luid(folder,start/1e9,end/1e9,names)
    reports=vram.summary(folder,start/1e9,end/1e9,{})
    if not any(x['complete'] and x['luid']==sample for x in reports):
        raise ValueError('Missing active renderer samples')
    return dict(run=folder.name, mask=mask, audit=audit, elapsed_ns=end-start, luid=sample,
                origin=int((folder/'clock_ms.txt').read_text()), ticks=v3.digest(folder/'ticks.csv'),
                work=metrics, save=check['tuned']['state_sha256'], simulation=check['tuned']['simulation_sha256'])


def run(args):
    # Let the operator hold the next launch between processes. It never
    # pauses an active game or excludes a measurement after it starts.
    hold = SUITE/'hold-until.txt'
    if not args.priority:
        while hold.is_file() and time.time() < float(hold.read_text(encoding='ascii')):
            time.sleep(1)
    sys.path.insert(0,str(TRIAL/'scripts'))
    import v3,benchmark,benchmark_install as install,action_batch,vram
    if not 0<=args.mask<=31 or args.audit and not args.mask:
        raise ValueError('Invalid CPU mask')
    pins=manifest()
    pin=SUITE/'pins.json'
    if pin.exists() and json.loads(pin.read_text())!=pins:
        raise ValueError('Frozen CPU file identity changed')
    if not pin.exists():
        pin.write_text(json.dumps(pins,indent=2))
    if args.mask&1:
        action_batch.check_scripts(install.resolve_exe(args.game_dir),
                                   json.loads((args.user_dir/'content_load.json').read_text('utf-8-sig')))
    v3.ROOT=TRIAL if args.mask else AUTHOR
    v3.CPU_TRIAL,v3.CPU_AUDIT=args.mask,args.audit
    names=vram.dxgi_names()
    monitor=None
    if args.monitor_load:
        import cpu_load
        monitor=cpu_load.Trace()
        monitor.begin()
    try:
        folder=benchmark.replay('tuned',game_dir=args.game_dir,save=args.save,user_dir=args.user_dir)
    finally:
        if monitor:
            monitor.finish()
    rec=inspect(folder,args.ref,args.mask,args.audit,pins,names)
    rec['dxgi']=names
    (folder/'cpu-check.json').write_text(json.dumps(rec,indent=2))
    if monitor:
        import live_stats
        meta=json.loads((folder/'run.json').read_text())
        load=monitor.save(folder,*live_stats.bounds(folder,meta))
        (folder/'load-check.json').write_text(json.dumps(load,indent=2))
        print('CPU load',load,flush=True)
    work=rec['work']
    print(args.mask,folder.name,rec['elapsed_ns']/1e9,rec['luid'],
          [work.get(k,0) for k in ('masked','plain','pop','growth','factor')],
          work.get('actions',{}).get('region',{}).get('applied',0),flush=True)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    for flag in ('ref','game-dir','save','user-dir'):
        parser.add_argument('--'+flag,type=Path,required=True)
    parser.add_argument('--mask',type=int,required=True)
    parser.add_argument('--audit',action='store_true')
    parser.add_argument('--priority',action='store_true',help='Run a separate block during a launch hold')
    parser.add_argument('--monitor-load',action='store_true',help='Measure non-game host CPU usage')
    run(parser.parse_args())
