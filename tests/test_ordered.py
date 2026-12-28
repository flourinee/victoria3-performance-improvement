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

    def test_paired_runs(self):
        from ordered_sweep import paired
        a = dict(depth=0, streams=3, timely=0.08, elapsed_ns=105)
        b = dict(depth=8, streams=4, timely=0.09, elapsed_ns=100)
        for rows, order in [([a,b,b,a], 'abba'), ([b,a,a,b], 'baab')]:
            result = paired(rows, order)
            self.assertAlmostEqual(result['speedup'], 1.05)
            self.assertAlmostEqual(result['delta_pp'], 1.0)
        for rows in ([], [a,b], [a,a,a,a], [a,b,a,b], [a,b,b | dict(depth=16),a],
                     [a,b,b | dict(streams=6),a], [a,b,b,a,b,a,a,b]):
            with self.assertRaises(ValueError):
                paired(rows, 'abba')

    def test_config_identity(self):
        import ordered_stats
        counts = dict.fromkeys(ordered_stats.SAMPLED, 0)
        counts.update(mode=3, error=0, bad_order=0, stale=0, mismatch=0, vectors=1,
                      decoded=3, prices_checked=0, markets_checked=0, prices_used=4, markets_used=2,
                      price=6, market=3, first_total=3, first_ready=2, late=3, no_slot=1,
                      batches=1, computed=3, queued=3, h2d=660, depth=32, streams=4,
                      peak=4, ahead=32, pools=1, candidates=40, visited=40, sent_cross=2)
        meta = dict(ordered_batch='gpu', ordered_depth=32, ordered_streams=4,
                    custom_save=True, vram_stats=True, profile='tuned')
        def check(**changes):
            counters = ' '.join(f'{k}={v}' for k,v in (counts | changes).items())
            return ordered_stats.ordered_evidence(dict(meta, ordered_counters='[ordered] '+counters))
        self.assertEqual(check()['ahead'], 32)
        for bad in (dict(depth=8), dict(streams=8), dict(peak=7), dict(ahead=40),
                    dict(visited=39), dict(sent_cross=0), dict(first_ready=5), dict(no_slot=4)):
            with self.assertRaises(ValueError):
                check(**bad)

    def test_sweep(self):
        import json
        import tempfile
        from ordered_sweep import sweep
        with tempfile.TemporaryDirectory() as directory:
            def run(label, d, s):
                folder = Path(directory)/label
                folder.mkdir()
                for name in ('ticks.csv', 'engine.csv'):
                    (folder/name).write_text(label)
                window = dict.fromkeys(('span_ms', 'first_total', 'h2d', 'late', 'no_slot', 'conflicts',
                                        'first_cross', 'sent_cross', 'used_cross'), 0)
                window.update(timely=0.12, first_timely=0.11)
                (folder/'run.json').write_text(json.dumps(dict(ordered_batch='gpu', ordered_depth=d,
                                                             ordered_streams=s, ordered_window=window)))
                return folder
            a, b = run('control', 0, 3), run('lookahead', 16, 4)
            builds = dict(main={}, candidate=dict(commit='a'*40), allow=[])
            def valid(folder, kind, pins):
                self.assertIs(pins, builds)
                self.assertEqual(kind, 'candidate')
                stats = dict(intervals=dict(coalesced=0), simulation_sha256='x', state_sha256='y',
                             elapsed_ns=120 if folder==a else 100)
                return 'fixture', stats, {}
            with patch('ordered_sweep.patches.pairing'), patch('ordered_sweep.patches.enabled_run', valid):
                self.assertAlmostEqual(sweep(builds, [a, b])['summary'][1]['speedup'], 1.2)
                for folders in ([a], [b], [a, b, a]):
                    with self.assertRaises(ValueError):
                        sweep(builds, folders)
            def changed(folder, kind, pins):
                config, stats, errors = valid(folder, kind, pins)
                if folder == b:
                    stats['simulation_sha256'] = 'other'
                return config, stats, errors
            with patch('ordered_sweep.patches.pairing'), patch('ordered_sweep.patches.enabled_run', changed):
                with self.assertRaisesRegex(ValueError, 'simulation'):
                    sweep(builds, [a, b])

    @patch('v3.psutil.Popen')
    @patch('v3.check_game')
    def test_pipeline_launch(self, _, start):
        opts = dict(test_args=['-handsoff'], trace=Path('engine.csv'))
        key = 'V3PERF_ORDERED_PIPELINE'
        with patch.dict(v3.os.environ, {key: '4'}):
            v3.launch(v3.EXE)
            self.assertNotIn(key, start.call_args.kwargs['env'])
        for i, name in enumerate(v3.PIPELINES):
            v3.launch(v3.EXE, **opts, ordered_batch='verify', ordered_pipeline=name)
            self.assertEqual(start.call_args.kwargs['env'][key], str(i))
        for mode, name in [(None, 'resident'), ('eager', 'hybrid'), ('cpu', 'forecast'), ('gpu', 'other')]:
            with self.assertRaises(ValueError):
                v3.launch(v3.EXE, **opts, ordered_batch=mode, ordered_pipeline=name)

    def test_pipeline_evidence(self):
        from ordered_stats import validate_split, EXTRA
        c = dict.fromkeys(EXTRA, 0)
        c.update(refs=4, warm_needs=2, warm_prices=4, patches=2, delta_only=2, dense=1234, queued=6,
                 right=5, refreshed=3, rebase_hits=2, delta_hits=6, first_total=10, first_ready=6,
                 urgent=4, mixed=1, mirror_before=3, mirror_after=2)
        validate_split(c, 4)
        for phase, changes in [(4, dict(patches=0)), (4, dict(warm_needs=5)), (4, dict(rebase_hits=9)),
                               (4, dict(urgent=0)), (4, dict(mirror_before=7)), (3, {}), (0, {})]:
            with self.assertRaises(ValueError):
                validate_split(c | changes, phase)

    def test_pipeline_order(self):
        from ordered_sweep import paired
        a = dict(depth=64, streams=4, pipeline='plain', elapsed_ns=120, timely=0.08)
        b = a | dict(pipeline='resident', elapsed_ns=100, timely=0.10)
        result = paired([b, a, a, b], 'baab', pipelines=True)
        self.assertAlmostEqual(result['speedup'], 1.2)
        self.assertAlmostEqual(result['delta_pp'], 2)
        for bad in (b | dict(pipeline='forecast'), b | dict(depth=32), b | dict(streams=3)):
            with self.assertRaises(ValueError):
                paired([a, b, bad, a], 'abba', pipelines=True)

    def test_adaptive_evidence(self):
        from ordered_stats import validate_routing, ROUTING
        counts = dict.fromkeys(ROUTING, 0)
        counts.update(small=11, cold=1, busy_cpu=2, gpu_vectors=9, decoded=31,
                      vectors=23, probes=2, transitions=1, cpu_reads=45, cpu_first=15, acc_stops=1)
        validate_routing(counts, 7)
        for stage, change in [(7, dict(vectors=24)), (7, dict(cpu_reads=46)), (7, dict(probes=10)),
                              (7, dict(cpu_first=3)), (7, dict(countries=1)), (6, {}), (5, {})]:
            with self.assertRaises(ValueError):
                validate_routing(counts | change, stage)
        with self.assertRaises(ValueError):
            validate_routing({}, 7)

    def test_adaptive_comparison(self):
        from ordered_sweep import paired
        a = dict(depth=64, streams=3, pipeline='hybrid', elapsed_ns=120, timely=0.29)
        b = a | dict(pipeline='adaptive', elapsed_ns=100, timely=0.11)
        result = paired([a, b, b, a], 'abba', pipelines=True, baseline='hybrid')
        self.assertAlmostEqual(result['speedup'], 1.2)
        self.assertAlmostEqual(result['delta_pp'], -18)
        with self.assertRaises(ValueError):
            paired([a, b, b, a], 'abba', pipelines=True, baseline='size')
        with self.assertRaises(ValueError):
            paired([a, b, b, a], 'abba', baseline='hybrid')

    def test_cpu_bypass_is_not_a_device_hit(self):
        import tempfile
        from ordered_stats import ordered_window, SAMPLED, ROUTING, EXTRA
        meta = dict(ordered_batch='gpu', ordered_depth=64, ordered_streams=3, pid=15,
                    ordered_pipeline='adaptive', ordered_routing=1)
        def sample(ms, n):
            row = dict.fromkeys(SAMPLED + EXTRA + ROUTING, 0)
            row.update(price=12*n, market=6*n, first_total=6*n, first_ready=3*n,
                       cpu_reads=18*n, cpu_first=6*n, small=2*n, busy_cpu=n, cold=n, gpu_vectors=2*n,
                       late=9*n, pid=15, ms=ms, epoch=1, active=1, error=0, mismatch=0, pipeline=7,
                       bad_order=0, stale=0, mode=3, depth=64, streams=3, right=3*n, wrong=n,
                       mirror_before=n, mirror_after=2*n, computed=4*n)
            return '[ordered] ' + ' '.join(f'{key}={val}' for key, val in row.items())
        with tempfile.TemporaryDirectory() as d, patch('live_stats.bounds', return_value=(1, 3)):
            folder = Path(d)
            (folder/'clock_ms.txt').write_text('100')
            trace = folder/'engine.csv.ordered'
            trace.write_text(sample(1200, 1)+'\n'+sample(2500, 2))
            w = ordered_window(folder, meta)
            self.assertEqual(w['cpu_vectors'], 4)
            self.assertEqual(w['reads'], 36)
            self.assertEqual(w['selected_timely'], .5)
            self.assertEqual(w['timely'], .25)
            self.assertAlmostEqual(w['full_ready'], 1/6)
            self.assertEqual(w['first_timely'], .25)
            self.assertAlmostEqual(w['full_first'], 1/6)
            self.assertEqual(w['prediction_rate'], .75)
            self.assertEqual(w['d2h'], 192)
            with self.assertRaises(ValueError):
                ordered_window(folder, dict(meta, ordered_routing=0))
