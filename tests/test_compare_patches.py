import json
from pathlib import Path
import tempfile
import shutil
import unittest
from unittest.mock import patch

import compare
import compare_patches as cp
from tests.test_compare_custom import make_run
from v3 import digest


class PatchPairTest(unittest.TestCase):
    def setUp(self):
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.a, self.b = root/'main', root/'test'
        builds = []
        for code, folder in zip('ab', (self.a, self.b)):
            meta = make_run(folder, True)
            for name in ('input_content.json', 'content_load.json'):
                (folder/name).write_text('{"enabledMods":[]}')
            log = folder/'logs/debug.log'
            log.write_text(log.read_text().replace('Example mod|1.0\n', ''))
            meta['content_sha256'] = digest(folder/'input_content.json')
            meta['queue_sha256'] = meta['files_verified'][cp.QUEUE] = code*64
            (folder/'run.json').write_text(json.dumps(meta))
            builds.append(dict(commit=code*40, files=meta['files_verified']))
        self.builds = cp.pairing(*builds, [cp.QUEUE])

    def check(self):
        return cp.compare_enabled(self.a, self.b, self.builds)

    def test_pair_keeps_old_comparator_strict(self):
        result = self.check()
        self.assertEqual(result['speedup'], 1.0)
        self.assertEqual(result['main']['elapsed_ns'], 60_000_000_000)
        self.assertGreaterEqual(len(result['main']['intervals']['week_00_06_s']), 17)
        with self.assertRaises(ValueError):
            compare.compare(self.a, self.b)
        with self.assertRaises(ValueError):
            cp.compare_enabled(self.b, self.a, self.builds)
        self.builds['allow'] = []
        with self.assertRaises(ValueError):
            self.check()

    def test_reject_unmatched_or_inactive(self):
        path = self.b/'run.json'
        meta = json.loads(path.read_text())
        for change in (dict(pid=123), dict(task_mode=1), dict(session_active=False),
                       dict(cuda_capture=True), dict(visible=True),
                       dict(command=meta['command']+['-nographics']),
                       dict(files_verified=self.builds['main']['files'])):
            with self.subTest(change=change), self.assertRaises(ValueError):
                path.write_text(json.dumps(meta | change))
                self.check()
        path.write_text(json.dumps(meta))
        (self.b/'engine.csv.queue').touch()
        with self.assertRaises(ValueError):
            self.check()
        (self.b/'engine.csv.market').touch()
        with self.assertRaises(ValueError):
            self.check()

    def test_invalid_simulation_or_errors_suppress_speedup(self):
        log = self.b/'logs/error.log'
        log.write_text('[12:00:00]bad\n')
        meta = self.b/'run.json'
        meta.write_text(json.dumps(json.loads(meta.read_text()) | dict(error_log_sha256=[digest(log)])))
        self.assertIsNone(self.check()['speedup'])
        save = self.b/'save games/autosave.v3'
        save.write_bytes(save.read_bytes().replace(b'population=45', b'population=46'))
        self.assertFalse(self.check()['same_simulation'])

    def test_reject_stale_engine_data_and_different_workers(self):
        log = self.b/'logs/debug.log'
        old = log.read_text()
        log.write_text(old.replace('Spawning 4', 'Spawning 8'))
        with self.assertRaises(ValueError):
            self.check()
        log.write_text(old)
        csv = self.b/'engine.csv'
        csv.write_text(csv.read_text()+',0')
        with self.assertRaises(ValueError):
            self.check()

    def test_pipeline_backend_order_and_device(self):
        folders = [self.b.with_name(f'pipeline{i}') for i in range(4)]
        for i, run in enumerate(folders):
            shutil.copytree(self.b, run)
            log = run / 'engine.csv'
            log.write_text(log.read_text().replace(',100,', f',{130+i},', 1))
        def measure(modes, devices=(0, 0, 0, 0), extra=None, order='abba', pair='graph'):
            records = [{'backend': mode, 'device': gpu} for mode, gpu in zip(modes, devices)]
            if pair == 'ready-nowait':
                records = [dict(upstream=m, upstream_device=d, upstream_copy=False,
                                uses_mapping=1, upstream_mask=61) for m, d in zip(modes, devices)]
            if pair in ('ordered', 'ordered-cpu'):
                records = [{'ordered_batch': mode} for mode in modes]
            records[2].update(extra or {})
            # Keep all four actual fixture and state checks intact.
            saved = cp.enabled_run
            def with_backend(folder, kind, builds):
                self.assertEqual(kind, 'candidate')
                inputs, stats, errors = saved(folder, kind, builds)
                stats['backend'] = records[folders.index(folder)]
                return inputs, stats, errors
            with patch.object(cp, 'enabled_run', with_backend):
                return cp.series(folders, self.builds, order, pair)
        for kind, control in [('ordered', 'eager'), ('ordered-cpu', 'cpu')]:
            ordered = [control, 'gpu', 'gpu', control]
            self.assertEqual(measure(ordered, pair=kind)['speedup'], 1)
            with self.assertRaises(ValueError):
                measure(ordered, pair=kind, order='baab')
            with self.assertRaises(ValueError):
                measure(ordered, pair=kind, extra={'backend': 'auto-gpu'})
        modes = ['pipe-gpu', 'graph-gpu', 'graph-gpu', 'pipe-gpu']
        self.assertEqual(measure(modes)['speedup'], 1)
        reverse = [modes[1], modes[0], modes[0], modes[1]]
        self.assertEqual(measure(reverse, order='baab')['speedup'], 1)
        with self.assertRaises(ValueError):
            measure(reverse)
        with self.assertRaises(ValueError):
            measure(modes, devices=(0, 1, 1, 0))
        with self.assertRaises(ValueError):
            measure(modes, extra={'pop_jobs': 1})
        modes = ['ready', 'nowait', 'nowait', 'ready']
        self.assertEqual(measure(modes, pair='ready-nowait')['speedup'], 1)
        for extra in ({'upstream_device': 1}, {'upstream_mask': 49}, {'uses_mapping': 0},
                      {'ai_schedule': 'region-cpu'}, {'upstream': 'cpu'}):
            with self.assertRaises(ValueError):
                measure(modes, pair='ready-nowait', extra=extra)
        with self.assertRaises(ValueError):
            measure(modes, pair='ready-nowait', devices=(0, 1, 1, 0))

    def test_abba_requires_distinct_same_input_runs(self):
        a2, b2 = self.a.with_name('repeat-main'), self.b.with_name('repeat-test')
        for src, dest, stamp in [(self.a, a2, '105'), (self.b, b2, '106')]:
            shutil.copytree(src, dest)
            log = dest/'engine.csv'
            log.write_text(log.read_text().replace(',100,', ','+stamp+',', 1))
        log = self.b/'engine.csv'
        log.write_text(log.read_text().replace(',100,', ',102,', 1))
        order = [self.a, self.b, b2, a2]
        result = cp.series(order, self.builds)
        self.assertEqual(result['paired_ratios'], [1.0, 1.0])
        reverse = [self.b, self.a, a2, b2]
        self.assertEqual(cp.series(reverse, self.builds, 'baab')['paired_ratios'], [1.0,1.0])
        with self.assertRaises(ValueError):
            cp.series(order, self.builds, 'baab')
        for bad in (order[:-1], order[:3]+[self.a], [self.b,self.a,b2,a2]):
            with self.assertRaises(ValueError):
                cp.series(bad, self.builds)
        save = b2/'save games/autosave.v3'
        save.write_bytes(save.read_bytes().replace(b'population=45', b'population=46'))
        self.assertIsNone(cp.series(order, self.builds)['speedup'])
