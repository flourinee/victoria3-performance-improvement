import math
from pathlib import Path
import tempfile
import unittest

import queue_bench as bench
import queue_fixtures as fixtures


class QueuePlanTests(unittest.TestCase):
    def test_rounds_are_paired_before_weighting(self):
        ratios = [2, 2, .5, 1, 1]
        pairs = []
        for scale in (1, 10, 100):
            times = {str(y): [r*scale, scale] for y, r in zip(fixtures.YEARS, ratios)}
            pairs.append(dict(build=times, mixed=times, repeated=[1, 1], churn=[2, 1]))
        scores = bench.summarize(pairs)
        self.assertAlmostEqual(scores['mixed']['equal'], math.pow(2, .2))
        self.assertEqual(scores['churn'], 2)
        pairs[0]['mixed']['2009'][0] = float('nan')
        with self.assertRaises(ValueError):
            bench.summarize(pairs)
        del pairs[0]['mixed']['2009']
        with self.assertRaises((KeyError, ValueError)):
            bench.summarize(pairs)

    def test_fixture_controls(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            f = root/'2009.v3'
            f.write_bytes(b'version https://git-lfs.github.com/spec/v1\n')
            with self.assertRaisesRegex(ValueError, 'LFS'):
                fixtures.payload(root, 2009, 'unused', root)
            f.write_bytes(b'wrong')
            with self.assertRaisesRegex(ValueError, 'unexpected payload'):
                fixtures.payload(root, 2009, 'unused', root)
            (root/'fixtures.json').write_text('{"saves":{}}')
            with self.assertRaises((KeyError, ValueError)):
                bench.inputs(root)

    def test_nested_state_order_and_missing_flag(self):
        row = (b'\n\t\t\t\ttype="mill"\n\t\t\t\tstate=12\n\t\t\t\tidentity={'
               b'\n\t\t\t\t\tstate=56\n\t\t\t\t}\n\t\t\t\tconstruction_left=30\n')
        data = (b'\n\tdefinition="TEST"\n\tgovernment_queue={\n\t\tconstruction_elements={ {'
                + row + b'\t\t\t} {' + row + b'\n\t\t\t\tvalid_construction=yes\n\t\t\t} }\n\t}')
        result = fixtures.queues(data)
        self.assertEqual(result, [{b'government': [(12, 0, 0), (12, 0, 1)]}])
        for bad in (data.replace(b'state=12', b'no_state=12'), data+data[data.index(b'government_queue='):],
                    data.replace(b'valid_construction=yes', b'valid_construction=maybe')):
            with self.assertRaises(ValueError):
                fixtures.queues(bad)
