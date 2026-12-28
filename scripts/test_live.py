"""Exercise the optional live worker in a fixture process, with no game attached."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile
import vram

from live_stats import JOBS, MODES


def run_worker(exe, trace, mode):
    env = os.environ.copy()
    env.pop('V3PERF_POP_JOBS', None)
    if mode in ('full-verify', 'full-gpu'):
        env['V3PERF_POP_JOBS'] = '7'
    env.update(V3PERF_LIVE_MARKET=mode, V3PERF_LIVE_DEVICE='0',
               V3PERF_TEST_TRACE=str(trace))
    subprocess.run([exe], check=True, timeout=45, env=env)
    rows = Path(str(trace)+'.live').read_text(encoding='ascii').splitlines()
    fields = dict(field.split('=', 1) for field in rows[-1].split())
    if (fields['mode'] != mode or int(fields['error']) or int(fields['mismatch']) or
            int(fields['shadow' if mode.endswith('verify') else 'applied']) < 8000):
        raise ValueError(f'Worker check failed: {mode}')
    if not mode.endswith('cpu') and int(fields['published']) == 0:
        raise ValueError('No CUDA output')
    if 'V3PERF_POP_JOBS' in env:
        for key in JOBS:
            values = list(map(int, fields[key].split(',')))
            if values[2:6] != ([2,2,2,0] if mode.endswith('verify') else [2,2,0,2]):
                raise ValueError(f'Unexpected population worker counts: {key}')
    print(f"PASS {mode} matches={fields['matches']} published={fields['published']}")


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--capture', type=Path, action='append', default=[])
    args=parser.parse_args()
    local=Path(__file__).resolve().parents[1]/'.local'
    exe=local/'live_driver_test.exe'
    vram.preflight(6144)
    subprocess.run([local/'pop_jobs_driver_test.exe'], check=True, timeout=120)
    subprocess.run([exe], check=True, timeout=120)
    pipeline=local/'market_pipeline_driver_test.exe'
    subprocess.run([pipeline],check=True,timeout=150)
    for path in args.capture:
        subprocess.run([exe,path],check=True,timeout=120)
        subprocess.run([pipeline,path],check=True,timeout=150)
    with tempfile.TemporaryDirectory(dir=local) as folder:
        for mode in MODES:
            run_worker(local/'live_worker_test.exe',Path(folder)/mode,mode)


if __name__ == '__main__':
    main()
