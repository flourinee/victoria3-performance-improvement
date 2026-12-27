"""Read the five pinned public saves without launching the game or loading Mods."""
import argparse
import collections
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile
import zipfile

from v3 import ROOT, LOCAL, digest

YEARS = (1894, 1902, 1920, 1878, 2009)
# SHA-256 of the .v3 payload, not the outer zip. See docs/save/README.md.
HASHES = {
    1894: 'd2f452420f2614053acde7f2a2fd8181d83923050d000a1b78e6f1ec807aee39',
    1902: '4769701f84beffba475bfe0a48eb8fd69c56f2a876f3b3d20b4214a03be311e8',
    1920: '2e01db4021cf09e67758c0244227d3748ab22d9a2c8c2f1b0a4ab17da792855d',
    1878: '7f544f83a667e543694c626d167c2468fc9c8655620977d33a0e6cc2e73e59db',
    2009: '5bc18fdd874173a0b9028c965a53a94287f970fa3d6baa64027d7fe33b68c811',
}


def payload(root, year, decoder, work):
    zipped = year in (1894, 1902)
    path = root / (str(year) + ('.zip' if zipped else '.v3'))
    with path.open('rb') as f:
        if f.read(64).startswith(b'version https://git-lfs'):
            raise ValueError(f'{year}: fetch the LFS object first')
    if zipped:
        with zipfile.ZipFile(path) as z:
            data = z.read(f'{year}.v3')
        if hashlib.sha256(data).hexdigest() != HASHES[year]:
            raise ValueError(f'{year}: unexpected payload')
        return data
    if digest(path) != HASHES[year]:
        raise ValueError(f'{year}: unexpected payload')
    out = work / f'{year}.txt'
    subprocess.run([decoder, 'melt', '--format', 'vic3', '-u', 'stringify',
                    '-o', out, path], check=True, timeout=180)
    return out.read_bytes()


def queues(data):
    # Only top-level entry fields. identity.potential_owner.state is a different key.
    country = {}
    types = {}
    for m in re.finditer(rb'\n(\t+)(government|private)_queue=\{\n(.*?)\n\1\}', data, re.S):
        tab, kind, body = m.groups()
        if b'construction_elements=' not in body:
            continue
        start = data.rfind(b'\n'+tab+b'definition=', 0, m.start())
        if start < 0 or body.count(b'construction_elements=') != 1:
            raise ValueError('unrecognized queue owner or container')
        group = country.setdefault(start, {})
        if kind in group:
            raise ValueError('duplicate queue for one owner')
        row = b'\n'+tab+b'\t\t\t'
        chunks = body.split(row+b'type=')[1:]
        if not chunks or len(chunks) != body.count(row+b'construction_left='):
            raise ValueError('incomplete construction rows')
        items = group[kind] = []
        for part in chunks:
            name = part.partition(b'\n')[0].strip(b'"')
            states = re.findall(row+rb'state=(\d+)\n', part)
            flags = re.findall(row+rb'valid_construction=(\w+)\n', part)
            if len(states) != 1 or not name or flags not in ([], [b'no'], [b'yes']):
                raise ValueError('unknown construction element layout')
            items.append((int(states[0]), types.setdefault(name, len(types)),
                          int(flags == [b'yes'])))
    if not country or sum(map(len, country.values())) != data.count(b'construction_elements='):
        raise ValueError('unparsed construction queue')
    return list(country.values())


def extract(root, decoder, output):
    output.mkdir(parents=True, exist_ok=True)
    report = {}
    with tempfile.TemporaryDirectory(dir=output) as temp:
        for year in YEARS:
            groups = queues(payload(root, year, decoder, Path(temp)))
            sizes = [len(q) for g in groups for q in g.values()]
            dest = Path(temp) / f'{year}.rows'
            seen = collections.Counter()
            with dest.open('w', encoding='ascii', newline='\n') as f:
                print('V3Q1', len(groups), file=f)
                for group in groups:
                    for kind in (b'government', b'private'):
                        q = group.get(kind, [])
                        print(len(q), file=f)
                        for state, typ, active in q:
                            seen[active] += 1
                            print(state, typ, active, file=f)
            report[year] = dict(source=HASHES[year], rows=digest(dest), queues=len(sizes),
                                owners=len(groups), items=sum(sizes), longest=max(sizes), valid=seen[1])
        for year in YEARS:
            (Path(temp)/f'{year}.rows').replace(output/f'{year}.rows')
    result = dict(decoder_sha256=digest(decoder), saves=report)
    (output/'fixtures.json').write_text(json.dumps(result, indent=2), encoding='utf8')
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--saves', type=Path, default=ROOT/'docs/save')
    parser.add_argument('--decoder', type=Path, required=True, help='Rakaly CLI, tested with 0.8.29')
    parser.add_argument('--output', type=Path, default=LOCAL/'queue-data')
    opts = parser.parse_args()
    print(json.dumps(extract(opts.saves, opts.decoder.resolve(strict=True), opts.output), indent=2))
