"""Resident result receipts and benchmark-only adapter selection."""
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import resident_stats as rs
import resident_compare as comparison
import upstream_stats as us
import v3


def sample(i, code=34, **override):
    record = dict.fromkeys(rs.FIELDS, 0)
    record.update(pid=8, mode=code, ordinal=0, mask=5, active=1, fail=0, ms=i*1000,
                  population=5*i, markets_seen=i, words_seen=30*i, patches=10*i,
                  pop_jobs=4*i, sum_jobs=2*i, blend_jobs=3*i, market_reads=12*i,
                  batches=2*i, launches=5*i, upload=16*21*i, download=8*13*i, luid=42)
    for name in rs.PATHS:
        record[name] = f'{i},{i},0,0' if code == 32 else f'{i},0,{i},0'
    record.update(override)
    return ' '.join(f'{k}={v}' for k,v in record.items())


class Resident(unittest.TestCase):
    def test_order_and_attribution(self):
        times = dict(S=109, C=104, G=105, A=101, X=100)
        rows = [(k, times[k], {}) for k in comparison.ORDER]
        for left,right in ('SC','SG','SA','SX','CG','AX','GX'):
            result = comparison.pair(rows,left,right)
            self.assertEqual(result['ratios'],[times[left]/times[right]]*4)
        self.assertTrue(comparison.pair(rows,'S','X')['screen'])
        self.assertFalse(comparison.pair(rows,'A','X')['screen'])
        with self.assertRaises(ValueError):
            comparison.pair(rows[1:],'S','G')
        with self.assertRaises(ValueError):
            comparison.evaluate({},None,[])

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        (self.root/'clock_ms.txt').write_text('1000')
        (self.root/'ticks.csv').write_text('1,Processing Tick: 1836.8.1.0\n3,Processing Tick: 1836.8.2.0\n')
        self.meta = dict(profile='tuned', upstream='resident-gpu', upstream_device=0,
                         upstream_mask=5, pid=8, start='1836-08-01', end='1836-08-02')

    def test_complete_packets(self):
        file = self.root/'engine.csv.upstream'
        file.write_text('\n'.join((sample(2),sample(3,download=303),sample(4))))
        out = us.evidence(self.root,self.meta)
        self.assertEqual(out['samples'],2)
        self.assertEqual(out['investment']['used'],2)
        for override in (dict(investment='4,0,2,2'),dict(need='4,1,3,0'),dict(luid=0),
                         dict(download=99),dict(mismatch=1),dict(fail=-4),dict(stale=1)):
            file.write_text(sample(2)+'\n'+sample(4,**override))
            with self.assertRaises(ValueError):
                us.evidence(self.root,self.meta)

    def test_explicit_options(self):
        self.assertIn('resident-check',us.DIAGNOSTICS)
        us.check_options('resident-gpu','region-cpu',None)
        with self.assertRaises(ValueError):
            us.check_options('resident-check','region-cpu',None)
        with self.assertRaises(ValueError):
            us.validate('resident-gpu',5,True,0,True)
        for invalid in ('00','0'*16,'f'*15+'z',1):
            with self.assertRaises(ValueError):
                v3.launch(Path('none'), test_args=['isolated'], trace=Path('trace'), render_luid=invalid)

    def test_write_set_and_bytes(self):
        self.assertIn('change-check', us.DIAGNOSTICS)
        rows = [(k, 90 if k=='J' else 100, {}) for k in comparison.CHANGE_ORDER]
        for key in ('SJ','GJ','DJ'):
            self.assertEqual(comparison.pair(rows,*key)['wins'], 4)
        self.meta['upstream'] = 'change-gpu'
        path = self.root/'engine.csv.upstream'

        def delta(i, **bad):
            fields = dict.fromkeys(rs.CHANGES, 0)
            # Four changed rows, 112 bytes instead of a standard header + four keys.
            fields.update(intents=10*i, merged=6*i, delta_rows=4*i, delta_jobs=4*i,
                          delta_batches=i, delta_bytes=112*i, state_marks=2*i, deferred=i,
                          upload=(16*16+112)*i, peak_wait_ns=50)
            fields.update(bad)
            return sample(i,38,**fields)

        path.write_text(delta(2)+'\n'+delta(4))
        data = us.evidence(self.root,self.meta)
        self.assertEqual((data['merged'],data['delta_bytes'],data['peak_wait_ns']), (12,224,50))
        for bad in (dict(intents=22),dict(upload=1),dict(delta_jobs=18),dict(blocked=4)):
            path.write_text(delta(2)+'\n'+delta(4,**bad))
            with self.assertRaises(ValueError):
                us.evidence(self.root,self.meta)
