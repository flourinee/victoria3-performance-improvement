"""Validate raw QPC rows against the independent aggregate counters."""
from datetime import datetime
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import weekly_profile as wp


class WeeklyProfile(unittest.TestCase):
    wall = """# wall_profile qpf=1000 win=3,4 task_ovf=0
# ==== [window] ticks=1 wall_span_ms=31.000

[window.stages]
stage,calls,total_ms,avg_ms,max_ms
task_sum_1480100,2,17,8.5,10
exec_total_0cb3dd0,1,21,21,21

[window.tasks]
task_key,calls,total_ms,active_ms,yield_ms,parallel_ms,dtor_wait_ms,max_ms
0xaa,2,17,10,4,3,2,10

"""
    detail = """# rows=3 capacity=8 qpf=1000
tick,key,start,total,yield,parallel,wait,nested
3,aa,1000,10,2,2,1,0
3,aa,1011,7,2,1,1,0
3,0,999,21,0,0,0,0
"""

    def read(self, detail, wall):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp)
            (p / wp.WALL).write_text(wall, encoding='utf8')
            (p / (wp.WALL + '.rows')).write_text(detail, encoding='utf8')
            return wp.read_events(p, {3: datetime(1936, 2, 1)}, 3, {0xaa: {}})

    def test_accounting(self):
        groups, ticks, _, scale, wall = self.read(self.detail, self.wall)
        self.assertEqual((len(groups[0xaa]), ticks[3], scale, wall), (2, (999,21), 1, 31))

    def test_reject_bad_rows(self):
        for before, after in [('capacity=8','capacity=2'), ('rows=3','rows=4'),
                              ('1011','1001'), ('999,21','1002,21'), ('3,aa','4,aa'),
                              ('3,aa','3,ab'), ('1,0\n','1,1\n'), ('qpf=1000','qpf=2000')]:
            with self.subTest(before=before), self.assertRaises(ValueError):
                self.read(self.detail.replace(before, after), self.wall)

    def test_reject_inconsistent_summaries(self):
        for before, after in [('win=3','win=2'),('task_ovf=0','task_ovf=1'),
                              ('2,17','2,18'),('ticks=1','ticks=0'),('0xaa,2','0xaa,3')]:
            with self.subTest(before=before), self.assertRaises(ValueError):
                self.read(self.detail, self.wall.replace(before, after))

    def test_week_uses_game_calendar(self):
        self.assertEqual(wp.classify(datetime(1936, 3, 1)), 'week')
        self.assertEqual(wp.classify(datetime(1936, 3, 2)), 'daily')
        self.assertEqual(wp.classify(datetime(1936, 3, 1, 6)), 'other')
