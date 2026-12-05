"""Steam Machine / Linux system stats for the ESP SYSTEM panel.

Standard library only; reads /proc and /sys. hwmon devices are found by name
because their hwmonN numbers can change between boots. Every sensor is
optional: a missing one is reported as None and drawn as "--" on the ESP.
"""
import collections
import glob
import os
import threading
import time

HISTORY = 40      # samples kept for the sparklines (40 x 1.5 s = 60 s)
INTERVAL = 1.5


def _read(path, scale=1, cast=int):
    try:
        with open(path) as f:
            value = cast(f.read().strip())
    except (OSError, ValueError):
        return None
    return value if cast is str else value / scale


def _hwmon(name):
    for path in glob.glob('/sys/class/hwmon/hwmon*'):
        if (_read(path + '/name', cast=str) or '') == name:
            return path
    return None


def _labelled(hwmon, kind, label):
    if not hwmon:
        return None
    for path in glob.glob(f'{hwmon}/{kind}*_label'):
        if _read(path, cast=str) == label:
            return path[:-len('_label')] + '_input'
    return None


def _cpu_times():
    try:
        with open('/proc/stat') as f:
            values = [int(v) for v in f.readline().split()[1:]]
    except (OSError, ValueError):
        return None
    idle = values[3] + (values[4] if len(values) > 4 else 0)
    return sum(values), idle


def _memory_mb():
    info = {}
    try:
        with open('/proc/meminfo') as f:
            for line in f:
                key, value = line.split(':', 1)
                info[key] = int(value.split()[0])
    except (OSError, ValueError):
        return None, None
    if 'MemTotal' not in info or 'MemAvailable' not in info:
        return None, None
    return (info['MemTotal'] - info['MemAvailable']) // 1024, info['MemTotal'] // 1024


def _default_interface():
    try:
        with open('/proc/net/route') as f:
            for line in f.readlines()[1:]:
                fields = line.split()
                if fields[1] == '00000000':
                    return fields[0]
    except (OSError, IndexError):
        pass
    return None


class SystemMonitor:
    def __init__(self):
        self.lock = threading.Lock()
        self.cpu_hist = collections.deque([0] * HISTORY, maxlen=HISTORY)
        self.gpu_hist = collections.deque([0] * HISTORY, maxlen=HISTORY)
        self.data = {'updated': 0}
        cpu = _hwmon('k10temp')
        gpu = _hwmon('amdgpu')
        self.cpu_temp = _labelled(cpu, 'temp', 'Tctl')
        self.gpu_temp = _labelled(gpu, 'temp', 'junction') or _labelled(gpu, 'temp', 'edge')
        self.gpu_clock = _labelled(gpu, 'freq', 'sclk')
        self.gpu_busy = gpu + '/device/gpu_busy_percent' if gpu else None
        self.gpu_power = gpu + '/power1_average' if gpu else None
        # Steam Machine/Deck EC fan; fall back to any hwmon fan with a reading.
        self.fan = _labelled(_hwmon('steamdeck_hwmon'), 'fan', 'System Fan')
        if not self.fan:
            self.fan = next((p for p in sorted(glob.glob('/sys/class/hwmon/hwmon*/fan1_input')) if _read(p)), None)
        self.last_cpu = _cpu_times()
        self.last_net = None

    def sample(self):
        now = time.monotonic()
        cpu = None
        times = _cpu_times()
        if times and self.last_cpu and times[0] > self.last_cpu[0]:
            total = times[0] - self.last_cpu[0]
            cpu = round(100 * (1 - (times[1] - self.last_cpu[1]) / total))
        self.last_cpu = times
        gpu = _read(self.gpu_busy) if self.gpu_busy else None
        iface = _default_interface()
        down = up = None
        if iface:
            rx = _read(f'/sys/class/net/{iface}/statistics/rx_bytes')
            tx = _read(f'/sys/class/net/{iface}/statistics/tx_bytes')
            if rx is not None and tx is not None:
                if self.last_net and self.last_net[0] == iface and now > self.last_net[1]:
                    dt = now - self.last_net[1]
                    down = max(0, round((rx - self.last_net[2]) / dt / 1024))
                    up = max(0, round((tx - self.last_net[3]) / dt / 1024))
                self.last_net = (iface, now, rx, tx)
        ram_used, ram_total = _memory_mb()

        def rounded(value):
            return None if value is None else round(value)

        stats = {
            'cpu': cpu,
            'cpu_temp': rounded(_read(self.cpu_temp, 1000)) if self.cpu_temp else None,
            'gpu': rounded(gpu),
            'gpu_temp': rounded(_read(self.gpu_temp, 1000)) if self.gpu_temp else None,
            'gpu_mhz': rounded(_read(self.gpu_clock, 1e6)) if self.gpu_clock else None,
            'power': rounded(_read(self.gpu_power, 1e6)) if self.gpu_power else None,
            'fan': rounded(_read(self.fan)) if self.fan else None,
            'ram_used': ram_used, 'ram_total': ram_total,
            'net_down': down, 'net_up': up,
        }
        with self.lock:
            self.cpu_hist.append(cpu or 0)
            self.gpu_hist.append(rounded(gpu) or 0)
            stats['cpu_hist'] = list(self.cpu_hist)
            stats['gpu_hist'] = list(self.gpu_hist)
            stats['updated'] = time.time()
            stats['sample'] = self.data.get('sample', 0) + 1
            self.data = stats

    def snapshot(self):
        with self.lock:
            result = dict(self.data)
        result['valid'] = 0 <= time.time() - result['updated'] < 6
        return result

    def run(self):
        while True:
            try:
                self.sample()
            except Exception:  # never let a sensor quirk kill the bridge
                pass
            time.sleep(INTERVAL)

    def start(self):
        threading.Thread(target=self.run, daemon=True).start()
        return self
