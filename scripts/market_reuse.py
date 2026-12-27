"""Measure exact input reuse in a recorded .market stream. No CUDA required."""
import argparse
import collections
import json
from pathlib import Path
import struct

HEADER = struct.Struct('<QIIii')
ROW = struct.Struct('<6qhHI')
MAGIC = 0x0131444352335655
STRIDE = 960
LIMIT = 65536


def analyze(path):
    with path.open('rb') as stream:
        raw = stream.read(HEADER.size)
        if len(raw) != HEADER.size:
            raise ValueError('truncated header')
        magic, stride, capacity, n, skipped = HEADER.unpack(raw)
        if (magic != MAGIC or stride != STRIDE or capacity != LIMIT or not 0 < n <= LIMIT or skipped < 0
                or path.stat().st_size != HEADER.size + stride*capacity):
            raise ValueError('invalid capture')
        exact, orders, base = set(), set(), set()
        recent = {}
        gaps = collections.Counter()
        changes = collections.Counter()
        widths = collections.Counter()
        for i in range(n):
            data = stream.read(stride)
            if len(data) != stride:
                raise ValueError('truncated record')
            divisor, width, reserved = struct.unpack_from('<qII', data)
            if reserved or not 1 <= width <= 16:
                raise ValueError('invalid width or request flags')
            rows = list(ROW.iter_unpack(data[16:16+width*ROW.size]))
            if any(r[7] not in (0, 1) or r[8] for r in rows):
                raise ValueError('invalid row flags')
            key = (divisor, tuple(r[:2]+r[3:7] for r in rows))
            delta = tuple(r[2] for r in rows)
            targets = tuple(r[7] for r in rows)
            base.add(key)
            orders.add((key, delta))
            exact.add((key, delta, targets))
            widths[width] += 1
            changes[sum(x != 0 for x in delta)] += 1
            if key in recent:
                gaps[i-recent[key]] += 1
            recent[key] = i
    return dict(requests=n, skipped=skipped, exact_unique=len(exact), full_unique=len(orders),
                basis_unique=len(base), width_histogram=widths, changed_rows_histogram=changes,
                basis_repeated_within={limit:sum(v for d,v in gaps.items() if d<=limit)
                                       for limit in (1,16,64,256,1024,4096)})


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    args = parser.parse_args()
    print(json.dumps(analyze(args.capture), indent=2))
