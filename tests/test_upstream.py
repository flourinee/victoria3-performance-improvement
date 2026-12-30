import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import upstream_stats as us
import compare


class Upstream(unittest.TestCase):
    def test_window_excludes_warmup_and_peak(self):
        with tempfile.TemporaryDirectory() as d:
            folder = Path(d)
            (folder / 'clock_ms.txt').write_text('1000')
            (folder / 'ticks.csv').write_text(
                '2.0,Processing Tick: 1836.8.1.0\n5.0,Processing Tick: 1836.8.2.0\n')
            points = []
            for i in range(6):
                h = dict.fromkeys(us.HOT_FIELDS + us.EXTRA_FIELDS, i)
                h.update(ms=1000+1000*i, site0=[i]*10, site1=[0]*10)
                points.append(h)
            meta = dict(start='1836-08-01', end='1836-08-02')
            result = us.window(points, folder, meta)
            self.assertEqual((result['actions39'], result['site0']), (3, [3]*9))
            self.assertEqual(us.window(points[:4] + points[3:], folder, meta), result)
            with self.assertRaises(ValueError):
                us.window(points[::-1], folder, meta)
            with self.assertRaises(ValueError):
                us.window(points[:3], folder, meta)
    def test_masked_evidence(self):
        us.validate('ready', 61, True, 1)
        us.validate('ready', 49, True, 0, True)
        for k in ('ready', 'wide-verify'):
            with self.assertRaises(ValueError):
                us.validate(k, 63, True)
        fields = dict.fromkeys(us.HOT_FIELDS + us.EXTRA_FIELDS, '0')
        fields.update(site0='0,0,0,0,0,0,0,0,0,0',
                      site1='1,7,2,7,0,1,0,0,0,0', families='31', peak_rows='8192')
        self.assertEqual(us.hot_evidence(fields, 'wide-verify', False)['site1'][1], 7)
        for k, v in [('score_cpu', '1'), ('score_gpu', '1'), ('index_used', '1'),
                     ('empty_used', '1'), ('peak_rows', '8193'), ('families', '32'),
                     ('site0', '0,1'), ('overlap_rows', '-1')]:
            with self.assertRaises(ValueError):
                us.hot_evidence({**fields, k: v}, 'wide-verify', False)
        with self.assertRaises(ValueError):
            us.hot_evidence({**fields, 'wide_mapped': '1'}, 'wide-verify', True)

    def test_ready_requires_delivery(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            meta = dict(profile='tuned', pid=4, upstream='ready', upstream_mask=1)
            path = root / 'engine.csv.upstream'
            text = ('mode=15 mask=1 pid=4 active=1 fail=0 stale=0 h2d=0 d2h=0 '
                    'ordinal=0 uses_mapping=1 waves=1 grouped=1 largest=1 skipped=0 tail=0 '
                    'mapped=64 market_ns=10 navy_ns=0 stats_ns=0 world_ns=0 '
                    'ready_rows=2 ready_peak=2 ready_mixed=0 ready_large=0 ready_mask=2')
            for k in us.KINDS:
                text += ' ' + k + '=' + ','.join(['0'] * len(us.FIELDS))
            path.write_text(text.replace('market=0,0,0,0,0', 'market=1,0,0,0,1'))
            self.assertEqual(us.evidence(root, meta)['ready_rows'], 2)
            path.write_text(text.replace('market=0,0,0,0,0', 'market=1,0,0,1,0'))
            with self.assertRaises(ValueError):
                us.evidence(root, meta)
            meta.update(upstream='nowait')
            immediate = ('mode=17 mask=1 pid=4 active=1 fail=0 stale=0 h2d=0 d2h=0 ordinal=0 '
                         'uses_mapping=0 ready_rows=0 ready_peak=0 ready_mixed=0 ready_large=0 '
                         'ready_mask=0 ready_slots=64')
            for k in us.KINDS:
                immediate += ' ' + k + '=' + ','.join(['0'] * len(us.FIELDS))
            immediate = immediate.replace('market=0,0,0,0', 'market=1,0,0,1')
            path.write_text(immediate)
            self.assertEqual(us.evidence(root, meta)['market']['cpu'], 1)
            for old, new in [('ready_mask=0', 'ready_mask=2'),
                             ('market=1,0,0,1,0', 'market=1,0,0,0,1'),
                             ('market=1,0,0,1,0,0,0,0,0,0,0', 'market=1,0,0,1,0,0,0,0,0,0,1')]:
                path.write_text(immediate.replace(old, new))
                with self.assertRaises(ValueError):
                    us.evidence(root, meta)
            meta.update(upstream='reply-cpu', upstream_mask=16)
            control = (text.replace('mode=15 mask=1', 'mode=16 mask=16')
                       .replace('uses_mapping=1', 'uses_mapping=0')
                       .replace('growth=0,0,0,0,0,0,0,0,0,0,0', 'growth=5,0,0,5,0,0,0,0,0,3,0'))
            path.write_text(control)
            self.assertEqual(us.evidence(root, meta)['growth']['reuse'], 3)
            path.write_text(control.replace('growth=5,0,0,5,0', 'growth=5,0,0,4,1'))
            with self.assertRaises(ValueError):
                us.evidence(root, meta)

    def test_study_gate(self):
        us.validate(None, 63, False)
        for mode in us.MODES:
            for mask in (1, 3, 4, 5, 8, 16, 32, 63):
                if ((mode in ('wide-verify', 'ready', 'nowait') and mask & 2)
                        or (mode == 'nowait' and not mask & 49)
                        or (mode == 'reply-cpu' and not mask & 48)
                        or (us.MODES[mode] >= 18 and mask not in (1, 4, 5))
                        or (25 <= us.MODES[mode] < 32 and mask != 4)
                        or (32 <= us.MODES[mode] < 39 and mask != 5)
                        or (39 <= us.MODES[mode] < 44 and mask != 1)
                        or (44 <= us.MODES[mode] < 47 and mask != 5)
                        or (us.MODES[mode] >= 47 and mask != 1)
                        or (8 < us.MODES[mode] < 15 and mask != 63)):
                    with self.assertRaises(ValueError):
                        us.validate(mode, mask, True)
                else:
                    us.validate(mode, mask, True)
        for mode in us.DIAGNOSTICS:
            with self.assertRaises(ValueError):
                compare.conditions({'upstream': mode})
        us.validate('wide-verify', 49, True, 1, True)
        us.check_options('wide-verify', 'region-check-cpu', None)
        for args in [('stance', None, None), ('wide-verify', 'region-cpu', None),
                     ('hot-profile', None, 'gpu')]:
            with self.assertRaises(ValueError):
                us.check_options(*args)
        for args in [(None, 2, True), ('cpu', 63, False), ('device', 1, True),
                     ('gpu', True, True), ('verify', 0, True), ('cpu', 64, True)]:
            with self.assertRaises(ValueError):
                us.validate(*args)
        with self.assertRaises(ValueError):
            compare.conditions({'upstream': 'verify'})
        with self.assertRaises(ValueError):
            compare.conditions({'upstream': 'fused-verify'})
        us.validate('fused', 15, True, 1, True)
        with self.assertRaises(ValueError):
            us.validate('fused', 15, True, 10, True)
        with self.assertRaises(ValueError):
            us.validate('gpu', 15, True, 0, True)

    def test_counters(self):
        meta = dict(profile='tuned', pid=4, upstream='cpu', upstream_mask=3)
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            f = root / 'engine.csv.upstream'
            self.assertIsNone(us.evidence(root, {}))
            line = 'mode=2 mask=3 pid=4 active=1 fail=0 stale=0 h2d=0 d2h=0'
            for k in us.KINDS:
                line += ' ' + k + '=' + ','.join(['0'] * len(us.FIELDS))
            line = line.replace('market=0,0,0,0', 'market=1,0,0,1')
            f.write_text(line)
            self.assertEqual(us.evidence(root, meta)['market']['cpu'], 1)
            with self.assertRaises(ValueError):
                us.evidence(root, {})
            for old, new in [('mode=2', 'mode=3'), ('pid=4', 'pid=3'),
                             ('mask=3', 'mask=1'), ('fail=0', 'fail=-5'),
                             ('active=1', 'active=0'), ('market=1', 'market=-1'),
                             ('stats=0', 'stats=1'), ('market=1,0,0,1', 'market=1,0,0,0'),
                             ('market=1,0,0,1,0', 'market=1,0,0,1,1')]:
                f.write_text(line.replace(old, new))
                with self.assertRaises(ValueError):
                    us.evidence(root, meta)
