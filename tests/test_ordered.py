from pathlib import Path
import unittest
from unittest.mock import patch

import benchmark
import compare
import v3


class OrderedTests(unittest.TestCase):
    @patch('v3.psutil.Popen')
    @patch('v3.check_game')
    def test_launch(self, _, start):
        key = 'V3PERF_ORDERED_BATCH'
        test = dict(test_args=['-handsoff'], trace=Path('engine.csv'))
        with patch.dict(v3.os.environ, {key: '3'}):
            v3.launch(v3.EXE)
            self.assertNotIn(key, start.call_args.kwargs['env'])
            v3.launch(v3.EXE, **test)
            self.assertNotIn(key, start.call_args.kwargs['env'])
        for mode, number in v3.ORDERED.items():
            v3.launch(v3.EXE, **test, ordered_batch=mode)
            self.assertEqual(start.call_args.kwargs['env'][key], str(number))
        for conflict in [dict(tuned=False), dict(trace=None), dict(test_args=()), dict(market_device=1),
                         dict(cuda_capture=True), dict(live_market='gpu'), dict(pop_jobs=1),
                         dict(post_study=0), dict(producer_window='clock'), dict(scope_study=0)]:
            with self.assertRaises(ValueError):
                v3.launch(v3.EXE, **(test | conflict), ordered_batch='gpu')
        with self.assertRaises(ValueError):
            benchmark.replay('tuned', ordered_batch='gpu')
        with self.assertRaises(ValueError):
            benchmark.replay('base', save=Path('unused.v3'), ordered_batch='gpu')

    def test_evidence(self):
        line = ('[ordered] mode=3 error=0 scores=1 vectors=5 decoded=11 forecasts=1 predicted=2 '
                'queued=5 batches=1 computed=5 price=22 market=11 prices_checked=0 markets_checked=0 '
                'prices_used=2 markets_used=1 stale=0 bad_order=0 mismatch=0 late=30 h2d=1400')
        meta = dict(ordered_batch='gpu', ordered_counters=line, custom_save=True, vram_stats=True,
                    profile='tuned')
        self.assertEqual(compare.ordered_evidence(meta)['computed'], 5)
        for k, v in [('error', -1), ('mode', 2), ('stale', 1), ('mismatch', 1), ('bad_order', 1),
                     ('prices_checked', 1), ('markets_used', 0), ('price', 0), ('batches', 0)]:
            parts = [f'{k}={v}' if s.startswith(k+'=') else s for s in line.split()]
            with self.subTest(k=k), self.assertRaises(ValueError):
                compare.conditions(dict(meta, ordered_counters=' '.join(parts)))
        shadow = line.replace('mode=3', 'mode=2').replace('checked=0', 'checked=1')
        shadow = shadow.replace('prices_used=2 markets_used=1', 'prices_used=0 markets_used=0')
        shadow = shadow.replace('late=30', 'late=31 nonzero=1')
        check = dict(meta, ordered_batch='verify', ordered_counters=shadow)
        self.assertEqual(benchmark.ordered_evidence(check, allow_shadow=True)['markets_checked'], 1)
        with self.assertRaisesRegex(ValueError, 'Shadow'):
            compare.conditions(check)
        for override in [dict(ordered_batch='cpu'), dict(ordered_batch='verify'),
                         dict(ordered_batch='eager-verify'), dict(ordered_counters=''),
                         dict(ordered_counters=line+' mode=3'), dict(vram_stats=False),
                         dict(live_market='auto-gpu'), dict(ordered_batch=None)]:
            with self.assertRaises(ValueError):
                compare.conditions(meta | override)

    @patch('v3.psutil.Popen')
    @patch('v3.check_game')
    def test_depth_and_streams(self, _, start):
        args = dict(test_args=['-handsoff'], trace=Path('engine.csv'))
        with patch.dict(v3.os.environ, V3PERF_ORDERED_DEPTH='64', V3PERF_ORDERED_STREAMS='8'):
            v3.launch(v3.EXE)
            self.assertNotIn('V3PERF_ORDERED_DEPTH', start.call_args.kwargs['env'])
            self.assertNotIn('V3PERF_ORDERED_STREAMS', start.call_args.kwargs['env'])
        for d in v3.DEPTHS:
            for s in v3.STREAMS:
                v3.launch(v3.EXE, **args, ordered_batch='gpu', ordered_depth=d, ordered_streams=s)
                self.assertEqual(start.call_args.kwargs['env']['V3PERF_ORDERED_DEPTH'], str(d))
                self.assertEqual(start.call_args.kwargs['env']['V3PERF_ORDERED_STREAMS'], str(s))
        for mode, d, s in [('eager', 8, 3), ('cpu', 0, 8), (None, 8, 3), ('gpu', 4, 8),
                           ('gpu', 8, 5), ('gpu', False, 3), ('verify', 64, 8.0)]:
            with self.assertRaises(ValueError):
                v3.launch(v3.EXE, **args, ordered_batch=mode, ordered_depth=d, ordered_streams=s)

    def test_window_samples(self):
        import tempfile
        from ordered_stats import ordered_window, SAMPLED
        meta = dict(ordered_batch='gpu', ordered_depth=16, ordered_streams=6, pid=15)

        def sample(ms, scale):
            row = dict.fromkeys(SAMPLED, 0)
            row.update(price=12*scale, market=6*scale, first_total=6*scale, first_ready=2*scale,
                       late=12*scale, pid=15, ms=ms, epoch=1, active=1, error=0, mismatch=0,
                       bad_order=0, stale=0, mode=3, depth=16, streams=6)
            return '[ordered] ' + ' '.join(f'{key}={val}' for key, val in row.items())

        with tempfile.TemporaryDirectory() as d, patch('live_stats.bounds', return_value=(1, 3)):
            folder = Path(d)
            (folder/'clock_ms.txt').write_text('100')
            trace = folder/'engine.csv.ordered'
            lines = [sample(500, 0), sample(1200, 1), sample(3000, 2), sample(3400, 3)]
            trace.write_text('\n'.join(lines))
            result = ordered_window(folder, meta)
            self.assertEqual(result['samples'], 2)
            self.assertEqual(result['price'], 12)
            self.assertAlmostEqual(result['timely'], 1/3)
            self.assertAlmostEqual(result['first_timely'], 1/3)
            for field in ('pid', 'depth', 'streams', 'active', 'epoch', 'mode', 'mismatch'):
                import re
                lines[2] = re.sub(field+r'=\d+', field+'=0' if field != 'mismatch' else 'mismatch=1',
                                  sample(3000, 2))
                trace.write_text('\n'.join(lines))
                with self.assertRaises(ValueError):
                    ordered_window(folder, meta)
