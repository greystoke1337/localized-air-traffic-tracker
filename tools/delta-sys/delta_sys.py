"""Delta SYS companion: sends PC stats to Delta over USB serial, one JSON line per second.

Run with pythonw.exe to stay hidden. While ~/.delta-sys-pause exists the serial port is
released, so build.sh can flash or monitor Delta. Delta's own serial output is kept in
%LOCALAPPDATA%\\delta-sys\\delta-serial.log.
"""
import argparse
import json
import logging
import logging.handlers
import os
import subprocess
import sys
import time
import urllib.request
from pathlib import Path

import psutil
import serial
from serial.tools import list_ports

try:
    import pynvml
except ImportError:
    pynvml = None

ESPRESSIF_VID = 0x303A
PAUSE_FILE = Path.home() / ".delta-sys-pause"
DATA_DIR = Path(os.environ.get("LOCALAPPDATA", Path.home())) / "delta-sys"
LHM_URL = "http://127.0.0.1:8085/data.json"
CPU_TEMP_NAMES = ("Core (Tctl/Tdie)", "CPU Package", "Tctl/Tdie", "Tdie", "Tctl", "Package")
MAX_FANS = 4

log = logging.getLogger("delta-sys")


def setup_logging():
    DATA_DIR.mkdir(parents=True, exist_ok=True)
    handler = logging.handlers.RotatingFileHandler(DATA_DIR / "delta-sys.log", maxBytes=1_000_000, backupCount=1)
    handler.setFormatter(logging.Formatter("%(asctime)s %(levelname)s %(message)s"))
    log.addHandler(handler)
    if sys.stdout and sys.stdout.isatty():
        log.addHandler(logging.StreamHandler())
    log.setLevel(logging.INFO)
    serial_log = logging.getLogger("delta-serial")
    sh = logging.handlers.RotatingFileHandler(DATA_DIR / "delta-serial.log", maxBytes=2_000_000, backupCount=1,
                                              encoding="utf-8")
    sh.setFormatter(logging.Formatter("%(asctime)s %(message)s"))
    serial_log.addHandler(sh)
    serial_log.setLevel(logging.INFO)
    serial_log.propagate = False
    return serial_log


def single_instance():
    import msvcrt
    lock = open(DATA_DIR / "delta-sys.lock", "w")
    try:
        msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
    except OSError:
        log.info("another delta-sys is already running, exiting")
        sys.exit(0)
    return lock


class Gpu:
    def __init__(self):
        self.handle = None
        if pynvml:
            try:
                pynvml.nvmlInit()
                self.handle = pynvml.nvmlDeviceGetHandleByIndex(0)
                log.info("GPU via NVML: %s", pynvml.nvmlDeviceGetName(self.handle))
            except Exception as e:
                log.warning("NVML unavailable (%s), using nvidia-smi", e)

    def read(self):
        if self.handle:
            try:
                util = pynvml.nvmlDeviceGetUtilizationRates(self.handle).gpu
                temp = pynvml.nvmlDeviceGetTemperature(self.handle, pynvml.NVML_TEMPERATURE_GPU)
                mem = pynvml.nvmlDeviceGetMemoryInfo(self.handle)
                try:
                    watts = pynvml.nvmlDeviceGetPowerUsage(self.handle) / 1000
                except Exception:
                    watts = None
                return util, temp, mem.used / 2**30, mem.total / 2**30, watts
            except Exception as e:
                log.warning("NVML read failed: %s", e)
        try:
            out = subprocess.run(
                ["nvidia-smi", "--query-gpu=utilization.gpu,temperature.gpu,memory.used,memory.total,power.draw",
                 "--format=csv,noheader,nounits"],
                capture_output=True, text=True, timeout=3,
                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)).stdout
            vals = [v.strip() for v in out.splitlines()[0].split(",")]
            num = lambda v: float(v) if v.replace(".", "", 1).isdigit() else None
            util, temp, used, total, watts = (num(v) for v in vals[:5])
            return util, temp, used / 1024 if used else None, total / 1024 if total else None, watts
        except Exception:
            return None, None, None, None, None


class LibreHardwareMonitor:
    """CPU temperature and clock from LibreHardwareMonitor's web server (Options > Remote Web Server)."""

    def __init__(self):
        self.next_try = 0.0
        self.warned = False
        self.fans_seen = set()   # board fan headers that have ever spun

    def read(self):
        """Returns (cpu temp C, cpu GHz, fans) where fans is [[name, rpm, duty %], ...]."""
        if time.monotonic() < self.next_try:
            return None, None, []
        try:
            with urllib.request.urlopen(LHM_URL, timeout=0.5) as r:
                tree = json.load(r)
        except Exception:
            if not self.warned:
                log.info("LibreHardwareMonitor web server not reachable at %s; CPU temp shows --", LHM_URL)
                self.warned = True
            self.next_try = time.monotonic() + 30
            return None, None, []
        self.warned = False
        temps, clocks, rpm, duty = {}, [], {}, {}

        def walk(node, kind, group):
            image = str(node.get("ImageURL", "")).lower()
            if "cpu" in image:
                kind = "cpu"
            elif "nvidia" in image or "ati" in image or "intel.png" in image:
                kind = "gpu"
            text, value = node.get("Text", ""), str(node.get("Value", ""))
            if kind == "cpu" and value.endswith("°C") and text not in temps:
                temps[text] = number(value)
            if kind == "cpu" and value.endswith("MHz") and text.startswith("Core #"):
                clocks.append(number(value))
            if group == "Fans" and value.endswith("RPM"):
                rpm[(kind, text)] = number(value)
            if group == "Controls" and value.endswith("%"):
                duty[(kind, text)] = number(value)
            for child in node.get("Children", []):
                walk(child, kind, text if text in ("Fans", "Controls") else group)

        walk(tree, None, None)
        temp = next((temps[n] for n in CPU_TEMP_NAMES if temps.get(n) is not None), None)
        clocks = [c for c in clocks if c]
        ghz = sum(clocks) / len(clocks) / 1000 if clocks else None

        board, gpu = [], []
        for (kind, name), r in rpm.items():
            if kind == "gpu":
                if not gpu:   # one entry for the card; its fans run together
                    gpu.append(["GPU", r, duty.get((kind, name))])
                continue
            if r:
                self.fans_seen.add(name)
            if name in self.fans_seen:
                board.append([fan_label(name), r, duty.get((kind, name))])
        board.sort(key=lambda f: (not f[0].startswith("CPU"), f[0]))
        fans = board[:MAX_FANS - len(gpu)] + gpu
        return temp, ghz, [[n, round(r or 0), round(d) if d is not None else -1] for n, r, d in fans]


def fan_label(name):
    name = name.replace("Chassis Fan #", "CASE ").replace("Chassis Fan ", "CASE ")
    name = name.replace("CPU Optional Fan", "CPU OPT").replace(" Fan", "")
    return name.upper()[:8]


def number(text):
    try:
        return float(text.split()[0].replace(",", "."))
    except (ValueError, IndexError):
        return None


class Stats:
    def __init__(self):
        self.gpu = Gpu()
        self.lhm = LibreHardwareMonitor()
        psutil.cpu_percent(percpu=True)
        self.net_prev = self.net_bytes()
        self.net_time = time.monotonic()

    @staticmethod
    def net_bytes():
        sent = recv = 0
        for name, c in psutil.net_io_counters(pernic=True).items():
            if "loopback" in name.lower():
                continue
            sent += c.bytes_sent
            recv += c.bytes_recv
        return sent, recv

    def collect(self):
        cores = psutil.cpu_percent(percpu=True)
        cpu = sum(cores) / len(cores) if cores else None
        vm = psutil.virtual_memory()
        now = time.monotonic()
        sent, recv = self.net_bytes()
        dt = max(now - self.net_time, 0.1)
        up = (sent - self.net_prev[0]) * 8 / dt / 1e6
        dn = (recv - self.net_prev[1]) * 8 / dt / 1e6
        self.net_prev, self.net_time = (sent, recv), now
        cpu_temp, ghz, fans = self.lhm.read()
        if ghz is None:
            freq = psutil.cpu_freq()
            ghz = freq.current / 1000 if freq and freq.current else None
        gpu, gpu_temp, vram_used, vram_total, gpu_watts = self.gpu.read()
        msg = {
            "t": "sys",
            "cpu": cpu, "cpuT": cpu_temp, "ghz": ghz,
            "gpu": gpu, "gpuT": gpu_temp, "gpuW": gpu_watts, "vramU": vram_used, "vramT": vram_total,
            "ram": vm.percent, "ramU": (vm.total - vm.available) / 2**30, "ramT": vm.total / 2**30,
            "disk": psutil.disk_usage(os.environ.get("SystemDrive", "C:") + "\\").percent,
            "dn": max(dn, 0), "up": max(up, 0),
            "upH": (time.time() - psutil.boot_time()) / 3600,
            "cores": [round(c) for c in cores],
            "fans": fans or None,
        }
        return {k: round(v, 2) if isinstance(v, float) else v for k, v in msg.items() if v is not None}


def open_port(name):
    port = serial.Serial()
    port.port = name
    port.baudrate = 115200
    port.timeout = 0
    port.write_timeout = 2
    port.dtr = True    # Delta's HWCDC only sends while DTR is asserted
    port.rts = False   # RTS without DTR resets the ESP32-S3
    port.open()
    return port


def find_delta(preferred):
    names = [preferred] if preferred else [p.device for p in list_ports.comports() if p.vid == ESPRESSIF_VID]
    for name in names:
        try:
            port = open_port(name)
        except serial.SerialException:
            continue
        try:
            port.reset_input_buffer()
            port.write(b"help\n")
            seen, deadline = b"", time.monotonic() + 3
            while time.monotonic() < deadline:
                seen += port.read(4096)
                if b"cal <db>" in seen:
                    log.info("Delta found on %s", name)
                    return port
                time.sleep(0.1)
        except serial.SerialException:
            pass
        port.close()
    return None


def run(args, serial_log):
    stats = Stats()
    port, buf, paused = None, b"", False
    next_send = time.monotonic()
    while True:
        if PAUSE_FILE.exists():
            if not paused:
                log.info("pause file found, releasing serial port")
                paused = True
            if port:
                port.close()
                port = None
            time.sleep(0.5)
            continue
        if paused:
            log.info("pause file gone, resuming")
            paused = False
            time.sleep(2)
        if port is None:
            port = find_delta(args.port)
            if port is None:
                time.sleep(5)
                continue
            buf = b""
        try:
            buf += port.read(4096)
            *lines, buf = buf.split(b"\n")
            for line in lines:
                text = line.decode("utf-8", "replace").rstrip()
                if text:
                    serial_log.info(text)
            if time.monotonic() >= next_send:
                next_send += args.interval
                if next_send < time.monotonic():
                    next_send = time.monotonic() + args.interval
                line = json.dumps(stats.collect(), separators=(",", ":"))
                port.write(line.encode() + b"\n")
                if args.verbose:
                    log.info(line)
        except (serial.SerialException, OSError) as e:
            log.warning("serial error (%s), reconnecting", e)
            try:
                port.close()
            except Exception:
                pass
            port = None
            time.sleep(3)
            continue
        time.sleep(0.05)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--port", help="COM port (default: find Delta among Espressif USB ports)")
    ap.add_argument("--interval", type=float, default=1.0, help="seconds between updates")
    ap.add_argument("--verbose", action="store_true", help="log every message sent")
    ap.add_argument("--once", action="store_true", help="print one stats message and exit")
    args = ap.parse_args()
    serial_log = setup_logging()
    if args.once:
        s = Stats()
        time.sleep(1)
        print(json.dumps(s.collect()))
        return
    _lock = single_instance()
    log.info("delta-sys started")
    run(args, serial_log)


if __name__ == "__main__":
    main()
