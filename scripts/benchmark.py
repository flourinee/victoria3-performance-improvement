"""Replay a pinned fixture or local .v3 copy in an isolated Victoria 3 user directory."""

import argparse
from contextlib import contextmanager, nullcontext
import csv
import ctypes
import datetime as dt
import hashlib
import json
import mmap
import os
from pathlib import Path
import re
import shutil
import statistics
import time

import psutil

import live_stats
import action_batch
import upstream_stats
from ordered_stats import ordered_evidence, ordered_window
import vram
from benchmark_errors import ErrorHistory
from benchmark_install import resolve_exe, verify_install
from benchmark_save import custom_window, read_date
from v3 import (ALLOCATOR, DEPTHS, EXE_HASH, LOCAL, ORDERED, PIPELINES, STREAMS, TASK_MODE,
                VALUE_STUDIES, check_game, digest, launch, validate_ordered)

INPUT_HASH = 'd2f452420f2614053acde7f2a2fd8181d83923050d000a1b78e6f1ec807aee39'
START = dt.datetime(1894, 2, 1)
DAYS = 120
WAR_SOURCE = 'seed1914_20261219_231845'
LATE_SOURCE = 'seed1914_20261220_002311'
LATE_HASH = '765988f33328eccd2b780d07a8c8175eb1a9d737564a42515f93585ca735c491'
IW1920_MOD_DIR = 'victoria_industry_refinement_v3_dev'
IW1920_MOD_NAME = '工业与财富 / Industry & Wealth (I&W) [v3.0 DEV]'
VC1878_MOD_DIR = 'Victorian Century'
VC1878_MOD_NAME = 'Victorian Century'
WAR_HASH = {
    1: '4769701f84beffba475bfe0a48eb8fd69c56f2a876f3b3d20b4214a03be311e8',
    7: '8f7a7909cc571c57160e16f85967ca13486c38fc31533a13d47224acce59c93e',
}


def fixture_save(year, month=1):
    if month != 1 and (year, month) not in ((1878, 10), (1902, 7), (1920, 7)):
        raise ValueError('未验证的测试月份')
    if year == 1878:
        if month != 10:
            raise ValueError('未验证的测试月份')
        manifest = json.loads((LOCAL / 'vc1878/manifest.json').read_text('utf8'))
        if (manifest.get('exe_sha256') != EXE_HASH or manifest.get('date') != '1878.10.1' or
                manifest.get('mod_dir') != VC1878_MOD_DIR):
            raise ValueError('1878 年基准清单不匹配')
        path = LOCAL / 'vc1878/input.v3'
        if path.resolve(strict=True) != path:
            raise ValueError('1878 年测试存档必须保留在原工作区')
        return path, manifest['save_sha256']
    if year == 1894:
        return LOCAL / 'warm/save games/input.v3', INPUT_HASH
    if year == 1902:
        path = LOCAL / WAR_SOURCE / 'conflicts' / f'1902.{month}.1.v3'
        if path.resolve(strict=True) != path:
            raise ValueError('战争存档必须保留在工作区原始目录')
        return path, WAR_HASH[month]
    if year == 1908:
        path = LOCAL / LATE_SOURCE / 'save games/autosave_1.v3'
        if path.resolve(strict=True) != path:
            raise ValueError('1908 年测试存档必须保留在原工作区')
        return path, LATE_HASH
    if year == 1920:
        if month != 7:
            raise ValueError('未验证的测试月份')
        manifest = json.loads((LOCAL / 'iw1920/manifest.json').read_text('utf8'))
        if (manifest.get('exe_sha256') != EXE_HASH or manifest.get('date') != '1920.7.14' or
                manifest.get('mod_dir') != IW1920_MOD_DIR):
            raise ValueError('1920 年基准清单不匹配')
        path = LOCAL / 'iw1920/input.v3'
        if path.resolve(strict=True) != path:
            raise ValueError('1920 年测试存档必须保留在原工作区')
        return path, manifest['save_sha256']
    if year != 1914:
        raise ValueError('未验证的测试年份')
    seed = json.loads((LOCAL / '1914.json').read_text())
    if (not re.fullmatch(r'seed1914_20\d{6}_\d{6}', seed['source']) or
            seed['date'] != '1914.1.1' or seed['input_sha256'] != INPUT_HASH or
            seed['exe_sha256'] != EXE_HASH or seed['ticks_to_january'] != 20 * 365 * 4):
        raise ValueError('1914 年基准来源不匹配')
    path = LOCAL / seed['source'] / 'save games/autosave.v3'
    if path.resolve(strict=True) != path:
        raise ValueError('测试存档必须保留在工作区原始目录')
    return path, seed['save_sha256']


def window_days(year, month=1):
    return 60 if (year, month) == (1878, 10) else DAYS


def window(year, month=1):
    """Warm up a month, time window_days, compare the next half-yearly save."""
    start = dt.datetime(year, month + 1, 1)
    checkpoint = f'{year + 1}.1.1' if month in (7, 10) else f'{year}.7.1'
    return start, checkpoint, checkpoint[:-1] + '2'


def custom_plan(date):
    """Use the first half-yearly save strictly after the timed interval."""
    start, end, _ = custom_window(date, DAYS)
    year, month = (end.year, 7) if end.month < 7 else (end.year + 1, 1)
    return start, end, f'{year}.{month}.1', f'{year}.{month}.2'


def user_directory():
    path = ctypes.create_unicode_buffer(260)
    if ctypes.windll.shell32.SHGetFolderPathW(None, 5, None, 0, path) != 0:
        raise ValueError('无法定位文档目录，请用 --user-dir 指定游戏用户目录')
    return Path(path.value) / 'Paradox Interactive/Victoria 3'


def mod_digest(content):
    files = []
    for mod in content['enabledMods']:
        root = Path(mod['path'])
        # The installed naval mods use separate junctions for each content directory.
        for child in root.iterdir():
            target = child.resolve(strict=True)
            for file in target.rglob('*') if target.is_dir() else [target]:
                if file.is_file():
                    files.append((root.name, child.name, file.relative_to(target).as_posix(), digest(file)))
    return hashlib.sha256(json.dumps(sorted(files)).encode()).hexdigest()


# Section length and full normalized save digest, each verified on two stock runs.
WAR_STATE = {
    '1879.1.1': (16215511, 'f059a4d1ea625eedd35e8f37adf33bf19b584e9694ab8e3e7f92668b8aac7a8d'),
    '1902.7.1': (1550681, '18cc9aad35b7cce8c44a9e21e8d2985e730b3cb2794ec568454802b9c2702720'),
    '1908.7.1': (830101, 'bb8146108b43a42f5f71c4feac6cede16a7135b335ab6485e404d529dd081551'),
    '1921.1.1': (1578322, 'f0704832a8a343b6fa3ead11ab5afb163a85ddf86989f001ae7013b8e4f16f68'),
}
SHIP_TOKEN = re.compile(rb'(\n\t\t\tend_ships_breakdown="\x16ships!\x15v; [0-9]+\x15!\x15tooltippable_concept '
                        rb'\x15tooltip:dw_1813705710,)(cD[A-Za-z0-9+/]{6}AAA=)'
                        rb'(?=,DATA_GAME_CONCEPT_TYPE_NAME_TOOLTIP,GameConceptTypeTooltip )')


def war_section(block, date='1902.7.1'):
    expected = {
        '1879.1.1': (4, 2, 1),
        '1902.7.1': (106, 106, 1),
        '1908.7.1': (92, 62, 1),
        '1921.1.1': (128, 128, 1),
    }
    if date not in WAR_STATE:
        raise ValueError('未验证的战争存档')
    # Keep the tooltip tokens inherited from the input save, including their positions.
    inherited = b'cDP/B8gCAAA=' if date == '1908.7.1' else (b'cDP/EcEDAAA=' if date == '1879.1.1' else None)
    tokens = [m[2] for m in SHIP_TOKEN.finditer(block)]
    current = [t for t in tokens if t != inherited]
    if (len(tokens), len(current), len(set(current))) != expected[date]:
        raise ValueError('海战提示令牌数量或值与校验样本不符')
    return SHIP_TOKEN.sub(lambda m: m[0] if m[2] == inherited else m[1] + b'------------', block)


def state_digest(save, date='1894.7.1', *, war_check=False):
    """Compare text saves, normalizing the variable header word and local clock metadata."""
    with save.open('rb') as stream:
        head = stream.read(4096)
        stamp = f'\n\tgame_date={date}\n'.encode('ascii')
        if stamp not in head.partition(b'\n}\n')[0] + b'\n':
            raise ValueError(f'未找到 {date} 的文本存档')
        # Match only the host date directly after the verified save date.
        # Use the original fixture's host date so earlier digests stay comparable.
        head = re.sub(re.escape(stamp) + rb'\treal_date=\d{1,3}\.\d{1,2}\.\d{1,2}\n',
                      stamp + b'\treal_date=126.12.19\n', head, count=1)
        head, headers = re.subn(rb'^SAV0100[\da-fA-F]{8}(?=[\da-fA-F]{8}\n)', b'SAV0100--------', head)
        head, stamps = re.subn(rb'\nlocal_date_time=\{\n\tpacked_date_time=\d+\n\}', b'', head)
        if (headers, stamps) != (1, 1):
            raise ValueError('存档格式与验证样本不匹配')
        result = hashlib.sha256(head)
        if war_check:
            with mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
                lo = data.find(b'\nnaval_battle_manager={\n\tdatabase={\n', 4096)
                hi = data.find(b'\nnaval_mission_manager={\n\tdatabase={\n', lo)
                if date not in WAR_STATE or lo < 4096 or hi - lo != WAR_STATE[date][0]:
                    raise ValueError('未验证的战争存档')
                with memoryview(data) as view:
                    result.update(view[4096:lo])
                    result.update(war_section(data[lo:hi], date))
                    result.update(view[hi:])
            if result.hexdigest() != WAR_STATE[date][1]:
                raise ValueError('战争存档包含提示令牌之外的变化')
            return result.hexdigest()
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            result.update(block)
    return result.hexdigest()


def measure(folder, start=START, days=DAYS):
    if (folder / 'overlap.txt').exists():
        raise ValueError('另一 V3 实例与本轮重叠')
    ticks = []
    speed = None
    for line in (folder / 'ticks.csv').read_text(encoding='utf-8').splitlines():
        if 'Changing game speed to:' in line:
            speed = int(line.split()[-1])
        if 'Processing Tick:' in line:
            if speed != 4:
                raise ValueError('未能确认五速')
            ticks.append((dt.datetime(*map(int, line.split()[-1].split('.'))),
                          float(line.split(',')[0])))
    # The game uses a 365-day calendar, including in 1908.
    expected = [start]
    for _ in range(4 * days):
        tick = expected[-1] + dt.timedelta(hours=6)
        if tick.month == 2 and tick.day == 29:
            tick += dt.timedelta(days=1)
        expected.append(tick)
    window = [(date, t) for date, t in ticks if start <= date <= expected[-1]]
    if [date for date, _ in window] != expected:
        raise ValueError('测量区间存在缺失、重复或乱序 tick')
    # Several complete lines can arrive in one poll. Only the two endpoints are timed.
    times = [t for _, t in window]
    if times[-1] <= times[0] or any(b < a for a, b in zip(times, times[1:])):
        raise ValueError('采样时间未单调递增')
    with (folder / 'data.csv').open() as file:
        samples = [row for row in csv.reader(file) if times[0] <= float(row[0]) < times[-1]]
    boundaries = [times[0], *(float(row[0]) for row in samples), times[-1]]
    if len(samples) < 2 or any(b < a or b - a > 1 for a, b in zip(boundaries, boundaries[1:])):
        raise ValueError('内存采样不完整')
    seconds = times[-1] - times[0]
    result = dict(seconds=round(seconds, 3), days_per_second=round(days / seconds, 3),
                  private_mib=round(statistics.median(int(row[2]) for row in samples) / 2**20, 1),
                  working_set_mib=round(statistics.median(int(row[3]) for row in samples) / 2**20, 1),
                  samples=len(samples))
    if len({len(row) for row in samples}) != 1:
        raise ValueError('采样列不完整')
    if len(samples[0]) >= 7:
        cpu = [float(row[6]) for row in samples]
        span = float(samples[-1][0]) - float(samples[0][0])
        if span <= 0 or any(a > b for a, b in zip(cpu, cpu[1:])):
            raise ValueError('进程 CPU 计时不连续')
        result['cpu_seconds_per_second'] = round((cpu[-1] - cpu[0]) / span, 3)
        if len(samples[0]) >= 8:
            cycles = [int(row[7]) for row in samples]
            if any(a > b for a, b in zip(cycles, cycles[1:])) or cycles[-1] == cycles[0]:
                raise ValueError('进程周期计数不连续')
            result['process_cycles_per_second'] = round((cycles[-1] - cycles[0]) / span)
    return result


def read_ticks(log, offset, ticks, began):
    # A multi-year run can rotate the active log between polls.
    if log.stat().st_size < offset:
        previous = log.with_suffix('.1.log')
        if previous.stat().st_size < offset:
            raise ValueError('轮换日志与已读取的进度不符')
        read_ticks(previous, offset, ticks, began)
        offset = 0
    with log.open('rb') as stream:
        stream.seek(offset)
        for line in stream:
            if not line.endswith(b'\n'):
                break
            offset += len(line)
            print(f'{time.perf_counter()-began:.7f},' + line.decode('utf8').rstrip(), file=ticks)
    return offset


def collect(game, folder, history, *, timeout=360, monitor=False):
    log = folder / 'logs/dedicated_server.log'
    offset = 0
    began = time.perf_counter()
    previous = set()
    sample_at = check_at = 0
    cycles = ctypes.c_uint64()
    handle = ctypes.c_void_p(int(game._handle))
    query_cycles = ctypes.windll.kernel32.QueryProcessCycleTime
    if monitor:
        tick_ms = ctypes.windll.kernel32.GetTickCount64
        tick_ms.restype = ctypes.c_uint64
        (folder/'clock_ms.txt').write_text(str(tick_ms()))
    with (vram.Monitor(folder, game.pid, began, engines=monitor == 'adapter') if monitor else nullcontext(),
          (folder / 'ticks.csv').open('w', encoding='utf-8') as ticks,
          (folder / 'data.csv').open('w') as data):
        while game.poll() is None:
            now = time.perf_counter() - began
            if now > timeout:
                raise TimeoutError('测试超时，仅终止本轮启动的游戏进程')
            try:
                offset = read_ticks(log, offset, ticks, began)
            except FileNotFoundError:
                if offset and log.exists() and log.stat().st_size < offset:
                    raise
            if now >= check_at:
                history.poll()
                current = set(psutil.pids())
                for pid in current - previous - {game.pid}:
                    try:
                        if psutil.Process(pid).name().lower() == 'victoria3.exe':
                            (folder / 'overlap.txt').write_text(f'{now:.3f} PID {pid}')
                    except psutil.Error:
                        continue
                previous = current
                check_at = now + 1
            if now >= sample_at:
                m = game.memory_info()
                cpu = game.cpu_times()
                if not query_cycles(handle, ctypes.byref(cycles)):
                    if game.poll() is not None:
                        break
                    cycles.value = 0
                sampled = time.perf_counter() - began
                print(f'{sampled:.4f},{time.time():.4f},{m.private},{m.rss},{m.peak_pagefile},{m.peak_wset},'
                      f'{cpu.user + cpu.system:.7f},{cycles.value}', file=data)
                sample_at = sampled + .2
            time.sleep(.01)


def record_exit(folder, meta, history, exit_code, *, failure=None):
    """Keep crash evidence separate from manifests eligible for comparison."""
    meta.update(exit_code=exit_code, error_log_sha256=[])
    if failure is not None:
        meta['failure'] = type(failure).__name__
    try:
        if exit_code == 0 and failure is None:
            meta['error_log_sha256'] = history.finish()
        else:
            try:
                meta['failed_error_log_sha256'] = history.finish()
            except (OSError, ValueError):
                meta['failed_error_log_sha256'] = None
    finally:
        # Keep the actual exit status even if sealing fails. An empty manifest
        # makes a zero exit with incomplete evidence ineligible for comparison.
        (folder / 'run.json').write_text(json.dumps(meta, indent=2))
    if exit_code != 0 and failure is None:
        raise RuntimeError('本轮游戏异常退出')


@contextmanager
def exclusive_run():
    """Keep concurrent benchmark launches out of the shared shader cache."""
    lock = LOCAL / 'benchmark.lock'
    try:
        fd = os.open(lock, os.O_CREAT | os.O_EXCL | os.O_WRONLY | getattr(os, 'O_TEMPORARY', 0))
    except FileExistsError as exc:
        raise RuntimeError('工作区内已有基准测试运行，请按顺序进行对照') from exc
    try:
        yield
    finally:
        os.close(fd)  # Windows deletes O_TEMPORARY on close, even if the process exits.
        if not hasattr(os, 'O_TEMPORARY'):
            lock.unlink()


def prepare_custom(save, user_dir, folder):
    source = Path(save).expanduser().resolve(strict=True)
    if source.suffix.lower() != '.v3' or not source.is_file():
        raise ValueError('请选择一个 .v3 存档文件')
    root = Path(user_dir or user_directory()).expanduser().resolve(strict=True)
    content = json.loads((root / 'content_load.json').read_text('utf-8-sig'))
    if not isinstance(content, dict) or not isinstance(content.get('enabledMods'), list):
        raise ValueError('content_load.json 中缺少有效的 enabledMods 列表')
    for mod in content['enabledMods']:
        if not isinstance(mod, dict) or not isinstance(mod.get('path'), str) or not mod['path'].strip():
            raise ValueError('播放集中的 Mod 缺少有效路径')
        path = (root / mod['path']).resolve(strict=True)
        if not path.is_dir():
            raise ValueError('Mod 路径无效，无法复现该播放集')
        mod['path'] = path.as_posix()
    settings = json.loads((root / 'pdx_settings.json').read_text('utf-8-sig'))
    if not isinstance(settings, dict) or any(not isinstance(settings.get(k, {}), dict) for k in ('game', 'Audio')):
        raise ValueError('pdx_settings.json 的游戏或音频设置无效')
    # Never reuse a live game directory or move an input as part of the shader cache.
    work = folder.parent.resolve()
    cache = work / 'custom-cache'
    inputs = [root, source, *(Path(mod['path']) for mod in content['enabledMods'])]
    if (folder.exists() or folder.resolve() != folder.absolute() or cache.resolve() != cache
            or any(work.is_relative_to(p) or p.is_relative_to(cache) for p in inputs)):
        raise ValueError('基准目录或着色器缓存与输入重叠，请使用独立的工作目录')
    for data in (content, settings):
        for key in list(data):
            if key.casefold() == 'account':
                del data[key]
    settings.setdefault('game', {}).update(autosave='halfyear', save_on_exit=False)
    settings.setdefault('Audio', {})['volume.bus:/'] = 0
    expected = digest(source)
    save_date = read_date(source)
    start, end, checkpoint, until = custom_plan(save_date)
    target = folder / 'save games/input.v3'
    folder.mkdir(parents=True)
    target.parent.mkdir()
    shutil.copyfile(source, target)
    if digest(target) != expected or digest(source) != expected:
        raise ValueError('复制期间原存档发生变化，已取消本轮')
    for name, dest, data in [('input_settings.json', 'pdx_settings.json', settings),
                             ('input_content.json', 'content_load.json', content)]:
        (folder / name).write_text(json.dumps(data, sort_keys=True), encoding='utf8')
        shutil.copyfile(folder / name, folder / dest)
    info = dict(custom_save=True, start=start.date().isoformat(), end=end.date().isoformat(),
                days=DAYS, checkpoint=checkpoint, until=until, save_sha256=expected,
                year=save_date.year, month=save_date.month, content_sha256=digest(folder / 'input_content.json'))
    return info, content


def replay(profile, navy_copy=False, *, vulkan=False, late=False, war=None, year=None,
           game_dir=None, save=None, user_dir=None, visible=False, cuda_capture=False,
           live_market=None, market_device=0, vram_stats=False, min_free_vram_mib=6144,
           pop_jobs=0, post_study=None, producer_window=None, scope_study=None, ordered_batch=None,
           ordered_depth=0, ordered_streams=3, ordered_pipeline='plain', upstream=None, upstream_mask=63,
           ai_schedule=None, upstream_copy=False, verify_adapter=False, render_on_cuda=False,
           value_study=None):
    if value_study is not None:
        if (profile != 'tuned' or save is None or value_study not in VALUE_STUDIES
                or any(x is not None for x in (post_study, producer_window, scope_study, ordered_batch,
                                                upstream, ai_schedule))
                or vulkan or render_on_cuda or cuda_capture or live_market or pop_jobs
                or type(market_device) is not int or not 0 <= market_device <= 9):
            raise ValueError('Value study requires a separate DX11 tuned custom-save replay')
        verify_adapter = True
    if render_on_cuda:
        if profile != 'tuned':
            raise ValueError('DXGI selection requires a tuned OrderedBatch test')
        verify_adapter = True
    if verify_adapter:
        if vulkan or save is None:
            raise ValueError('Adapter verification requires a DX11 custom run')
        vram_stats = True
    if ai_schedule is not None and (profile != 'tuned' or save is None or ai_schedule not in action_batch.MODES
                                    or cuda_capture or live_market or pop_jobs or post_study is not None
                                    or producer_window is not None or scope_study is not None):
        raise ValueError('AI schedule requires an explicit tuned custom-save run')
    upstream_stats.validate(upstream, upstream_mask, profile == 'tuned' and save is not None and
                            not (cuda_capture or live_market or pop_jobs) and
                            all(x is None for x in (post_study, producer_window, scope_study)),
                            market_device, upstream_copy)
    upstream_stats.check_options(upstream, ai_schedule, ordered_batch)
    if upstream is not None:
        vram_stats = True
    validate_ordered(ordered_batch, profile == 'tuned' and save is not None, cuda_capture, live_market,
                     market_device, pop_jobs, post_study, producer_window, scope_study,
                     depth=ordered_depth, streams=ordered_streams, pipeline=ordered_pipeline)
    if ordered_batch is not None:
        vram_stats = True
    if scope_study is not None:
        if (type(scope_study) is not int or scope_study not in range(5) or
                post_study is not None or producer_window is not None):
            raise ValueError('Invalid scope study mode')
    if post_study is not None or producer_window is not None or scope_study is not None:
        if (profile != 'tuned' or save is None or cuda_capture or live_market or
                (post_study is not None and producer_window is not None)):
            raise ValueError('Study requires a separate tuned custom-save run')
        vram_stats = True
    live_stats.validate_jobs(live_market, pop_jobs)
    preparing = profile == 'seed1914'
    tuned = profile not in ('base', 'seed1914')
    if (live_market or vram_stats) and save is None:
        raise ValueError('Market and GPU memory experiments require --save')
    if live_market and (not tuned or cuda_capture or live_market not in live_stats.MODES):
        raise ValueError('Invalid live market configuration')
    if cuda_capture and not tuned:
        raise ValueError('CUDA capture requires the tuned profile')
    if save is not None and (navy_copy or late or war is not None or year is not None or preparing):
        raise ValueError('自选存档不能与固定基准场景混用')
    if user_dir is not None and save is None:
        raise ValueError('--user-dir 仅适用于 --save')
    if year is not None and (year not in (1878, 1894, 1908, 1914, 1920) or late or preparing or war is not None):
        raise ValueError('不能同时设置多个基准存档')
    if war is not None and (war not in WAR_HASH or late or preparing):
        raise ValueError('不能同时设置多个基准存档')
    if preparing and (not navy_copy or vulkan or late):
        raise ValueError('生成 1914 年基准必须使用固定海军副本和默认后端')
    exe = resolve_exe(game_dir)
    check_game(exe)
    install = verify_install(exe, tuned=tuned)
    folder = LOCAL / (profile + dt.datetime.now().strftime('_%Y%m%d_%H%M%S_%f'))
    if save is not None:
        meta, content = prepare_custom(save, user_dir, folder)
        if value_study:
            date = read_date(folder / 'save games/input.v3')
            start = dt.datetime.fromisoformat(meta['start'])
            # The first logged tick follows the save by six game hours.
            from mp_compare import game_hour
            meta.update(value_study=value_study, value_start=(game_hour(start)-game_hour(date))//6-1,
                        market_device=market_device)
        fixture = LOCAL / 'custom-cache'
        fixture.mkdir(exist_ok=True)
    else:
        meta, content = prepare_fixture(folder, preparing, navy_copy, late, war, year)
        fixture = LOCAL / 'warm'
    if 'mods_sha256' not in meta:
        meta['mods_sha256'] = mod_digest(content)
    if cuda_capture:
        meta['cuda_capture'] = True
    if ai_schedule:
        if action_batch.MODES[ai_schedule] & action_batch.REGION:
            action_batch.check_scripts(exe, content)
        meta['ai_schedule'] = ai_schedule
    if upstream is not None:
        meta.update(upstream=upstream, upstream_mask=upstream_mask,
                    upstream_device=market_device, upstream_copy=upstream_copy)
    if ordered_batch is not None:
        meta.update(ordered_batch=ordered_batch, ordered_depth=ordered_depth, ordered_streams=ordered_streams,
                    ordered_pipeline=ordered_pipeline, ordered_routing=1)
    if scope_study is not None:
        meta['scope_study'] = scope_study
    if post_study is not None:
        meta['post_study'] = post_study
    if producer_window is not None:
        meta['producer_window'] = producer_window
    if live_market:
        meta.update(live_market=live_market, market_device=market_device, pop_jobs=pop_jobs)
    if live_market or vram_stats:
        meta.update(vram_stats=True, min_free_vram_mib=min_free_vram_mib)
    if render_on_cuda:
        meta['render_on_cuda'] = True
    meta.update(files_verified=install, profile=profile, visible=visible,
                settings_sha256=digest(folder / 'pdx_settings.json'))
    with exclusive_run():
        return run_game(folder, exe, fixture, content, meta, vulkan, tuned, preparing,
                        market_device if verify_adapter else None)


def prepare_fixture(folder, preparing, navy_copy, late, war, year):
    fixture = LOCAL / 'warm'
    year, month = ((1902, war) if war else
                   ((1878, 10) if year == 1878 else
                    ((1920, 7) if year == 1920 else (1914 if late else year or 1894, 1))))
    save, expected = fixture_save(year, month)
    if digest(save) != expected:
        raise ValueError(f'不是本次验证的 {year} 年存档')
    (folder / 'save games').mkdir(parents=True)
    shutil.copyfile(save, folder / 'save games/input.v3')
    if year == 1878:
        mod_path = (LOCAL / 'vc1878/mod' / VC1878_MOD_DIR).resolve(strict=True)
        content = {'enabledMods': [{'path': str(mod_path)}], 'enabledUGC': [], 'disabledDLC': []}
    elif year == 1920:
        mod_path = (LOCAL / 'iw1920/mod' / IW1920_MOD_DIR).resolve(strict=True)
        content = {'enabledMods': [{'path': str(mod_path)}], 'enabledUGC': [], 'disabledDLC': []}
    else:
        content = json.loads((fixture / 'content_load.json').read_text('utf8'))
        if navy_copy or year != 1894:
            for mod, name in zip(content['enabledMods'], ['Naval Treaty Expanded', 'Naval Overhaul'], strict=True):
                mod['path'] = str((LOCAL / 'navy' / name).resolve(strict=True))
    (folder / 'content_load.json').write_text(json.dumps(content))
    mod_hash = mod_digest(content)
    if year == 1878:
        if mod_hash != json.loads((LOCAL / 'vc1878/manifest.json').read_text('utf8'))['mods_sha256']:
            raise ValueError('Victorian Century Mod 副本与基准清单不同')
    elif year == 1920:
        if mod_hash != json.loads((LOCAL / 'iw1920/manifest.json').read_text('utf8'))['mods_sha256']:
            raise ValueError('工业与财富 Mod 副本与基准清单不同')
    elif year != 1894:
        source = LOCAL / '1914.json' if year == 1914 else LOCAL / (WAR_SOURCE if war else LATE_SOURCE) / 'run.json'
        if mod_hash != json.loads(source.read_text())['mods_sha256']:
            raise ValueError('海军 Mod 副本与生成存档时不同')
    settings = json.loads((fixture / 'pdx_settings.json').read_text('utf8'))
    settings['game'].update(autosave='halfyear', save_on_exit=False)
    settings['Audio']['volume.bus:/'] = 0
    settings_path = folder / 'pdx_settings.json'
    settings_path.write_text(json.dumps(settings))
    until = '1914.1.2' if preparing else window(year, month)[2]
    return dict(year=year, month=month, save_sha256=expected, until=until,
                mods_sha256=mod_hash), content


def session_log_snapshot(paths):
    """Remember each file's identity and length without holding it open during rotation."""
    snapshot = {}
    for path in paths:
        try:
            with path.open('rb') as stream:
                snapshot[path] = os.fstat(stream.fileno())
        except FileNotFoundError:
            snapshot[path] = None
    return snapshot


def runtime_records(snapshot, pid):
    """Check only new runtime session records for this process."""
    for path, before in snapshot.items():
        try:
            stream = path.open('rb')
        except FileNotFoundError:
            continue
        with stream:
            # Runtime startup can rotate an oversized log before writing session_active.
            after = os.fstat(stream.fileno())
            if before and os.path.samestat(before, after) and after.st_size >= before.st_size:
                stream.seek(before.st_size)
            data = stream.read().decode('utf8', errors='replace')
        for record in re.split(r'(?m)^=====', data):
            lines = set(record.splitlines())
            if {f'pid={pid}', 'stage=runtime'} <= lines:
                yield lines


def session_evidence(snapshot, pid):
    return any('reason=session_active' in lines for lines in runtime_records(snapshot,pid))


def scope_coverage(details):
    # A dispatch may run work inline on the calling thread. Every item in
    # the native descriptor must be counted once before interpreting latency.
    def count(label, key):
        value=int(details[label][key])
        if value < 0:
            raise ValueError('Negative diagnostic count')
        return value
    try:
        for label in ('dispatch','states','markets'):
            if (count(label,'batches')!=count(label,'seen') or
                    count(label,'width')!=count(label,'jobs') or
                    count(label,'overlaps') or count(label,'mismatch')):
                raise ValueError('Incomplete native dispatch coverage')
        if (count('supply','rows')!=count('supply','reads') or count('supply','unmatched')
                or count('ai','excess') or count('ai','changed')
                or count('marks','duplicate')>count('marks','registrations')
                or count('marks','already')>count('marks','accepted')):
            raise ValueError('Inconsistent dispatch or lookup evidence')
    except (KeyError, TypeError) as exc:
        raise ValueError('Missing scope counters') from exc


def study_evidence(snapshot, pid, meta):
    if 'scope_study' in meta:
        prefix = f"[scope_study] mode={meta['scope_study']} "
    elif 'post_study' in meta:
        prefix = f"[post_study] mask={meta['post_study']} "
    else:
        prefix = f"[producer_window] values={int(meta['producer_window']=='values')} "
    rows = [s for lines in runtime_records(snapshot,pid) if 'reason=session_exit' in lines
            for s in lines if s.startswith(prefix)]
    if len(rows) != 1:
        raise ValueError('Missing matching study counters from the selected build')
    if 'scope_study' in meta:
        counters = dict(pair.split('=',1) for pair in rows[0].split()[1:])
        if counters.get('incorrect') != '0' or counters.get('proof_errors') != '0':
            raise ValueError('Scope consistency failure')
    if meta.get('scope_study') == 4:
        details = {}
        for lines in runtime_records(snapshot, pid):
            if 'reason=session_exit' not in lines or rows[0] not in lines:
                continue
            for line in lines:
                if line.startswith('[scope_') and not line.startswith(prefix):
                    label, *fields = line.split()
                    details[label[7:-1]] = dict(x.split('=',1) for x in fields)
        need = {'ai','marks','dispatch','score','kind1','country','states','markets','supply','proof'}
        if not need <= details.keys():
            raise ValueError('Incomplete scope audit')
        scope_coverage(details)
        meta['scope_details'] = details
    return rows[0]


def run_game(folder, exe, fixture, content, meta, vulkan, tuned, preparing, adapter=None):
    verify_adapter = adapter is not None
    until = meta['until']
    args = ['-userdir=' + folder.as_posix(), '-debug_mode', '-handsoff', '-run_until=' + until,
            '-loadsave=input', '-no_notifications', '-no_crash_reporter', '-only_log_asserts',
            '-noaudio', '-nofilewatcher']
    cache = fixture / ('shadercache-vulkan' if vulkan else 'shadercache')
    if vulkan:
        args.append('-vulkan')
    if cache.resolve() != cache.absolute():
        raise ValueError('着色器缓存不能指向其他目录')
    if vulkan or meta.get('custom_save'):
        cache.mkdir(exist_ok=True)
    logs = [exe.parent / 'V3Performance/v3perf_error.log', LOCAL / 'v3perf_error.log']
    snapshot = session_log_snapshot(logs)
    history = ErrorHistory(folder)
    cache.rename(folder / 'shadercache')
    game = None
    try:
        # Copying the input and hashing a large playset can outlast a launcher handoff.
        if meta['files_verified'] != verify_install(exe, tuned=tuned):
            raise RuntimeError('准备期间安装文件有变动')
        if meta.get('vram_stats'):
            if verify_adapter:
                meta['adapter_check'] = vram.selected_board(adapter, meta['min_free_vram_mib'])
                meta['vram_free_before_mib'] = [x['free'] for x in meta['adapter_check']['inventory']]
            else:
                meta['vram_free_before_mib'] = vram.preflight(meta['min_free_vram_mib'])
            meta['adapters'] = vram.adapters()
        game = launch(exe, tuned=tuned, test_args=args, trace=folder / 'engine.csv',
                      visible=meta['visible'], cuda_capture=meta.get('cuda_capture', False),
                      live_market=meta.get('live_market'),
                      market_device=meta.get('upstream_device', meta.get('market_device', 0)),
                      upstream_copy=meta.get('upstream_copy', False),
                      render_luid=meta['adapter_check']['luid'] if meta.get('render_on_cuda') else None,
                      pop_jobs=meta.get('pop_jobs', 0), post_study=meta.get('post_study'),
                      producer_window=meta.get('producer_window'), scope_study=meta.get('scope_study'),
                      ordered_batch=meta.get('ordered_batch'), ordered_depth=meta.get('ordered_depth', 0),
                      ordered_streams=meta.get('ordered_streams', 3),
                      ordered_pipeline=meta.get('ordered_pipeline', 'plain'),
                      upstream=meta.get('upstream'), upstream_mask=meta.get('upstream_mask', 63),
                      ai_schedule=meta.get('ai_schedule'), value_study=meta.get('value_study'),
                      value_start=meta.get('value_start'))
        meta.update(pid=game.pid, exit_code=None, error_log_sha256=[])
        print(folder, game.pid, flush=True)
        command = game.cmdline()
        if command != game.args or command[1] != args[0]:
            raise ValueError('实际进程参数与隔离测试不符')
        if meta.get('custom_save'):
            # Keep local installation and user paths out of the comparison metadata.
            command = [exe.name, '-userdir=<isolated>', *command[2:]]
        meta.update(command=command, allocator=ALLOCATOR if tuned else {}, exe_sha256=digest(exe))
        if tuned:
            meta.update(task_mode=TASK_MODE | ((1 << 46) if meta.get('value_study') else 0),
                        queue_sha256=meta['files_verified'][str(Path('V3Performance/V3TaskQueue.dll'))])
        (folder / 'run.json').write_text(json.dumps(meta, indent=2))
        try:
            if preparing:
                collect(game, folder, history, timeout=5400)
            elif meta.get('custom_save') or meta['year'] == 1878:
                if meta.get('vram_stats'):
                    collect(game, folder, history, timeout=900, monitor='adapter' if verify_adapter else True)
                else:
                    collect(game, folder, history, timeout=900)
            elif meta['year'] == 1920:
                collect(game, folder, history, timeout=600)
            else:
                collect(game, folder, history)
        except psutil.NoSuchProcess:
            if game.poll() is None:
                raise
        exit_code = game.wait()
        if exit_code != 0:
            # Preserve the exit code even if the session log cannot be read.
            record_exit(folder, meta, history, exit_code)
        meta['session_active'] = session_evidence(snapshot, game.pid)
        if meta['mods_sha256'] != mod_digest(content):
            (folder / 'mods-changed.txt').write_text('Content changed during measurement.')
            raise RuntimeError('测试期间 Mod 文件有变动')
        if not tuned and (meta['session_active'] or (folder / 'engine.csv').exists()):
            raise RuntimeError('基线组意外启用了补丁，本轮作废')
        if meta['files_verified'] != verify_install(exe, tuned=tuned):
            raise RuntimeError('测试期间安装文件有变动')
        if tuned and not (folder / 'engine.csv').is_file():
            raise RuntimeError('游戏没有生成原生调度记录')
        if meta.get('cuda_capture') and not (folder / 'engine.csv.market').is_file():
            raise RuntimeError('未生成市场样本，请核对 -TaskTiming 构建及输出路径')
        if 'post_study' in meta or 'producer_window' in meta or 'scope_study' in meta:
            meta['study_counters'] = study_evidence(snapshot, game.pid, meta)
        if 'ordered_batch' in meta:
            rows = [s for lines in runtime_records(snapshot, game.pid) if 'reason=session_exit' in lines
                    for s in lines if s.startswith('[ordered] ')]
            if len(rows) != 1 or not rows[0].startswith(f"[ordered] mode={ORDERED[meta['ordered_batch']]} "):
                raise ValueError('Missing or conflicting ordered execution evidence')
            meta['ordered_counters'] = rows[0]
            ordered_evidence(meta, allow_shadow=True)
            meta['ordered_window'] = ordered_window(folder, meta)
        if 'upstream' in meta:
            meta['upstream_metrics'] = upstream_stats.evidence(folder, meta)
        if verify_adapter:
            check = meta['adapter_check']
            check['render_luid'] = vram.render_luid(folder, *live_stats.bounds(folder, meta), check['dxgi'])
            gpu_id = meta.get('upstream_metrics', {}).get('luid')
            if (check['render_luid'] != check['luid'] or
                    (gpu_id and int(gpu_id, 16) and gpu_id != check['luid'])):
                raise ValueError('Rendering and selected CUDA board differ')
        if 'ai_schedule' in meta:
            if action_batch.MODES[meta['ai_schedule']] & action_batch.REGION:
                action_batch.check_scripts(exe, content)
            meta['action_counters'] = action_batch.evidence(
                runtime_records(snapshot, game.pid), meta['ai_schedule'])
        # Only seal a successful run once all post-run checks have passed.
        record_exit(folder, meta, history, exit_code)
    except BaseException as error:
        if game is not None and meta['exit_code'] is None:
            if game.poll() is None:
                try:
                    game.terminate()
                except psutil.NoSuchProcess:
                    pass  # The child exited between poll and terminate.
            record_exit(folder, meta, history, game.wait(), failure=error)
        raise
    finally:
        if game is None or game.poll() is not None:
            (folder / 'shadercache').rename(cache)
    return folder


def run_and_measure(options):
    directory = replay(**vars(options))
    meta = json.loads((directory / 'run.json').read_text())
    if meta.get('custom_save'):
        start = dt.datetime.fromisoformat(meta['start'])
        checkpoint = meta['checkpoint']
        days = meta['days']
    else:
        start, checkpoint, _ = window(meta['year'], meta['month'])
        days = window_days(meta['year'], meta['month'])
    stats = measure(directory, start, days=days)
    if meta.get('value_study'):
        from value_study import inspect
        stats['diagnostic_only'] = inspect(directory)
        if stats['diagnostic_only']['mode'] != VALUE_STUDIES[meta['value_study']]:
            raise ValueError('Value study mode mismatch')
    stats['state_sha256'] = state_digest(directory / 'save games/autosave.v3', checkpoint)
    if meta.get('vram_stats'):
        stats['vram'] = vram.summary(directory, *live_stats.bounds(directory, meta), meta['adapters'])
        (directory/'vram.json').write_text(json.dumps(stats['vram'], indent=2), encoding='utf8')
    if meta.get('live_market'):
        stats['live_market'] = live_stats.inspect(directory, meta)
    (directory / 'results.json').write_text(json.dumps(stats, indent=2))
    print(stats)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('profile', choices=['base', 'tuned'])
    parser.add_argument('--navy-copy', action='store_true')
    study = parser.add_mutually_exclusive_group()
    study.add_argument('--value-study', choices=list(VALUE_STUDIES),
                       help='仅 -TaskTiming -ValueStudy。估价分段、CUDA 旁路、州商品重合、生产耗时、连续列或双项增量核对')
    parser.add_argument('--ai-schedule', choices=action_batch.MODES,
                        help='仅 -AiSchedule 单机实验包，可搭配上游数值实验')
    parser.add_argument('--upstream', choices=upstream_stats.MODES, help='仅 -OrderedBatch，选择上游实验后端')
    parser.add_argument('--upstream-copy', action='store_true', help='合批时强制用普通显存传输')
    parser.add_argument('--upstream-mask', type=int, default=63,
                        help='市场 1、海军 2、人口统计 4、世界市场 8、增长 16、消费修正 32')
    parser.add_argument('--ordered-pipeline', choices=PIPELINES, default='plain',
                        help='基础量常驻、混合估价、轻量预测、固定大小或自适应 CPU/GPU 分流')
    parser.add_argument('--ordered-depth', type=int, choices=DEPTHS, default=0,
                        help='跨候选预取窗口，0 沿用仅按州预取的版本')
    parser.add_argument('--ordered-streams', type=int, choices=STREAMS, default=3,
                        help='投资估价和市场差额批处理的并发 CUDA 流数')
    study.add_argument('--ordered-batch', choices=ORDERED,
                       help='仅 -OrderedBatch。价格和市场差额批处理，verify 模式仅校验')
    study.add_argument('--scope-study', type=int, choices=range(5),
                       help='仅 -ScopeStudy。0 对照，1 修正值，2 AI，3 合开，4 只做诊断')
    study.add_argument('--post-study', type=int, choices=range(4),
                       help='仅 -PostStudy。0 对照，1 AI 空桶，2 修正值分块，3 同时开启')
    study.add_argument('--producer-window', choices=['clock','values'],
                       help='仅 -ProducerWindow。记录投资评分的订单写入与读取，禁止作为测速依据')
    parser.add_argument('--live-market', choices=live_stats.MODES, help='单机市场实验，需 -LiveMarket 构建')
    parser.add_argument('--market-device', type=int, choices=range(10), default=0,
                        help='上游或市场实验的 CUDA 设备序号，单卡为 0')
    parser.add_argument('--pop-jobs', type=int, choices=range(8), default=0,
                        help='仅 full-gpu/full-verify，按位相加。1 职业资格，2 迁移份额，4 政治运动支持度')
    parser.add_argument('--vram-stats', action='store_true', help='记录本进程各适配器的独立与共享显存')
    parser.add_argument('--verify-adapter', action='store_true',
                        help='DX11 自选档，按 PCI 地址预检选定设备，复核进程 3D 引擎和 CUDA LUID')
    parser.add_argument('--render-on-cuda', action='store_true',
                        help='仅 OrderedBatch 隔离测试。DX11 选择与 --market-device 相同的适配器并核验')
    parser.add_argument('--min-free-vram-mib', type=int, default=6144,
                        help='启动前最少空闲 MiB，默认 6144。核验适配器时只检查所选卡，否则检查所有 NVIDIA 卡')
    parser.add_argument('--cuda-capture', action='store_true', help='仅诊断版单机，记录市场数值供 CUDA 离线核对')
    parser.add_argument('--game-dir', type=Path, help='游戏根目录、binaries 目录或 victoria3.exe')
    parser.add_argument('--visible', action='store_true', help='显示自动基准游戏窗口，两组须使用相同选项')
    parser.add_argument('--user-dir', type=Path, help='提供设置与 Mod 列表的只读来源，默认使用文档中的 Victoria 3')
    fixture = parser.add_mutually_exclusive_group()
    fixture.add_argument('--save', type=Path, help='自选 .v3 存档，只操作隔离副本')
    fixture.add_argument('--year', type=int, choices=[1878, 1894, 1908, 1914, 1920], help='选择起始年份')
    fixture.add_argument('--late', action='store_true', help='使用 1914 年存档和固定海军 Mod 副本')
    fixture.add_argument('--war', type=int, choices=WAR_HASH, help='使用 1902 年指定月份的战争存档')
    options = parser.parse_args()
    try:
        run_and_measure(options)
    except (OSError, ValueError, RuntimeError, psutil.Error) as exc:
        parser.exit(1, f'基准测试中止，未计入结果。{exc}\n')
