"""The CPU screen must retain slow valid runs and isolate marginal benefits."""
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'scripts'))
import cpu_report as report
import cpu_load
from cpu_bench import endpoints, receipts


class TrialTest(unittest.TestCase):
    def test_load_excludes_game(self):
        with tempfile.TemporaryDirectory() as directory:
            root=Path(directory)
            (root/'system-load.csv').write_text(''.join(
                f'{100+i},{4*i},{i}\n' for i in range(4)))
            (root/'data.csv').write_text(''.join(
                f'{i/5},{100+i/5},0,0,0,0,{i/5},0\n' for i in range(11)))
            measured=cpu_load.measure(root,0,2,12)
            self.assertEqual((measured['system'],measured['outside']),(75,50))
            (root/'system-load.csv').write_text('100,0,0\n103,12,3\n')
            with self.assertRaises(ValueError):
                cpu_load.measure(root,0,2,12)

    def test_positive_selection_and_removal(self):
        times={0:110,1:100,2:119,4:108,8:110,16:121}
        rows=[(k,times[k]) for k in report.order(report.SINGLES)]
        single=report.summary(rows,report.SINGLES)
        self.assertEqual(single['positive_mask'],5)
        self.assertTrue(single['singles'][0]['goal'])
        self.assertFalse(single['singles'][2]['screen'])
        arms=report.combinations(single['singles'])
        self.assertEqual(arms,[0,4,1,5])
        times[5]=102
        combo=report.summary([(k,times[k]) for k in report.order(arms)],arms)
        self.assertAlmostEqual(combo['leave_one_out'][1]['median'],108/102)
        self.assertAlmostEqual(combo['leave_one_out'][4]['median'],100/102)
        self.assertAlmostEqual(combo['removal'][4]['median'],102/100)
        self.assertEqual(report.combinations([single['singles'][0]]),[0,1])
        direct=report.summary([(k,100 if k==1 else 105) for k in report.order([1,31])],[1,31])
        self.assertAlmostEqual(direct['direct']['median'],100/105)

    def test_order_effects(self):
        rows=list(zip(report.order([0,1]),[110,90,90,110,110,100,100,110]))
        out=report.compare_pair(rows,0,1)
        self.assertTrue(out['positive'])
        self.assertFalse(out['consistent'])
        self.assertFalse(out['screen'])
        self.assertEqual(out['wins'],2)
        with self.assertRaises(ValueError):
            report.summary(rows[:-1],[0,1])
        with self.assertRaises(ValueError):
            report.compare_pair(rows[:4]*2,0,1)
        with self.assertRaises(ValueError):
            report.order([0,1,1])

    def test_activity_and_invalid_receipts(self):
        with tempfile.TemporaryDirectory() as d:
            root=Path(d)
            line=('ms=8 pid=17 mask=2 audit=0 fault=0 masked=10 plain=0 pop=0 lanes=0 '
                  'growth=0 factor=0 refused=0')
            path=root/'engine.csv.cpu'
            path.write_text(line)
            self.assertEqual(receipts(root,17,2,False)['masked'],10)
            for key,word in [('mask=2','mask=3'),('pid=17','pid=19'),('audit=0','audit=1'),
                             ('masked=10','masked=0'),('fault=0','fault=1'),('growth=0','growth=20')]:
                path.write_text(line.replace(key,word))
                with self.assertRaises(ValueError):
                    receipts(root,17,2,False)
            with self.assertRaises(ValueError):
                receipts(root,17,0,False)
            (root/'ticks.csv').write_text('1.000,Processing Tick: 1836.8.1\n')
            with self.assertRaises(ValueError):
                endpoints(root,{'start':'1836-08-01','end':'1836-11-29'})
