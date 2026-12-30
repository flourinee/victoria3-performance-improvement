"""Optional system-load trace. Sample only aggregate CPU counters, never process names."""
import ctypes
import csv
import threading
import time


class Trace:
    def __init__(self):
        self.api = ctypes.WinDLL('kernel32', use_last_error=True).GetSystemTimes
        self.rows = []
        self.stop = threading.Event()
        self.thread = threading.Thread(target=self.sample, daemon=True)

    def read(self):
        idle, kern, user = (ctypes.c_uint64() for _ in range(3))
        if not self.api(ctypes.byref(idle),ctypes.byref(kern),ctypes.byref(user)):
            raise ctypes.WinError(ctypes.get_last_error())
        return time.time(), (kern.value+user.value)/1e7, idle.value/1e7

    def begin(self):
        start = time.monotonic()
        while True:
            _, a, ai = self.read()
            time.sleep(3)
            _, b, bi = self.read()
            self.before = 100*(1-(bi-ai)/(b-a))
            if self.before <= 20 or time.monotonic()-start >= 90:
                break
        self.thread.start()

    def sample(self):
        while not self.stop.is_set():
            self.rows.append(self.read())
            self.stop.wait(.25)

    def finish(self):
        self.stop.set()
        self.thread.join()

    def save(self, folder, start, end):
        with (folder/'system-load.csv').open('x',newline='') as f:
            csv.writer(f).writerows(self.rows)
        return measure(folder,start,end,self.before)


def measure(folder,start,end,before):
    with (folder/'system-load.csv').open() as f:
        rows=[tuple(map(float,r)) for r in csv.reader(f)]
    with (folder/'data.csv').open() as f:
        game=[(float(r[1]),float(r[6])) for r in csv.reader(f)
              if start<=float(r[0])<=end]
    if len(game)<3:
        raise ValueError('Insufficient game CPU observations')

    def interpolate(t):
        for (a,at,ai),(b,bt,bi) in zip(rows,rows[1:]):
            if a<=t<=b and 0<b-a<=1:
                f=(t-a)/(b-a)
                return at+(bt-at)*f,ai+(bi-ai)*f
        raise ValueError('Missing system counter coverage')

    def busy(i,j):
        a,ai=interpolate(game[i][0])
        b,bi=interpolate(game[j][0])
        if b<=a:
            raise ValueError('Invalid system CPU sample')
        system=(b-a)-(bi-ai)
        return 100*system/(b-a),100*(system-(game[j][1]-game[i][1]))/(b-a)
    total,other=busy(0,-1)
    intervals=[busy(i,i+5)[1] for i in range(len(game)-5)]
    return dict(before=round(before,2),system=round(total,2),outside=round(other,2),
                peak_outside=round(max(intervals),2),sample_s=round(game[-1][0]-game[0][0],2))
