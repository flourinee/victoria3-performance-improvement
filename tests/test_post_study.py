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

    def test_scope_trace(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d)/'v3perf_error.log'
            snap = benchmark.session_log_snapshot([p])
            lines = ['=====', 'pid=37', 'stage=runtime', 'reason=session_exit',
                     '[scope_study] mode=4 direct=17 group_hits=3 incorrect=0 proof_errors=0']
            meta = dict(scope_study=4)
            p.write_text('\n'.join(lines))
            with self.assertRaisesRegex(ValueError, 'Incomplete'):
                benchmark.study_evidence(snap,37,meta)
            for name in ('ai','marks','dispatch','score','kind1','country','markets','states','proof','supply'):
                lines.append(f'[scope_{name}] n=11 batches=3 seen=3 width=10 jobs=10 overlaps=0 '
                             'mismatch=0 rows=5 reads=5 unmatched=0 excess=0 changed=0 '
                             'duplicate=1 registrations=3 already=1 accepted=4')
            p.write_text('\n'.join(lines))
            self.assertIn('direct=17',benchmark.study_evidence(snap,37,meta))
            self.assertEqual(meta['scope_details']['country']['n'],'11')
            for name,key,value in [('states','jobs','11'),('dispatch','overlaps','1'),
                                   ('supply','reads','4'),('ai','excess','1'),('marks','already','-1')]:
                with self.subTest(name=name,key=key),self.assertRaises(ValueError):
                    details=meta['scope_details']
                    benchmark.scope_coverage({**details,name:{**details[name],key:value}})
            with self.assertRaisesRegex(ValueError,'diagnostics'):
                compare.conditions(meta)
            with self.assertRaisesRegex(ValueError,'diagnostics'):
                compare.conditions(dict(study_counters=lines[4]))

    @patch('v3.psutil.Popen')
    @patch('v3.check_game')
    def test_scope_launch(self, _, start):
        args = dict(test_args=['-handsoff'],trace=Path('engine.csv'))
        for n in range(5):
            v3.launch(v3.EXE,**args,scope_study=n)
            self.assertEqual(start.call_args.kwargs['env']['V3PERF_SCOPE_STUDY'],str(n))
        for opts in [dict(scope_study=True),dict(scope_study=5),dict(scope_study=0,post_study=0),
                     dict(scope_study=1,live_market='full-gpu'),dict(scope_study=2,tuned=False)]:
            with self.assertRaises(ValueError):
                v3.launch(v3.EXE,**args,**opts)
