"""Optional integration tests for the native CUDA replay. Requires an NVIDIA GPU."""

from argparse import ArgumentParser
from pathlib import Path
import struct
import subprocess
import tempfile


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument('--device', type=int, default=0)
    parser.add_argument('--capture', type=Path)
    args = parser.parse_args()
    local = Path(__file__).resolve().parents[1] / '.local'
    exe = local / 'market_replay.exe'

    def run(source, error=None):
        proc = subprocess.run([exe, source, str(args.device)], capture_output=True, timeout=120)
        output = proc.stdout.decode('utf8', errors='replace')
        diagnostic = proc.stderr.decode('utf8', errors='replace')
        if error is None:
            if proc.returncode or 'mismatches=0' not in output:
                raise RuntimeError(f'{proc.returncode}: {diagnostic} {output}')
            for name in ('one', 'sparse', 'dense'):
                for path in ('resident', 'pattern'):
                    prefix = f'{path} case={name} '
                    rows = [line for line in output.splitlines() if line.startswith(prefix)]
                    if len(rows) != 1 or not rows[0].endswith('mismatches=0'):
                        raise RuntimeError(f'Missing or failed CPU/GPU test {prefix}')
            sweeps = [s for s in output.splitlines() if s.startswith('sweep n=')]
            if len(sweeps) != 1 or not sweeps[0].endswith('mismatches=0'):
                raise RuntimeError('Missing or failed graph replay')
            if source == '--self-test':
                for count in (49, 1024, 16384, 65536):
                    matches = [s for s in output.splitlines() if s.startswith(f'valuation n={count} ')]
                    if len(matches) != 1 or not matches[0].endswith('mismatches=0'):
                        raise RuntimeError('Missing or failed investment replay')
            print(output, end='')
        elif proc.returncode != 1 or error not in diagnostic:
            raise RuntimeError(f'expected {error!r}, got {proc.returncode}: {diagnostic}')

    run('--self-test')
    # A single row of zeros is a valid zero-demand call. Use a sparse file
    # with the same fixed capacity as the profiler, never a real save.
    with tempfile.TemporaryDirectory(dir=local) as root:
        sample = Path(root) / '测试 sample.market'
        header = struct.pack('<QIIii', 0x0131444352335655, 960, 65536, 1, 0)
        sample.write_bytes(header)
        run(sample, 'truncated')
        with sample.open('r+b') as f:
            f.truncate(24 + 960 * 65536)
        run(sample, 'corrupt market record')
        with sample.open('r+b') as f:
            f.seek(24 + 8)
            f.write(struct.pack('<I', 1))
        run(sample)
        with sample.open('r+b') as f:
            f.seek(24 + 912)
            f.write(b'\x01')
        run(sample, 'mismatch at request 0')
    if args.capture:
        run(args.capture)
    print('PASS CUDA market replay, capacity guards, file validation and differential checks')


if __name__ == '__main__':
    main()
