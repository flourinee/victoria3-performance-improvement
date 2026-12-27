"""Windows per-process, per-adapter VRAM sampling for isolated benchmarks."""
import csv
import ctypes as ct
import re
import statistics
import subprocess
import shutil
import threading
import time

INSTANCE = re.compile(r'pid_(\d+)_luid_0x([\da-f]+)_0x([\da-f]+)_phys_(\d+)(?:#\d+)?$', re.I)
DWORD = ct.c_uint32
HANDLE = ct.c_void_p
MORE_DATA = 0x800007D2
FMT_LARGE = 0x00000400


class Value(ct.Structure):
    _fields_ = [('status', DWORD), ('value', ct.c_int64)]


class Item(ct.Structure):
    _fields_ = [('name', ct.c_wchar_p), ('counter', Value)]


def preflight(minimum_mib):
    """Check every board before creating a game process, including CPU control runs.

    CUDA and the renderer can pick different adapters. The DX11 choice is
    not known at preflight. This is a headroom check, not a reservation.
    """
    if type(minimum_mib) is not int or minimum_mib <= 0:
        raise ValueError('Set a positive minimum free GPU memory in MiB')
    smi = shutil.which('nvidia-smi.exe')
    if not smi:
        raise RuntimeError('Cannot verify available memory for this NVIDIA experiment')
    try:
        report = subprocess.check_output(
            [smi, '--query-gpu=memory.free', '--format=csv,noheader,nounits'],
            text=True, timeout=10, stderr=subprocess.DEVNULL)
        free = [int(line.strip()) for line in report.splitlines() if line.strip()]
    except (subprocess.SubprocessError, OSError, ValueError) as exc:
        raise RuntimeError('Cannot verify NVIDIA memory headroom') from exc
    if not free or min(free) < minimum_mib:
        raise RuntimeError(f'Insufficient free VRAM in MiB: {free}, minimum {minimum_mib}')
    return free


def adapters():
    """Resolve WDDM LUIDs once, before starting the child. No CUDA context."""
    try:
        dll = ct.WinDLL('nvcuda.dll', winmode=0x800)
    except OSError:
        return {}  # A CPU-only run can still report DXGI adapter LUIDs.
    size = ct.c_int()
    if dll.cuInit(0) or dll.cuDeviceGetCount(ct.byref(size)):
        return {}
    result = {}
    for i in range(size.value):
        device = ct.c_int()
        luid = ct.c_uint64()
        mask = DWORD()
        if not (dll.cuDeviceGet(ct.byref(device), i) or
                dll.cuDeviceGetLuid(ct.byref(luid), ct.byref(mask), device)):
            result[f'{luid.value:016x}'] = i
    return result


class Query:
    def __init__(self):
        self.dll = ct.WinDLL('pdh.dll', winmode=0x800)
        self.handle = HANDLE()
        self.counters = []
        if self.dll.PdhOpenQueryW(None, 0, ct.byref(self.handle)):
            raise OSError('PdhOpenQueryW failed')
        try:
            for label in ('Dedicated Usage', 'Shared Usage'):
                h = HANDLE()
                path = '\\GPU Process Memory(*)\\' + label
                if self.dll.PdhAddEnglishCounterW(self.handle, path, 0, ct.byref(h)):
                    raise OSError(f'Unavailable counter {label}')
                self.counters.append(h)
        except Exception:
            self.close()
            raise

    def close(self):
        if self.handle:
            self.dll.PdhCloseQuery(self.handle)
            self.handle = HANDLE()

    def _read(self, h, pid):
        get = self.dll.PdhGetFormattedCounterArrayW
        size, count = DWORD(), DWORD()
        buf = None
        for _ in range(4):
            rc = get(h, FMT_LARGE, ct.byref(size), ct.byref(count), buf) & 0xffffffff
            if rc == MORE_DATA:
                if not 0 < size.value <= 32*1024*1024:
                    raise OSError('Invalid PDH buffer size')
                buf = ct.create_string_buffer(size.value)
                continue
            if rc or not buf or count.value*ct.sizeof(Item) > len(buf):
                raise OSError(f'PDH read failed {rc:#x}')
            records = ct.cast(buf, ct.POINTER(Item))
            for i in range(count.value):
                row = records[i]
                m = INSTANCE.fullmatch(row.name or '')
                if (m and int(m[1]) == pid and row.counter.status in (0, 1)
                        and row.counter.value >= 0):
                    yield f'{int(m[2],16):08x}{int(m[3],16):08x}', int(m[4]), row.counter.value
            return
        raise OSError('PDH membership changed repeatedly')

    def sample(self, pid):
        if self.dll.PdhCollectQueryData(self.handle):
            raise OSError('PdhCollectQueryData failed')
        result = {}
        for col, h in enumerate(self.counters):
            for luid, node, value in self._read(h, pid):
                row = result.setdefault((luid, node), [None, None])
                row[col] = value if row[col] is None else row[col]+value
        return result


class Monitor:
    """Run outside the game's log polling loop. Record missing readings as gaps."""
    def __init__(self, folder, pid, start):
        self.path = folder/'vram.csv'
        self.pid = pid
        self.start = start
        self.stop = threading.Event()
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.error = None

    def _run(self):
        try:
            query = Query()
            try:
                with self.path.open('x', newline='', encoding='ascii') as f:
                    writer = csv.writer(f)
                    writer.writerow(['seconds', 'luid', 'node', 'dedicated', 'shared'])
                    while not self.stop.is_set():
                        values = query.sample(self.pid)
                        stamp = round(time.perf_counter()-self.start, 6)
                        for (luid, node), row in values.items():
                            writer.writerow([stamp, luid, node, *row])
                        self.stop.wait(.25)
            finally:
                query.close()
        except Exception as exc:
            self.error = str(exc)

    def __enter__(self):
        self.thread.start()
        return self

    def __exit__(self, *_):
        self.stop.set()
        self.thread.join()
        if self.error:
            self.path.with_suffix('.error').write_text(self.error, encoding='utf8')


def summary(folder, start, end, mapping):
    if (folder/'vram.error').exists():
        raise ValueError('VRAM sampler failed')
    samples = {}
    with (folder/'vram.csv').open(encoding='ascii') as f:
        for row in csv.DictReader(f):
            if not row['dedicated'] or not row['shared']:
                continue
            t = float(row['seconds'])
            key = (row['luid'], row['node'])
            samples.setdefault(key, []).append((t, int(row['dedicated']), int(row['shared'])))
    report = []
    for (luid, node), records in samples.items():
        timed = [r for r in records if start <= r[0] <= end]
        loading = [r[1] for r in records if r[0] < start]
        if not timed:
            continue
        ts = [start] + [t for t, _, _ in timed] + [end]
        gap = max(b-a for a,b in zip(ts, ts[1:]))
        report.append(dict(adapter=mapping.get(luid), luid=luid, node=int(node),
                           samples=len(timed), max_gap_s=round(gap, 3),
                           complete=gap <= 1 and len(timed) >= 2,
                           preload_peak=max(loading, default=None),
                           dedicated_median=statistics.median(r[1] for r in timed),
                           dedicated_peak=max(r[1] for r in timed),
                           shared_peak=max(r[2] for r in timed),
                           whole_peak=max(r[1] for r in records)))
    if not report:
        raise ValueError('No process GPU memory samples for this window')
    return report
