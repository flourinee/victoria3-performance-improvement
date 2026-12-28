import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import upstream_stats as us
import compare


class Upstream(unittest.TestCase):
    def test_study_gate(self):
        us.validate(None, 63, False)
        for mode in us.MODES:
            for mask in (1, 3, 4, 8, 16, 32, 63):
                us.validate(mode, mask, True)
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
