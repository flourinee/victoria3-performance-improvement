"""Crossover reports retain failed controls and every CPU fallback."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import census_pairs as pairs
import census_stats
import phase_stats


class Pairs(unittest.TestCase):
    def test_order_and_failed_controls(self):
        rows = [dict(arm=x, elapsed_ns={'A':100,'B':115,'C':105}[x],issues={},
                     work={'seen':20,'prefix':15,'packs':1}) for x in 'ABCCBACBAABC']
        result=pairs.summarize(rows)
        self.assertTrue(result['comparable'])
        self.assertEqual(result['gpu_vs']['same_algorithm_cpu']['wins'],4)
        self.assertEqual(result['gpu_vs']['default_cpu']['wins'],0)
        self.assertEqual(result['groups']['cuda']['delivered'],0.75)
        rows[2]['issues']['checkpoint']=True
        result=pairs.summarize(rows)
        self.assertEqual(result['use'],'timing_only')
        short = pairs.brief(result)
        self.assertIn('timing_only',short)
        self.assertIn('wins=4/4',short)
        self.assertNotIn('checkpoint',short)
        self.assertEqual(result['problems'],[dict(run=3,checkpoint=True)])
        self.assertEqual(len(result['groups']['cuda']['seconds']),4)
        self.assertFalse(pairs.summarize([r for r in rows if r['arm']!='A'])['comparable'])
        with self.assertRaises(ValueError):
            pairs.summarize(rows[:-1])
        rows[1],rows[2]=rows[2],rows[1]
        with self.assertRaises(ValueError):
            pairs.summarize(rows)

    def test_sparse_intervals(self):
        x=dict(waves=1,packs=1,cached=0,rows=100,seen=100,values=100,candidates=110,
               trimmed=8,zero=2,patched=15,reused=385,retained=470,saved_in=5,saved_out=11,
               run_count=3,delta_words=14,read_rows=100,spans=5,type_hits=94,
               suffix_rows=12,qual_changed=6,sent_states=1,skipped_jobs=2,device_peak=16384,
               bytes_in=72+8*(15+3-5),bytes_out=8*(30-11))
        self.assertTrue(census_stats.settled(x,29))
        for change in [dict(delta_words=16),dict(run_count=4),dict(qual_changed=15),
                       dict(type_hits=96),dict(read_rows=90),dict(suffix_rows=101),
                       dict(bytes_in=x['bytes_in']-24),dict(bytes_out=x['bytes_out']+1)]:
            self.assertFalse(census_stats.settled(x | change,29))

    def test_shared_mask(self):
        from tempfile import TemporaryDirectory
        with TemporaryDirectory() as root:
            folder=Path(root)
            (folder/'clock_ms.txt').write_text('0')
            (folder/'ticks.csv').write_text('1,Processing Tick: 1881.1.1.0\n5,Processing Tick: 1881.1.2.0\n')
            meta=dict(profile='tuned',custom_save=True,pid=10,upstream_device=0,
                      start='1881-01-01',end='1881-01-02')
            def line(i, added=0):
                metrics=dict(ms=1000*i,pid=10,mode=48,mask=1,ordinal=0,active=1,fail=0,
                             groups=i,levels=3*i,queries=3*i,attempts=8*i,edges=17*i,visited=3*i,
                             shared=12*i+added,present=11*i,checked=0,applied=8*i,fallback=0,ns=7000*i)
                return ' '.join(f'{k}={v}' for k,v in metrics.items())
            path=folder/'engine.csv.upstream'
            path.write_text(line(1)+'\n'+line(4))
            self.assertEqual(phase_stats.weight_evidence(folder,meta,48)['shared'],36)
            path.write_text(line(1)+'\n'+line(4,20))
            with self.assertRaises(ValueError):
                phase_stats.weight_evidence(folder,meta,48)
