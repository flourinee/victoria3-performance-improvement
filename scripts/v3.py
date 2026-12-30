"""Windows benchmark launcher. Players use V3Performance/Play.exe."""

import hashlib
import os
from pathlib import Path
import subprocess

import psutil
import action_batch

ROOT = Path(__file__).resolve().parents[1]
LOCAL = ROOT / '.local'
EXE = Path(r'C:\Program Files (x86)\Steam\steamapps\common\Victoria 3\binaries\victoria3.exe')
EXE_HASH = 'e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25'
STEAM_APP_ID = '529340'  # native/play_launch.hpp::kSteamAppId
TASK_MODE = (4 | 2048 | 32768 | 2097152 | 268435456 | 2147483648 |
             (1 << 32) | (1 << 33) | (1 << 34) | (1 << 35) | (1 << 36) |
             (1 << 38) | (1 << 40) | (1 << 41) | (1 << 42) |
             (1 << 43) | (1 << 44) | (1 << 45) |
             (1 << 49) | (1 << 50) | (1 << 52) | (1 << 53) | (1 << 54) |
             (1 << 55) | (1 << 58) | (1 << 60) | (1 << 61))  # Must match feature::player.
ALLOCATOR = {
    'MIMALLOC_EAGER_COMMIT': '0',
    'MIMALLOC_DECOMMIT_DELAY': '10',
    'MIMALLOC_SEGMENT_DECOMMIT_DELAY': '100',
}


def digest(path):
    with path.open('rb') as file:
        return hashlib.file_digest(file, 'sha256').hexdigest()


def check_game(exe):
    if exe.name.lower() != 'victoria3.exe' or digest(exe) != EXE_HASH:
        raise ValueError('游戏版本与本机验证的 1.15.3 不同，已取消启动。')
    if any((p.info['name'] or '').lower() == 'victoria3.exe'
           for p in psutil.process_iter(['name'])):
        raise RuntimeError('已有 V3 进程，未启动或修改任何游戏。')


ORDERED = {'cpu': 1, 'verify': 2, 'gpu': 3, 'eager-verify': 4, 'eager': 5}


DEPTHS = (0, 8, 16, 32, 64)
STREAMS = (3, 4, 6, 8)
PIPELINES = ('plain', 'resident', 'forecast', 'priority', 'hybrid', 'lean', 'size', 'adaptive')


def validate_ordered(mode, traced, cuda_capture, live_market, device, jobs, *studies, depth=0, streams=3,
                     pipeline='plain'):
    if pipeline not in PIPELINES or (pipeline != 'plain' and mode not in ('gpu', 'verify')):
        raise ValueError('Invalid ordered pipeline')
    if (type(depth) is not int or depth not in DEPTHS or type(streams) is not int or
            streams not in STREAMS or (depth and mode not in ('gpu', 'verify')) or
            (streams != 3 and mode in (None, 'cpu'))):
        raise ValueError('Invalid ordered depth or stream count')
    if mode is not None and (mode not in ORDERED or not traced or cuda_capture or live_market
                             or device != 0 or jobs or any(s is not None for s in studies)):
        raise ValueError('Ordered batch requires a separate tuned single-player test on device 0')


VALUE_STUDIES = {'timing':1, 'shadow':2, 'shared':3, 'producers':4, 'columns':5, 'routes':6}


def launch(exe, *, tuned=True, test_args=(), trace=None, visible=False, cuda_capture=False,
           live_market=None, market_device=0, pop_jobs=0, post_study=None, producer_window=None, scope_study=None,
           ordered_batch=None, ordered_depth=0, ordered_streams=3, ordered_pipeline='plain',
           upstream=None, upstream_mask=63, ai_schedule=None, upstream_copy=False, render_luid=None,
           value_study=None, value_start=None):
    if value_study is not None or value_start is not None:
        if (not tuned or not test_args or not trace or value_study not in VALUE_STUDIES
                or type(value_start) is not int or value_start < 0
                or type(market_device) is not int or not 0 <= market_device <= 9
                or any(x is not None for x in (post_study, producer_window, scope_study, ordered_batch,
                                                upstream, ai_schedule, render_luid))
                or cuda_capture or live_market or pop_jobs):
            raise ValueError('Invalid isolated value study')
    if render_luid is not None and (not tuned or not test_args or not trace
            or not isinstance(render_luid, str) or len(render_luid) != 16
            or any(c not in '0123456789abcdef' for c in render_luid) or not int(render_luid, 16)):
        raise ValueError('DXGI selection requires a valid isolated benchmark adapter')
    if ai_schedule is not None and (not tuned or not test_args or not trace or ai_schedule not in action_batch.MODES
                                    or cuda_capture or live_market or pop_jobs or post_study is not None
                                    or producer_window is not None or scope_study is not None):
        raise ValueError('Invalid AI schedule benchmark')
    import upstream_stats
    upstream_stats.check_options(upstream, ai_schedule, ordered_batch)
    upstream_stats.validate(upstream, upstream_mask, tuned and test_args and trace and
                            not (cuda_capture or live_market or pop_jobs) and
                            all(x is None for x in (post_study, producer_window, scope_study)),
                            market_device, upstream_copy)
    validate_ordered(ordered_batch, tuned and test_args and trace, cuda_capture, live_market,
                     market_device, pop_jobs, post_study, producer_window, scope_study,
                     depth=ordered_depth, streams=ordered_streams, pipeline=ordered_pipeline)
    if scope_study is not None:
        if (type(scope_study) is not int or scope_study not in range(5) or
                post_study is not None or producer_window is not None):
            raise ValueError('Invalid scope study mode')
    if post_study is not None or producer_window is not None or scope_study is not None:
        if (not tuned or not test_args or not trace or cuda_capture or live_market or
                (post_study is not None and producer_window is not None) or
                (post_study is not None and (type(post_study) is not int or post_study not in range(4))) or
                (producer_window is not None and producer_window not in ('clock','values'))):
            raise ValueError('Invalid single-player probe configuration')
    from live_stats import validate_jobs
    validate_jobs(live_market, pop_jobs)
    if live_market:
        from live_stats import MODES
        if (live_market not in MODES or not tuned or not test_args or not trace or cuda_capture
                or type(market_device) is not int or not 0 <= market_device <= 9):
            raise ValueError('Invalid live market benchmark configuration')
    if cuda_capture and not (tuned and test_args and trace):
        raise ValueError('CUDA capture requires a traced, tuned benchmark')
    check_game(exe)
    cmd = [str(exe), *test_args]
    env = os.environ.copy()
    env.pop('V3PERF_VALUE_STUDY', None)
    env.pop('V3PERF_VALUE_DEVICE', None)
    env.pop('V3PERF_WALL_ROWS', None)
    env.pop('V3PERF_ACTION_BATCH', None)
    env.pop('V3PERF_REGION_STOCK', None)
    env.pop('V3PERF_UPSTREAM', None)
    env.pop('V3PERF_UP_MASK', None)
    env.pop('V3PERF_UP_DEVICE', None)
    env.pop('V3PERF_UP_COPY', None)
    env.pop('V3PERF_ORDERED_BATCH', None)
    env.pop('V3PERF_ORDERED_DEPTH', None)
    env.pop('V3PERF_ORDERED_PIPELINE', None)
    env.pop('V3PERF_ORDERED_STREAMS', None)
    env.pop('V3PERF_POP_JOBS', None)
    env.pop('V3PERF_SCOPE_STUDY', None)
    env.pop('V3PERF_POST_STUDY', None)
    env.pop('V3PERF_PRODUCER_WINDOW', None)
    if test_args:
        # Keep benchmark-only changes local to the child process.
        env = {k: v for k, v in env.items() if not k.startswith(('MIMALLOC_', 'V3PERF_'))}
    if tuned:
        env['V3PERF_ACTIVE'] = '1'
        env.update(ALLOCATOR)
    else:
        env.pop('V3PERF_ACTIVE', None)
        env.pop('V3PERF_TEST_TRACE', None)
        if test_args:
            # A pending Play.exe token must never activate a benchmark baseline.
            env['V3PERF_ACTIVE'] = '0'
    info = subprocess.STARTUPINFO()
    if test_args:
        # Match the game's Play.exe direct launch without changing the parent or Steam files.
        env.setdefault('SteamAppId', STEAM_APP_ID)
        env.setdefault('SteamGameId', STEAM_APP_ID)
        env['TMP'] = env['TEMP'] = str(LOCAL)
        if tuned and trace:
            env['V3PERF_TEST_TRACE'] = str(trace)
            if value_study:
                env.update(V3PERF_TASK_TEST=str(TASK_MODE | (1 << 46)),
                           V3PERF_WALL_WIN=f'{value_start},{value_start+480}', V3PERF_WALL_ROWS='1',
                           V3PERF_INNER_HOOKS='1', V3PERF_VALUE_DEVICE=str(market_device),
                           V3PERF_VALUE_STUDY=str(VALUE_STUDIES[value_study]))
            if render_luid is not None:
                env['V3PERF_BENCH_DXGI'] = render_luid
            if ai_schedule:
                env['V3PERF_ACTION_BATCH'] = str(action_batch.MODES[ai_schedule])
                if action_batch.MODES[ai_schedule] & action_batch.REGION:
                    env['V3PERF_REGION_STOCK'] = '1'
            if upstream is not None:
                env['V3PERF_UPSTREAM'] = str(upstream_stats.MODES[upstream])
                env['V3PERF_UP_MASK'] = str(upstream_mask)
                env['V3PERF_UP_DEVICE'] = str(market_device)
                if upstream_copy:
                    env['V3PERF_UP_COPY'] = '1'
            if ordered_batch is not None:
                env['V3PERF_ORDERED_BATCH'] = str(ORDERED[ordered_batch])
                env['V3PERF_ORDERED_DEPTH'] = str(ordered_depth)
                env['V3PERF_ORDERED_PIPELINE'] = str(PIPELINES.index(ordered_pipeline))
                env['V3PERF_ORDERED_STREAMS'] = str(ordered_streams)
            if scope_study is not None:
                env['V3PERF_SCOPE_STUDY'] = str(scope_study)
            if post_study is not None:
                env['V3PERF_POST_STUDY'] = str(post_study)
            if producer_window is not None:
                env['V3PERF_PRODUCER_WINDOW'] = '2' if producer_window == 'values' else '1'
            if cuda_capture:
                env['V3PERF_CUDA_CAPTURE'] = '1'
            if live_market:
                env['V3PERF_LIVE_MARKET'] = live_market
                env['V3PERF_LIVE_DEVICE'] = str(market_device)
                if pop_jobs:
                    env['V3PERF_POP_JOBS'] = str(pop_jobs)
        if not visible:
            info.dwFlags = subprocess.STARTF_USESHOWWINDOW
            info.wShowWindow = 0
    return psutil.Popen(cmd, cwd=exe.parent, env=env, startupinfo=info)
