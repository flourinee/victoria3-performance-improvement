"""Evidence boundaries for the dual simulation chains. No GPU or game required."""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import dual_acceptance as accept
import dual_stats as ds
import upstream_stats as us
import vram


def sample(i, *, running=False, mismatch=0):
    fields = dict(ms=i*1000, mode=21, mask=5, ordinal=1, active=1, fail=0, driver=0, luid=20,
                  uses_mapping=1, pid=6, stale=0, waves=i, grouped=i, large=0, input=300*i, output=20*i,
                  cuts=','.join([str(i)]*14))
    for j, task in enumerate(ds.TASKS):
        c = dict.fromkeys(ds.FIELDS, 0)
        c.update(total=10*i, eligible=10*i, submitted=10*i, calls=i,
                 g0=2*i, g1=8*i-int(running), mismatch=mismatch,
                 reused=i if task in ('t22', 't122') else 0)
        fields[task] = ','.join(map(str, c.values()))
        fields[f'w{j}'] = ','.join(map(str, [1200, 0, i] + [0]*14))
    return ' '.join(f'{k}={v}' for k, v in fields.items())


class Dual(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        (self.folder/'clock_ms.txt').write_text('0')
        (self.folder/'ticks.csv').write_text('1,Processing Tick: 1836.8.1.0\n5,Processing Tick: 1836.8.2.0\n')
        self.meta = dict(start='1836-08-01', end='1836-08-02', pid=6, upstream_device=1, profile='tuned',
                         upstream='chain-prefer', upstream_mask=5,
                         adapter_check={'render_luid': '0000000000000014', 'luid': '0000000000000014'})

    def test_joint_and_pending(self):
        path = self.folder/'engine.csv.upstream'
        path.write_text('\n'.join(sample(i, running=i in (1, 5)) for i in range(1, 6)))
        m = self.meta['upstream_metrics'] = us.evidence(self.folder, self.meta)
        self.assertEqual(m['duration_ms'], 2000)
        self.assertEqual(m['t121']['wait_p99_us'], 2)
        self.assertEqual(accept.joint(self.meta)['t121']['adoption'], 1)
        m['t22']['reused'] = 0
        with self.assertRaises(ValueError):
            accept.joint(self.meta)
        path.write_text(sample(1) + '\n' + sample(2, mismatch=1))
        with self.assertRaises(ValueError):
            us.evidence(self.folder, self.meta)
        path.write_text(sample(1) + '\n' + sample(2, running=True))
        with self.assertRaises(ValueError):
            us.evidence(self.folder, self.meta)

    def test_options_and_corruption(self):
        us.validate('chain-auto', 5, True, 1, True)
        for mode in ('chain-trace', 'chain-cpu'):
            with self.assertRaises(ValueError):
                us.validate(mode, 5, True, 1, True)
        for k in ('mode=20', 'pid=5', 'ordinal=0', 'fail=2', 'mask=1'):
            key = k.split('=')[0]
            row = ' '.join(k if x.startswith(key+'=') else x for x in sample(1).split())
            with self.assertRaises(ValueError):
                ds.parse(row, self.meta, 21)
        with self.assertRaises(ValueError):
            us.check_options('chain-prefer', 'region-cpu', None)
        self.assertIsNone(ds.upper([0]*15+[1], 95))

    def test_dxgi_multiple_engines(self):
        (self.folder/'logs').mkdir()
        (self.folder/'logs/debug.log').write_text(
            '[12:34:56][gfx_dx11_master_context.cpp:149]: Selected adapter: Board A (1024.00 MB)\n')
        (self.folder/'vram.csv').write_text(
            'seconds,luid,node,running_3d\n1,a,0,1\n1,b,0,2\n2,a,0,50\n2,b,0,3\n')
        self.assertEqual(vram.render_luid(self.folder, 1, 2, {'a':'Board A', 'b':'Board B'}), 'a')
        with self.assertRaises(ValueError):
            vram.render_luid(self.folder, 1, 2, {'a':'Board A', 'b':'Board A'})

    def test_reversed_pairs(self):
        with self.assertRaises(ValueError):
            accept.evaluate({'cases': {}})
        a = accept.paired([105, 100, 100, 104, 100, 103, 106, 100])
        self.assertTrue(a['screen'])
        self.assertEqual(a['ratios'], [1.05, 1.04, 1.03, 1.06])
        self.assertFalse(accept.paired([105, 100, 100, 106, 110, 101, 101, 110])['screen'])
        with self.assertRaises(ValueError):
            accept.paired([100]*4)

    def test_five_cases_keep_cpu_fallback(self):
        cases = {h: dict(base=h, joint='joint', mods_sha256='frozen', mod_names=['m'],
                         cpu=list('abbabaab'), main=list('abbabaab')) for h in accept.HASHES.values()}
        builds = dict(main={'files': 'previous'}, candidate={'files': 'candidate'}, allow=[])
        row = ds.parse(sample(1), self.meta, 21)
        row['luid'] = self.meta['adapter_check']['render_luid']

        def fake(path, files, mode, seen):
            self.assertEqual(path == 'b', mode == 'chain-auto')
            sample_meta = dict(self.meta, save_sha256=path, upstream=mode, upstream_metrics=row)
            if mode == 'chain-auto':
                sample_meta['upstream_metrics'] = {
                    t: dict(row[t], g0=0, g1=0, reused=0, eligible=0) for t in ds.TASKS}
            stats = dict(mods=[('m', 'folder')], mods_sha256='frozen', workers=['8'])
            return sample_meta, stats, ('same', 'card'), 100 if path == 'b' else 104

        with patch.object(accept, 'read', side_effect=fake), patch.object(accept.patches, 'pairing'):
            report = accept.evaluate(dict(cases=cases, builds=builds))
            self.assertAlmostEqual(report['geometric_mean'], 1.04)
            self.assertTrue(all(t['main']['adopted'] == [0]*4 for t in report['cases'].values()))
            next(iter(cases.values()))['mod_names'] = ['different']
            with self.assertRaises(ValueError):
                accept.evaluate(dict(cases=cases, builds=builds))
