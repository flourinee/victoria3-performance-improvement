import tempfile
import unittest
from pathlib import Path

import need_stats
import resident_compare
import upstream_stats


class NeedEvidence(unittest.TestCase):
    def setUp(self):
        tmp=tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root=Path(tmp.name)
        (self.root/'clock_ms.txt').write_text('1000')
        (self.root/'ticks.csv').write_text('1,Processing Tick: 1836.8.1.0\n3,Processing Tick: 1836.8.2.0\n')
        self.meta=dict(pid=8,profile='tuned',custom_save=True,upstream='needs-gpu',
                       upstream_device=0,upstream_mask=1,start='1836-08-01',end='1836-08-02')

    def sample(self,i,**override):
        data=dict.fromkeys(need_stats.HEADER+need_stats.FIELDS+need_stats.PEAK,0)
        data.update(ms=i*1000,pid=8,mode=41,mask=1,luid=42,active=1,mapped=1,calls=i,
                    applied=i,rows=10*i,terms=40*i,items=4*i,columns=3*i,submitted=i,
                    upload=2000*i,download=24*i,launches=i,pack_ns=2*i,service_ns=3*i,
                    peak_rows=10,peak_states=1,peak_terms=40)
        data.update(override)
        return ' '.join(f'{k}={v}' for k,v in data.items())

    def test_only_final_outputs(self):
        path=self.root/'engine.csv.upstream'
        path.write_text(self.sample(2)+'\n'+self.sample(3,calls=4)+'\n'+self.sample(4))
        out=upstream_stats.evidence(self.root,self.meta)
        self.assertEqual((out['samples'],out['rows'],out['download']),(2,20,48))
        for bad in (dict(pid=9),dict(submitted=2),dict(mismatch=1),dict(download=128),
                    dict(upload=1),dict(luid=43),dict(checked=1),dict(fail=5),dict(mapped=0)):
            path.write_text(self.sample(2)+'\n'+self.sample(4,**bad))
            with self.assertRaises(ValueError):
                upstream_stats.evidence(self.root,self.meta)

    def test_mirrored_and_isolated(self):
        rows=[(k,90 if k=='P' else 100,{}) for k in resident_compare.NEED_ORDER]
        for pair in ('SP','NP'):
            self.assertTrue(resident_compare.pair(rows,*pair)['screen'])
        with self.assertRaises(ValueError):
            upstream_stats.validate('needs-cpu',1,True,0,True)
        with self.assertRaises(ValueError):
            upstream_stats.check_options('needs-gpu','region-cpu',None)
        self.assertIn('needs-check',upstream_stats.DIAGNOSTICS)
        self.assertFalse(need_stats.complete(dict(calls=2,checked=0,applied=1,fallback=0),41))

    def test_persistent_handoff(self):
        self.meta['upstream']='persistent-gpu'
        path=self.root/'engine.csv.upstream'
        def record(i,**override):
            fields=dict(mode=43,posted=i,repeated=i,peak_serial=3,ready_at_return=i,
                        flight_ns=10*i,late_cpu=0,peak_states=0,upload=504*i)
            fields.update(override)
            return self.sample(i,**fields)
        path.write_text(record(2)+'\n'+record(4))
        out=upstream_stats.evidence(self.root,self.meta)
        self.assertEqual((out['repeated'],out['ready_at_return'],out['peak_serial']),(2,2,3))
        for bad in (dict(mapped=0),dict(posted=3),dict(repeated=2),dict(peak_serial=1),
                    dict(upload=2017),dict(late_cpu=1),dict(ready_at_return=5)):
            path.write_text(record(2)+'\n'+record(4,**bad))
            with self.assertRaises(ValueError):
                upstream_stats.evidence(self.root,self.meta)
        rows=[(k,90 if k=='R' else 100,{}) for k in resident_compare.STREAM_ORDER]
        for key in ('SR','PR','NR'):
            self.assertEqual(resident_compare.pair(rows,*key)['wins'],4)
        with self.assertRaises(ValueError):
            upstream_stats.validate('persistent-gpu',1,True,0,True)
        self.assertIn('persistent-check',upstream_stats.DIAGNOSTICS)
