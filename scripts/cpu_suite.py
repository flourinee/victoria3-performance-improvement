"""Prepare an isolated pure CPU experiment from a pinned upstream source tree."""
import argparse
import io
from pathlib import Path
import shutil
import subprocess
import tarfile

ROOT = Path(__file__).resolve().parents[1]
SUITE = ROOT / '.local/cpu-suite'
UPSTREAM = 'cfef1359c6fa78662150a8bee0addb010c4887fe'
AUTHOR, TRIAL = SUITE / 'author', SUITE / 'candidate'


def replace(path, before, after):
    s = path.read_text(encoding='utf-8')
    if s.count(before) != 1:
        raise ValueError(f'Unexpected anchor in {path.name}')
    path.write_text(s.replace(before, after), encoding='utf-8')


def source(target, revision=UPSTREAM):
    data = subprocess.check_output(['git', 'archive', '--format=tar', revision,
                                    'native', 'third_party', 'tests', 'scripts',
                                    'build.ps1', 'deploy.ps1', 'LICENSE'], cwd=ROOT)
    target.mkdir(parents=True)
    with tarfile.open(fileobj=io.BytesIO(data)) as archive:
        if not all(x.isfile() or x.isdir() for x in archive.getmembers()):
            raise ValueError('Unexpected non-regular upstream source')
        archive.extractall(target, filter='data')


def candidate():
    source(TRIAL)
    shutil.copytree(ROOT/'native/cpu_trials', TRIAL/'native/cpu_trials')
    for path in ('ai/action_runtime.cpp', 'ai/action_runtime.hpp', 'ai/action_batch.hpp',
                 'ai/region_batch.hpp', 'cuda/upstream.hpp', 'scheduling/census.hpp',
                 'scheduling/dual_columns.hpp'):
        dst = TRIAL/'native'/path
        dst.parent.mkdir(exist_ok=True)
        shutil.copyfile(ROOT/'native'/path, dst)
    # The two portable math headers contain no driver calls or .cu files.
    tasks = TRIAL/'native/scheduling/tasks.cpp'
    replace(tasks, '#include "queue.hpp"', '#include "queue.hpp"\n#include "../cpu_trials/trials.hpp"')
    anchor = '    if (!failed_module && !v3::ai::prepare(image, mode, record)) failed_module = "prepare_ai";'
    replace(tasks, anchor, anchor + '\n    if (!failed_module && !v3::cpu_trials::prepare(image, mode, record))'
            ' failed_module = "prepare_cpu_trials";')
    anchor = 'extern "C" __declspec(dllexport) void WINAPI V3TaskStats(unsigned long long* out) {'
    replace(tasks, anchor, anchor + '\n    v3::cpu_trials::report();')
    anchor = 'Build-Target -shared native/scheduling/tasks.cpp'
    replace(TRIAL/'build.ps1', anchor,
            'Build-Target native/cpu_trials/model_test.cpp -o .local/cpu_trials_test.exe\n'
            '& .local/cpu_trials_test.exe\n'
            'if ($LASTEXITCODE) { throw "CPU trial tests failed" }\n' +
            anchor + ' -DV3_CPU_TRIALS native/cpu_trials/trials.cpp native/cpu_trials/bridges.S'
            ' native/ai/action_runtime.cpp')
    # Use the same launcher, timer and process-specific renderer sample for
    # both arms. Never change the installed player's settings or require CUDA.
    anchor = "            env['V3PERF_TEST_TRACE'] = str(trace)"
    replace(TRIAL/'scripts/v3.py', anchor, anchor + """
            if globals().get('CPU_TRIAL', 0):
                env['V3PERF_CPU_TRIAL'] = str(CPU_TRIAL)
                if CPU_AUDIT:
                    env['V3PERF_CPU_CHECK'] = '1'
                if CPU_TRIAL & 1:
                    env['V3PERF_ACTION_BATCH'] = '13' if CPU_AUDIT else '9'
                    env['V3PERF_REGION_STOCK'] = '1'""")
    anchor = "    with (folder / 'ticks.csv').open('w') as ticks, (folder / 'data.csv').open('w') as data:"
    replace(TRIAL/'scripts/benchmark.py', anchor, """    import vram
    clock = ctypes.windll.kernel32.GetTickCount64
    clock.restype = ctypes.c_uint64
    (folder/'clock_ms.txt').write_text(str(clock()))
    with (vram.Monitor(folder, game.pid, began, engines=True),
          (folder/'ticks.csv').open('w') as ticks, (folder/'data.csv').open('w') as data):""")
    for name in ('vram.py', 'live_stats.py', 'action_batch.py'):
        shutil.copyfile(ROOT/'scripts'/name, TRIAL/'scripts'/name)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--candidate-only', action='store_true')
    args = parser.parse_args()
    if not args.candidate_only:
        source(AUTHOR)
    candidate()
