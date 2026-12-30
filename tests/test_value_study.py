"""Read-only profiling may not be confused with player-mode speed evidence."""
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import benchmark
import value_study as study
import v3


class ValueStudy(unittest.TestCase):
    adapter = {'ordinal':1, 'luid':'000000000000000a', 'render_luid':'000000000000000a'}
    text = """[value.device]
ordinal=1 luid=10 error=0 finalized=1 head=4 tail=4 drop=0 waves=1 peak=4 mixed=1 down=32
goods_masks,127,0,0,0,0,0,0,1

[value.paths]
kind,offered,rejected,checked,resident_errors,full_errors,cpu_errors,retained,within
0,1,0,1,0,0,0,0,0
1,1,0,1,0,0,0,0,0
2,2,0,2,0,0,0,1,1

"""

    def test_complete(self):
        result = study.device(self.text, self.adapter, 1, 2)
        self.assertEqual(result['paths']['investment']['retained'], 1)
        self.assertEqual(result['masks'][7], 1)

    def test_failure_evidence(self):
        for src, dst in [('tail=4','tail=3'), ('luid=10','luid=11'), ('down=32','down=24'),
                         ('drop=0','drop=1'), ('finalized=1','finalized=0'), ('127,','125,'),
                         ('2,2,0,2,0,0,0,1,1','2,2,0,2,0,1,0,1,1'),
                         ('2,2,0,2,0,0,0,1,1','2,2,0,2,0,0,0,1,2')]:
            with self.subTest(src=src), self.assertRaises(ValueError):
                study.device(self.text.replace(src, dst), self.adapter, 1, 2)

    @patch('v3.psutil.Popen')
    @patch('v3.check_game')
    def test_profile_environment(self, _, proc):
        options = dict(test_args=['-handsoff'], trace=Path('engine.csv'), market_device=1)
        for variant, code in [('timing','1'),('shadow','2'),('shared','3'),('producers','4'),
                              ('columns','5'),('routes','6')]:
            v3.launch(v3.EXE, **options, value_study=variant, value_start=94)
            env = proc.call_args.kwargs['env']
            self.assertEqual(env['V3PERF_WALL_WIN'],'94,574')
            self.assertEqual(env['V3PERF_VALUE_DEVICE'],'1')
            self.assertEqual(env['V3PERF_VALUE_STUDY'],code)
            self.assertEqual(int(env['V3PERF_TASK_TEST']),study.weekly.PROFILE)
        with patch.dict(v3.os.environ, V3PERF_VALUE_STUDY='2', V3PERF_VALUE_DEVICE='1'):
            v3.launch(v3.EXE, **options)
            self.assertNotIn('V3PERF_VALUE_STUDY',proc.call_args.kwargs['env'])
            self.assertNotIn('V3PERF_VALUE_DEVICE',proc.call_args.kwargs['env'])

    def test_modes_are_explicit(self):
        for opts in [dict(tuned=False),dict(ordered_batch='verify'),dict(upstream='cpu'),
                     dict(live_market='gpu'),dict(cuda_capture=True),dict(market_device=-1)]:
            with self.subTest(opts=opts), self.assertRaises(ValueError):
                v3.launch(v3.EXE,test_args=['-handsoff'],trace=Path('engine.csv'),
                          value_study='timing',value_start=123,**opts)
        for variant in v3.VALUE_STUDIES:
            with self.assertRaises(ValueError):
                benchmark.replay('base',save=Path('input.v3'),value_study=variant)
            with self.assertRaises(ValueError):
                benchmark.replay('tuned',value_study=variant)

    def test_contiguous_columns(self):
        text = """[producer.device]
ordinal=1 luid=10 error=0 finished=1

[producer.lanes]
lane,attempts,excluded,changed,published,head,tail,dropped,cancelled,batches,rows,peak,splits,cpu_ms,pack_ms,staged_ms,direct_ms,cpu_diff,staged_diff,direct_diff
0,5,0,0,12,12,12,0,0,2,12,7,0,0.2,0.1,0.3,0.4,0,0,0
1,4,1,1,6,8,8,0,2,1,6,6,0,0.2,0.1,0.3,0.4,0,0,0
2,5,0,0,5,5,5,0,0,1,5,5,0,0.2,0.1,0.3,0.4,0,0,0

"""
        result = study.columns(text, self.adapter)
        self.assertEqual(result['lanes']['state_merge']['cancelled'],2)
        for source, bad in [('finished=1','finished=0'),('luid=10','luid=20'), ('12,12,12','12,12,13'),
                            ('8,8,0,2','8,8,0,1'),('0.4,0,0,0','0.4,0,0,1'),
                            ('0.4,0,0,0','0.4,0,1,0'),('0.4,0,0,0','0.4,1,0,0')]:
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                study.columns(text.replace(source,bad),self.adapter)
