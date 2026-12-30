"""Task 121 counters describe work consumed, not just a large allocation."""
from pathlib import Path
from tempfile import TemporaryDirectory
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import census_stats as cs
import census_compare as cc
import upstream_stats as us
import compare_patches as cp


def line(i, mode=27, **args):
    p = dict.fromkeys(cs.COUNT + list(cs.HIGH), 0)
    p.update(ms=i*1000, pid=7, mode=mode, mask=4, ordinal=1, uses_mapping=1, active=1,
             fail=0, luid=12, rows=5000*i, seen=4999*i, prefix=4900*i,
             packs=i, states=20*i, waves=i, wide=i, classified=100*i, selected=i,
             rounded=i, peak=5000, state_peak=800)
    p.update(args)
    return ' '.join(f'{k}={v}' for k, v in p.items())


class TestCensus(unittest.TestCase):
    def test_balanced_three_arm_pairs(self):
        rows = [dict(arm=x, elapsed_ns={'A': 108, 'B': 104, 'C': 100}[x]) for x in cc.ORDER]
        for a, b, expected in [('A','B',108/104), ('A','C',1.08), ('B','C',1.04)]:
            result = cc.compare_times(rows, a, b)
            self.assertEqual(result['ratios'], [expected]*4)
            self.assertEqual(result['wins'], 4)
            self.assertTrue(result['screen'])
        rows[2]['elapsed_ns'] = 140
        rows[3]['elapsed_ns'] = 120
        self.assertFalse(cc.compare_times(rows, 'A', 'C')['screen'])
        with self.assertRaises(ValueError):
            cc.compare_times(rows[1:], 'A', 'C')

    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        (self.folder/'clock_ms.txt').write_text('1000')
        (self.folder/'ticks.csv').write_text(
            '1,Processing Tick: 1836.8.1.0\n3,Processing Tick: 1836.8.2.0\n')
        self.meta = dict(start='1836-08-01', end='1836-08-02', pid=7, profile='tuned',
                         upstream='census-gpu', upstream_mask=4, upstream_device=1)

    def test_resident_bytes_and_fallback_are_separate(self):
        s = dict.fromkeys(cs.COUNT + cs.MASK + cs.BANK + cs.NARROW, 0)
        s.update(packs=1, rows=40, seen=60, prefix=40, rounded=6, repair=4, dense_in=2000,
                 dense_out=2200, bytes_in=800, bytes_out=400, sent_states=1, patched=100,
                 reused=50, saved_in=5, saved_out=10, device_peak=8000)
        runs = [dict(arm='C', work=s), dict(arm='C', work=s.copy())]
        report = cc.summarize(runs, 'C')
        self.assertEqual(report['input_reuse_share'],1/3)
        self.assertEqual(report['native_prefix_share'],2/3)
        self.assertEqual(report['qualified_nonzero_share'],0.6)
        self.assertEqual(report['peak_bank_bytes'],8000)
        self.assertEqual(report['wire_bytes_per_row'],30)
        self.assertEqual(report['wire_bytes_saved_by_packing'],240)
        del runs[1]['work']['saved_in']
        with self.assertRaises(ValueError):
            cc.summarize(runs, 'C')

    def test_actual_work(self):
        path = self.folder/'engine.csv.upstream'
        path.write_text('\n'.join(line(i) for i in range(1, 6)))
        out = us.evidence(self.folder, self.meta)
        self.assertEqual((out['waves'], out['wide'], out['prefix'], out['rows']), (2, 2, 9800, 10000))
        for change in (dict(prefix=9800), dict(pid=3), dict(ordinal=0), dict(fail=-1),
                       dict(luid=0), dict(stale=1), dict(mismatch=1), dict(checked=1)):
            path.write_text(line(2) + '\n' + line(4, **change))
            with self.assertRaises(ValueError):
                us.evidence(self.folder, self.meta)

    def test_diagnostics_and_copy(self):
        with self.assertRaises(ValueError):
            cs.parse(line(1, mode=25), self.meta, 25)
        with self.assertRaises(ValueError):
            cs.parse(line(1), self.meta | {'upstream_copy': True}, 27)
        for mode in ('census-cpu', 'census-local'):
            with self.assertRaises(ValueError):
                us.validate(mode, 4, True, 1, True)
        us.validate('census-check', 4, True, 1, True)
        self.assertIn('census-check', us.DIAGNOSTICS)
        self.assertEqual(cp.hotspot_pair('census-local', 'stock-loop', {}), ())
        live = dict(upstream='census-gpu', upstream_mask=4, upstream_device=0,
                    upstream_copy=True, uses_mapping=0)
        self.assertEqual(cp.hotspot_pair('census-stock-copy', 'census-gpu', live), ())
        with self.assertRaises(ValueError):
            cp.hotspot_pair('census-stock-gpu', 'census-gpu', live)
        with self.assertRaises(ValueError):
            cp.hotspot_pair('census-local', 'stock-loop', {'ai_schedule':'region-cpu'})

    def test_sparse_work_and_repairs(self):
        def record(i, mode=31, **extra):
            gpu = mode != 30
            fields = dict(candidates=80000*i, trimmed=47000*i, zero=13000*i,
                          values=20000*i, helpers=i*5, parallel=i, directory_ns=i*67,
                          dense_in=i*4000000, dense_out=i*3000000,
                          seen=5000*i, classified=40000*i, selected=25000*i,
                          rounded=19000*i, repair=100*i, checked=4900*i if mode==29 else 0,
                          prefix=0 if mode==29 else 4900*i, uses_mapping=int(gpu),
                          bytes_in=i*(24592+35000*8) if gpu else 0,
                          bytes_out=i*40000*8 if gpu else 0, waves=i if gpu else 0,
                          wide=i if gpu else 0, luid=12 if gpu else 0)
            return line(i, mode, **(fields | extra))

        path = self.folder/'engine.csv.upstream'
        for name, mode in [('check',29), ('cpu',30), ('gpu',31)]:
            meta = self.meta | {'upstream':'census-mask-'+name}
            path.write_text('\n'.join([record(2,mode), record(3,mode,seen=14000), record(4,mode)]))
            out = us.evidence(self.folder,meta)
            self.assertEqual(out['samples'],2)
            self.assertEqual((out['helpers'],out['repair'],out['values']), (10,200,40000))
        for change in (dict(bytes_in=0), dict(repair=30000), dict(values=99999),
                       dict(prefix=20001), dict(helpers=0), dict(parallel=6)):
            path.write_text(record(2)+'\n'+record(4,**change))
            with self.assertRaises(ValueError):
                us.evidence(self.folder, meta)
        with self.assertRaises(ValueError):
            us.validate('census-mask-cpu',4,True,1,True)
        self.assertIn('census-mask-check',us.DIAGNOSTICS)
