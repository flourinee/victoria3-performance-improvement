"""Offline telemetry checks. No CUDA driver, game or Windows counters needed."""
from pathlib import Path
import tempfile
import struct
import unittest
from unittest.mock import patch

import benchmark
import compare
import live_stats
import market_reuse
import v3
import vram


class LiveEvidence(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.meta = dict(live_market='gpu', market_device=0, profile='tuned',
                         custom_save=True, start='1836-08-01', end='1836-11-29', pid=42)
        (self.root/'ticks.csv').write_text('1,Processing Tick: 1836.8.1\n6,Processing Tick: 1836.11.29\n')
        (self.root/'clock_ms.txt').write_text('10000')
        self.artifact = self.root/'engine.csv.live'

    def write(self, **overrides):
        records = []
        for index in range(6):
            vals = {name:0 for name in live_stats.COUNTERS}
            vals.update(active=1, pid=42, mode=self.meta['live_market'], generation=1,
                        ms=11000+index*1000, device=0, requests=index*10,
                        misses=index*6, matches=index*4, applied=index*4,
                        published=index*2, checked=index, batches=index, items=index*2,
                        error=0)
            if index > 2:
                vals.update(overrides)
            records.append(' '.join(f'{k}={v}' for k,v in vals.items()))
        records.insert(3, records[2])  # duplicate snapshot in the same Windows clock quantum
        self.artifact.write_text('\n'.join(records))

    def test_pipeline_evidence(self):
        def write(**patches):
            lines=[]
            for i in range(6):
                values=dict.fromkeys(live_stats.COUNTERS+live_stats.PIPE_COUNTERS,0)
                values.update(active=1,pid=42,mode=self.meta['live_market'],generation=1,
                              ms=11000+i*1000,device=0,requests=10*i,misses=6*i,matches=4*i,
                              applied=4*i,checked=i,published=3*i,items=3*i,batches=i,
                              refs=10*i,updates=2*i,peak=3,graphs=1,replays=i,
                              h2d=i*256,d2h=i*128,cold=i*6,error=0,device_hits=i)
                if i==5:
                    values.update(patches)
                lines.append(' '.join(f'{k}={v}' for k,v in values.items()))
            self.artifact.write_text('\n'.join(lines))
        self.meta['live_market']='graph-gpu'
        write()
        r=live_stats.inspect(self.root,self.meta)
        self.assertEqual((r['peak_flight'],r['device_hits'],r['replays']),(3,5,5))
        for field,bad in [('peak',4),('updates',0),('device_hits',0),('replays',0),
                          ('cpu_items',1),('graphs',0),('refs',-1)]:
            with self.subTest(field=field), self.assertRaises(ValueError):
                write(**{field:bad})
                live_stats.inspect(self.root,self.meta)
        self.meta['live_market']='pipe-gpu'
        write()
        with self.assertRaises(ValueError):
            live_stats.inspect(self.root,self.meta)
        for mode in live_stats.PIPE_MODES:
            with self.assertRaises(ValueError):
                live_stats.validate_jobs(mode,1)

    def test_live(self):
        self.write()
        evidence=live_stats.inspect(self.root,self.meta)
        self.assertEqual(evidence['applied'],20)
        self.assertEqual(evidence['samples'],6)
        self.assertEqual(evidence['hit_fraction'],.4)
        self.assertEqual(evidence['mean_batch'],2)
        self.assertEqual(evidence['h2d'], 10*912)
        self.write(h2d=200, d2h=100, cold=30)
        with self.assertRaisesRegex(ValueError,'Incomplete transfer'):
            live_stats.inspect(self.root,self.meta)
        with self.assertRaises(ValueError):
            live_stats.inspect(self.root, {})

    def test_guardrails(self):
        for kwargs in [dict(mode='cpu'), dict(mismatch=1), dict(pid=4),
                       dict(device=3),dict(generation=2),dict(error=-1),dict(active=0),
                       dict(applied=0),dict(published=0),dict(ms=1000),dict(checked=0)]:
            with self.subTest(kwargs=kwargs), self.assertRaises(ValueError):
                self.write(**kwargs)
                live_stats.inspect(self.root,self.meta)
        with self.assertRaisesRegex(ValueError,'Shadow'):
            compare.conditions(dict(live_market='full-verify'))

    def test_jobs(self):
        self.meta.update(live_market='full-gpu', pop_jobs=7)
        self.write()
        with self.assertRaisesRegex(ValueError,'mask'):
            live_stats.inspect(self.root, self.meta)
        raw = self.artifact.read_text().splitlines()
        def sample(i):
            return (f' qual={i},{i},{i},{i},0,{i},{i},{i}'
                    f' mig={i},{i},{i},0,0,0,{i},{i} pol=0,0,0,0,0,0,0,0')
        lines = [line + sample(i) for i,line in enumerate(raw)]
        self.artifact.write_text('\n'.join(lines))
        jobs = live_stats.inspect(self.root, self.meta)['population']
        self.assertEqual(jobs['qual']['applied'], 6)
        self.assertEqual(jobs['mig']['applied'], 0)
        self.assertEqual(jobs['pol']['calls'], 0)
        for bad in [sample(0), sample(6).replace('mig=', 'mig=1,'),
                    sample(6).replace('qual=6,6,6,6,0', 'qual=6,6,6,6,1')]:
            self.artifact.write_text('\n'.join(lines[:-1] + [raw[-1] + bad]))
            with self.assertRaises(ValueError):
                live_stats.inspect(self.root, self.meta)

    @patch('v3.psutil.Popen')
    @patch('v3.check_game')
    def test_launcher(self, _, start):
        args = dict(test_args=['-handsoff'],trace=self.root/'engine.csv')
        with patch.dict(v3.os.environ, {'V3PERF_LIVE_MARKET':'gpu','V3PERF_LIVE_DEVICE':'0',
                                        'V3PERF_POP_JOBS':'7'}):
            v3.launch(v3.EXE,**args)
            self.assertNotIn('V3PERF_LIVE_MARKET',start.call_args.kwargs['env'])
            self.assertNotIn('V3PERF_POP_JOBS',start.call_args.kwargs['env'])
            for mask in range(1,8):
                v3.launch(v3.EXE,**args,live_market='full-gpu',pop_jobs=mask)
                self.assertEqual(start.call_args.kwargs['env']['V3PERF_POP_JOBS'],str(mask))
            for mode,mask in [('full-cpu',7),('gpu',1),('full-gpu',8),(None,2),('full-gpu',True)]:
                with self.assertRaises(ValueError):
                    v3.launch(v3.EXE,**args,live_market=mode,pop_jobs=mask)
            for mode in live_stats.MODES:
                v3.launch(v3.EXE,**args,live_market=mode,market_device=1)
                env=start.call_args.kwargs['env']
                self.assertEqual((env['V3PERF_LIVE_MARKET'],env['V3PERF_LIVE_DEVICE']),(mode,'1'))
        for kw in [dict(tuned=False),dict(cuda_capture=True),dict(market_device=-1)]:
            with self.assertRaises(ValueError):
                v3.launch(v3.EXE,**args,live_market='gpu',**kw)
        with self.assertRaises(ValueError):
            benchmark.replay('base',save=Path('unused.v3'),live_market='gpu')

    @patch('vram.shutil.which', return_value='nvidia-smi.exe')
    @patch('vram.subprocess.check_output')
    def test_vram_preflight(self, run, _):
        run.return_value = '16160\n16160\n16160\n'
        self.assertEqual(vram.preflight(6144), [16160]*3)
        for response in ['1337\n1659\n1661', '16160\n1200', '[N/A]', '']:
            run.return_value = response
            with self.subTest(response=response), self.assertRaises(RuntimeError):
                vram.preflight(6144)
        with self.assertRaises(ValueError):
            vram.preflight(0)

    def test_vram(self):
        name='pid_42_luid_0x00000000_0x000010A0_phys_0'
        self.assertEqual(vram.INSTANCE.fullmatch(name)[1],'42')
        self.assertIsNone(vram.INSTANCE.fullmatch(name+'junk'))
        file=self.root/'vram.csv'
        file.write_text('seconds,luid,node,dedicated,shared\n'
                        '0,0001,0,300,1\n1,0001,0,100,5\n1.5,0001,0,200,50\n'
                        '1,0002,0,800,29\n2,0002,0,700,4\n')
        a,b=vram.summary(self.root,1,2,{'0001':0,'0002':1})
        self.assertEqual((a['preload_peak'],a['dedicated_peak'],a['dedicated_median']),(300,200,150))
        self.assertEqual((b['adapter'],b['dedicated_peak'],b['shared_peak']),(1,800,29))
        self.assertTrue(a['complete'] and b['complete'])
        self.assertFalse(vram.summary(self.root,1,9,{})[0]['complete'])
        with self.assertRaises(ValueError):
            vram.summary(self.root,3,5,{})

    def test_reuse_includes_every_base_field(self):
        path=self.root/'sample.market'
        with path.open('wb') as f:
            f.write(market_reuse.HEADER.pack(market_reuse.MAGIC,960,65536,5,0))
            for delta,target,weight in [(1,1,3),(1,0,3),(2,0,3),(1,0,4),(1,0,4)]:
                data=struct.pack('<qII',200000,1,0)
                data+=market_reuse.ROW.pack(1,2,delta,weight,5,6,7,target,0)
                f.write(data.ljust(960,b'\x00'))
            f.truncate(24+960*65536)
        result=market_reuse.analyze(path)
        self.assertEqual((result['exact_unique'],result['full_unique'],result['basis_unique']),(4,3,2))
        self.assertEqual(result['basis_repeated_within'][1],3)
        path.write_bytes(b'bad')
        with self.assertRaises(ValueError):
            market_reuse.analyze(path)
