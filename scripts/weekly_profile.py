"""Summarize measured tick task rows; never use a diagnostic run as a speed comparison."""
import argparse
import csv
from collections import defaultdict
from datetime import datetime
import json
from pathlib import Path
import re

from benchmark import measure
from compare_patches import window_times
from mp_compare import game_hour
from v3 import TASK_MODE, EXE_HASH, digest

INDEX = Path(__file__).resolve().parents[1] / 'docs' / 'TICK_TASK_INDEX.csv'
PROFILE = TASK_MODE | (1 << 46)
EMPLOYMENT_PROFILE = PROFILE | (1 << 62)
WALL = 'engine.csv.timings.wall_profile'


def require(test, reason):
    if not test:
        raise ValueError(reason)


def fields(line):
    return dict(re.findall(r'(\w+)=([0-9.,]+)', line))


def section(text, name):
    rows = text.split(f'[{name}]\n', 1)[1].split('\n\n', 1)[0].splitlines()
    return list(csv.DictReader(rows))


def classify(date):
    if game_hour(date) % 168 == 48:
        return 'week'
    return 'other' if date.hour else 'daily'


def read_events(folder, dates, first, tasks):
    text = (folder / WALL).read_text(encoding='utf8')
    hdr = fields(text.splitlines()[0])
    end = first + len(dates)
    require(hdr['win'] == f'{first},{end}' and hdr['task_ovf'] == '0', 'Window mismatch or task overflow')
    window = fields(next(line for line in text.splitlines() if '[window] ticks=' in line))
    require(int(window['ticks']) == len(dates), 'Incomplete wall window')
    stages = {s['stage']: s for s in section(text, 'window.stages')}
    totals = section(text, 'window.tasks')
    summary = {int(s['task_key'], 16): s for s in totals}
    require(len(summary) == len(totals) and summary.keys() <= tasks.keys(), 'Unknown or duplicate task key')
    with (folder / (WALL + '.rows')).open(encoding='utf8') as f:
        info = fields(next(f))
        rows = list(csv.DictReader(f))
    require(int(info['rows']) == len(rows) <= int(info['capacity']), 'Lost task rows')
    require(info['qpf'] == hdr['qpf'] and int(info['qpf']) > 0, 'QPC frequency mismatch')
    scale = 1000 / int(info['qpf'])
    ticks = {}
    groups = defaultdict(list)
    for row in rows:
        tick = int(row['tick'])
        key = int(row['key'], 16)
        stats = tuple(int(row[k]) for k in ('start', 'total', 'yield', 'parallel', 'wait'))
        require(first <= tick < end and row['nested'] == '0' and min(stats) >= 0,
                'Nested task, negative timer or event outside the window')
        if not key:
            require(tick not in ticks, 'Duplicate tick')
            ticks[tick] = stats[:2]
        else:
            require(key in summary, 'Unknown task in detail')
            groups[key].append((tick, *stats))
    require(len(ticks) == len(dates) and groups.keys() == summary.keys(), 'Missing task or tick')
    require(len(rows)-len(ticks) == int(stages['task_sum_1480100']['calls']), 'Task count mismatch')
    spans = defaultdict(list)
    for key, items in groups.items():
        s = summary[key]
        require(len(items) == int(s['calls']), 'Inconsistent task count')
        for col, name in enumerate(('total_ms','yield_ms','parallel_ms','dtor_wait_ms'), 2):
            ms = sum(item[col] for item in items) * scale
            require(abs(ms-float(s[name])) <= 0.000501, f'Inconsistent {name}')
        for tick, start, duration, *_ in items:
            spans[tick].append((start, start+duration))
    previous = 0
    for tick in range(first, end):
        start, duration = ticks[tick]
        require(start >= previous and spans[tick], 'Invalid tick order or empty tick')
        prev = start
        for a, b in sorted(spans[tick]):
            require(prev <= a <= b <= start+duration, 'Overlapping tasks or wrong tick')
            prev = b
        previous = start + duration
    for name, count in [('task_sum_1480100',sum(b-a for seq in spans.values() for a,b in seq)),
                        ('exec_total_0cb3dd0',sum(t[1] for t in ticks.values()))]:
        require(abs(count*scale-float(stages[name]['total_ms'])) <= 0.000501, 'Stage total mismatch')
    return groups, ticks, stages, scale, float(window['wall_span_ms'])


def load(folder):
    meta = json.loads((folder/'run.json').read_text(encoding='utf8'))
    mode = meta['task_mode']
    require(meta['exit_code'] == 0 and meta['session_active'] and meta['custom_save'] and
            meta['exe_sha256'] == EXE_HASH and mode in (PROFILE, EMPLOYMENT_PROFILE) and meta['days'] == 120 and
            not (folder/'mods-changed.txt').exists(), 'Invalid diagnostic run')
    require(digest(folder/'save games/input.v3') == meta['save_sha256'], 'Save changed')
    with (folder/'engine.csv').open() as f:
        engine = list(csv.reader(f))
    require(engine and all(len(r) == 75 and int(r[0]) == meta['pid'] and int(r[8]) == mode for r in engine),
            'Engine mode or PID mismatch')
    start = datetime.fromisoformat(meta['start'])
    stats = measure(folder, start, meta['days'])
    timing = window_times(folder, {**meta, **stats})
    require(not timing['intervals']['coalesced'], 'Coalesced ticks')
    events = [(datetime(*map(int, s.split()[-1].split('.'))), float(s.split(',')[0]))
              for s in (folder/'ticks.csv').read_text(encoding='utf8').splitlines() if 'Processing Tick:' in s]
    first = next(i for i, (d, _) in enumerate(events) if d == start)
    dates = {i: d for i, (d, _) in enumerate(events) if first <= i < first+480}
    with INDEX.open(encoding='utf-8-sig') as f:
        index = list(csv.DictReader(f))
    tasks = {int(row['注册对象RVA'],16): row for row in index}
    require(len(tasks) == len(index) == 272, 'Incomplete task registry')
    groups, ticks, stages, scale, wall = read_events(folder, dates, first, tasks)
    require(abs(wall - timing['elapsed_ns']/1e6) < 1000, 'Clock alignment differs by a second or more')
    week = {i for i, d in dates.items() if classify(d)=='week'}
    for k, row in tasks.items():
        if row['注册名'] in ('UpdateStatePopNeedCache','UpdateEmployment','UpdateWorldMarket'):
            require(sorted(item[0] for item in groups.get(k, [])) == sorted(week),
                    'Weekly calls and tick dates disagree')
    return meta, tasks, groups, ticks, stages, scale, wall, dates, events


def summarize(folder):
    meta, tasks, groups, ticks, stages, scale, wall, dates, events = load(folder)
    year = meta['year']
    lines, detail = [], []
    for key, row in tasks.items():
        items = groups.get(key, [])
        calls = len(items)
        entry = dict(year=year, task=row['注册名'], order=int(row['普通调度推算序位（0起）']),
                     period=row['普通周期'], rva=hex(key), calls=calls)
        if calls:
            totals = [sum(r[i] for r in items) * scale for i in range(2, 6)]
            total, yielded, parallel, wait = totals
            entry.update(total_ms=total, wall_pct=100*total/wall, active_ms=max(0, total-yielded-parallel),
                         parallel_ms=parallel, yield_ms=yielded, dtor_wait_ms=wait,
                         max_ms=max(r[2] for r in items)*scale)
            for group in ('week', 'daily', 'other'):
                matched = [r for r in items if classify(dates[r[0]]) == group]
                entry[group+'_calls'] = len(matched)
                entry[group+'_ms'] = sum(r[2] for r in matched)*scale
            entry['week_mean_ms'] = entry['week_ms']/sum(classify(d)=='week' for d in dates.values())
        lines.append(entry)
    by_tick = defaultdict(list)
    for key, items in groups.items():
        for tick, _, length, *_ in items:
            by_tick[tick].append((length, tasks[key]['注册名']))
    for i, d in dates.items():
        seq = by_tick[i]
        task = sum(t[0] for t in seq)
        biggest, name = max(seq)
        detail.append(dict(year=year, tick=i, date=d.isoformat(), phase=classify(d),
                           month_start=int(d.day == 1 and not d.hour), calls=len(seq),
                           log_ms=1000*(events[i+1][1]-events[i][1]), exec_ms=ticks[i][1]*scale,
                           task_ms=task*scale, largest=name, largest_ms=biggest*scale))
    stages = [dict(year=year, **r) for r in stages.values() if int(r['calls'])]
    return sorted(lines, key=lambda r:-r.get('total_ms',0)), detail, stages


def write_csv(path, rows):
    with path.open('w', encoding='utf-8-sig', newline='') as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0]))
        writer.writeheader()
        for row in rows:
            writer.writerow({k:round(v, 5) if isinstance(v, float) else v for k,v in row.items()})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folders', nargs='+', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    result = [summarize(folder) for folder in args.folders]
    years = [rows[0]['year'] for rows, _, _ in result]
    require(len(set(years)) == len(years), 'Use separate reports for repeat trials')
    args.output.mkdir(parents=True, exist_ok=True)
    for name, tables in zip(['tasks', 'ticks', 'stages'], zip(*result)):
        write_csv(args.output / (name+'.csv'), [row for table in tables for row in table])


if __name__ == '__main__':
    main()
