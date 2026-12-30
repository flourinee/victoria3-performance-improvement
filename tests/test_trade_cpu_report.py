from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import trade_cpu_report as report


def row(arm,seconds):
    n=0 if arm=='up' else int(arm)
    return dict(year=1904,arm=arm,renderer='DX11',workers=[12,6],mods=3,dlc=1,
                cmd=[],build='release' if arm=='up' else 'trial',
                work=dict(mask=n,empty=n&1,factor=n&2,pair=n&4,bad=0),
                seconds=seconds,weekly=seconds/4,same=True,added=0,removed=0)


class TrialReport(unittest.TestCase):
    def test_reverse_order_and_selection(self):
        times={'0':100,'1':98,'2':101,'4':97}
        group=[row(a,times[a]) for seq in report.SEQUENCES for a in seq]
        summary=report.screen(group)
        self.assertEqual(report.selected(summary),5)
        self.assertEqual(summary['1']['wins'],4)
        self.assertAlmostEqual(summary['1']['speed'],100/98)
        group[0]['same']=False
        self.assertFalse(report.screen(group)['1']['strict'])

    def test_wrong_arm_rejected(self):
        group=[row(a,100) for a in report.SEQUENCES[0]]
        for field,value in [('bad',1),('empty',0),('factor',42),('mask',2)]:
            with self.subTest(field=field),self.assertRaises(ValueError):
                bad=[*group];bad[1]=dict(group[1],work={**group[1]['work'],field:value})
                report.screen(bad)
        with self.assertRaises(ValueError):report.screen(group*2)

    def test_reference_and_candidate_are_separate(self):
        group=[row(a,100) for a in ['up','3','3','up']]
        group[0]['removed']=1
        self.assertFalse(report.summarize(group,'up','3')['strict'])
        group[0]['build']='trial'
        with self.assertRaises(ValueError):report.summarize(group,'up','3')
