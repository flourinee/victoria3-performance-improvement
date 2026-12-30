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
ENGINE = re.compile(r'pid_(\d+)_luid_0x([\da-f]+)_0x([\da-f]+)_phys_(\d+)_eng_\d+_engtype_3D(?:#\d+)?$', re.I)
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


def dxgi_names():
    """IDXGIFactory::EnumAdapters and IDXGIAdapter::GetDesc (Windows SDK dxgi.h)."""
    from uuid import UUID

    class Desc(ct.Structure):
        _fields_ = [('name', ct.c_wchar * 128), ('ids', DWORD * 4),
                    ('memory', ct.c_size_t * 3), ('luid', ct.c_uint64)]

    def method(obj, index, *args):
        table = ct.cast(obj, ct.POINTER(ct.POINTER(HANDLE)))[0]
        return ct.WINFUNCTYPE(DWORD, HANDLE, *args)(table[index])

    dll = ct.WinDLL('dxgi.dll', winmode=0x800)
    iid = UUID('7b7166ec-21c7-44ae-b21a-c9ae321ae369').bytes_le
    factory = HANDLE()
    if dll.CreateDXGIFactory(iid, ct.byref(factory)):
        raise OSError('CreateDXGIFactory failed')
    names = {}
    try:
        enum = method(factory, 7, DWORD, ct.POINTER(HANDLE))
        for i in range(64):
            adapter = HANDLE()
            code = enum(factory, i, ct.byref(adapter))
            if code == 0x887A0002:
                return names
            if code:
                raise OSError('DXGI enumeration failed')
            try:
                desc = Desc()
                if method(adapter, 8, ct.POINTER(Desc))(adapter, ct.byref(desc)):
                    raise OSError('DXGI adapter description failed')
                names[f'{desc.luid:016x}'] = desc.name
            finally:
                method(adapter, 2)(adapter)
    finally:
        method(factory, 2)(factory)
    raise ValueError('Too many adapters')


def selected_board(ordinal, minimum_mib):
    """Match CUDA and SMI by PCI address. SMI indices can have another order."""
    if type(ordinal) is not int or ordinal < 0 or type(minimum_mib) is not int or minimum_mib <= 0:
        raise ValueError('Invalid CUDA ordinal or memory floor')
    dll = ct.WinDLL('nvcuda.dll', winmode=0x800)
    device, bus = ct.c_int(), ct.create_string_buffer(32)
    if (dll.cuInit(0) or dll.cuDeviceGet(ct.byref(device), ordinal)
            or dll.cuDeviceGetPCIBusId(bus, len(bus), device)):
        raise ValueError('Cannot identify CUDA PCI bus')
    mapping = adapters()
    ids = [k for k, v in mapping.items() if v == ordinal]
    if len(ids) != 1:
        raise ValueError('Missing WDDM adapter identity')
    smi = shutil.which('nvidia-smi.exe')
    if not smi:
        raise RuntimeError('Missing NVIDIA memory telemetry')
    raw = subprocess.check_output(
        [smi, '--query-gpu=pci.bus_id,name,memory.total,memory.free,driver_model.current,driver_version',
         '--format=csv,noheader,nounits'], text=True, timeout=10, stderr=subprocess.DEVNULL)
    rows = []
    for pci, name, capacity, free, model, driver in csv.reader(raw.splitlines(), skipinitialspace=True):
        rows.append(dict(pci=pci.lower().zfill(16), name=name, total=int(capacity), free=int(free),
                         wddm=model == 'WDDM', driver=driver))
    chosen = [b for b in rows if b['pci'] == bus.value.decode().lower().zfill(16)]
    if len(chosen) != 1 or not chosen[0]['wddm'] or chosen[0]['free'] < minimum_mib:
        raise ValueError('Selected WDDM board unavailable or below the fixed headroom floor')
    return dict(ordinal=ordinal, luid=ids[0], board=chosen[0], floor=minimum_mib,
                inventory=rows, dxgi=dxgi_names())


class Query:
    def __init__(self, engines=False):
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
            if engines:
                h = HANDLE()
                if self.dll.PdhAddEnglishCounterW(self.handle, r'\GPU Engine(*)\Running Time', 0, ct.byref(h)):
                    raise OSError('Unavailable 3D engine counter')
                self.counters.append(h)
        except Exception:
            self.close()
            raise

    def close(self):
        if self.handle:
            self.dll.PdhCloseQuery(self.handle)
            self.handle = HANDLE()

    def _read(self, h, pid, pattern=INSTANCE):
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
                m = pattern.fullmatch(row.name or '')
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
            for luid, node, value in self._read(h, pid, ENGINE if col == 2 else INSTANCE):
                row = result.setdefault((luid, node), [None] * len(self.counters))
                row[col] = value if row[col] is None else row[col]+value
        return result


class Monitor:
    """Run outside the game's log polling loop. Record missing readings as gaps."""
    def __init__(self, folder, pid, start, engines=False):
        self.engines = engines
        self.path = folder/'vram.csv'
        self.pid = pid
        self.start = start
        self.stop = threading.Event()
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.error = None

    def _run(self):
        try:
            query = Query(self.engines)
            try:
                with self.path.open('x', newline='', encoding='ascii') as f:
                    writer = csv.writer(f)
                    writer.writerow(['seconds', 'luid', 'node', 'dedicated', 'shared'] +
                                    (['running_3d'] if self.engines else []))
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


def render_luid(folder, start, end, dxgi):
    """Require one active 3D engine matching the selected DX11 adapter name."""
    # Large games rotate the startup adapter line into debug.N.log.
    # Check *all* parts for conflicts, retaining the active log requirement.
    root = folder / 'logs'
    parts = [root / 'debug.log'] + sorted(
        p for p in root.glob('debug.*.log') if re.fullmatch(r'debug\.[0-9]+\.log', p.name))
    debug = '\n'.join(p.read_text(encoding='utf8', errors='replace') for p in parts)
    names = set(re.findall(r'gfx_dx11_master_context\.cpp:\d+\]: Selected adapter: (.+?) \([\d.]+ MB\)', debug))
    if len(names) != 1:
        raise ValueError('Missing or conflicting DX11 selection')
    samples = {}
    with (folder/'vram.csv').open(encoding='ascii') as f:
        for r in csv.DictReader(f):
            if start <= float(r['seconds']) <= end and r.get('running_3d'):
                samples.setdefault((r['luid'], r['node']), []).append(int(r['running_3d']))
    active = {key[0] for key, rows in samples.items()
              if dxgi.get(key[0]) in names and any(y > x for x, y in zip(rows, rows[1:]))}
    if len(active) != 1:
        raise ValueError('Missing or ambiguous process 3D adapter evidence')
    return active.pop()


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
