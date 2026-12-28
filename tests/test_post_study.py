from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import benchmark
import compare
import v3


class ProbeTests(unittest.TestCase):
    def test_log(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d)/'v3perf_error.log'
            entry = '=====\npid=15\nstage=runtime\nreason=session_exit\n[post_study] mask=1 empty=5 delegated=2\n'
            p.write_text(entry)
            snapshot = benchmark.session_log_snapshot([p])
            with self.assertRaises(ValueError):
                benchmark.study_evidence(snapshot, 15, dict(post_study=1))
            with p.open('a') as f:
                f.write(entry)
            self.assertIn('empty=5',benchmark.study_evidence(snapshot, 15, dict(post_study=1)))
            for pid,meta in [(11,dict(post_study=1)),(15,dict(post_study=2)),
                             (15,dict(producer_window='values'))]:
                with self.assertRaises(ValueError):
                    benchmark.study_evidence(snapshot,pid,meta)

    @patch('v3.psutil.Popen')
    @patch('v3.check_game')
    def test_launcher(self, _, start):
        base=dict(test_args=['-handsoff'],trace=Path('engine.csv'))
        for mode,value in [('clock','1'),('values','2')]:
            v3.launch(v3.EXE,**base,producer_window=mode)
            env=start.call_args.kwargs['env']
            self.assertEqual(env['V3PERF_PRODUCER_WINDOW'],value)
            self.assertNotIn('V3PERF_POST_STUDY',env)
            with self.assertRaisesRegex(ValueError,'diagnostics'):
                compare.conditions(dict(producer_window=mode))
        for mask in range(4):
            v3.launch(v3.EXE,**base,post_study=mask)
            self.assertEqual(start.call_args.kwargs['env']['V3PERF_POST_STUDY'],str(mask))
        for config in [dict(post_study=5), dict(post_study=True),
                       dict(post_study=1,producer_window='clock'),dict(producer_window='other'),
                       dict(live_market='gpu',post_study=0),dict(tuned=False,post_study=0)]:
            with self.assertRaises(ValueError):
                v3.launch(v3.EXE,**base,**config)
        with self.assertRaises(ValueError):
            benchmark.replay('tuned',post_study=2)
        with self.assertRaises(ValueError):
            benchmark.replay('base',save=Path('unused.v3'),producer_window='values')
