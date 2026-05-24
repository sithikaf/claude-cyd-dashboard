"""PC stats agent for the ESP32 CYD dashboard.

Reads CPU / RAM / GPU / top-process stats once per second and writes one JSON
line per tick to a serial port (default COM15 @ 115200). The ESP32 firmware
parses each line and re-renders its dashboard.

Wire format (single line, newline-terminated):
  {"cpu":23.4,"cpu_t":52,"ram_u":18.7,"ram_t":31.8,
   "gpu":12,"vram_u":1.8,"vram_t":4.0,
   "procs":[["chrome.exe",14.2],["code.exe",8.1],["explorer.exe",3.0]]}

cpu_t may be null when LibreHardwareMonitor isn't running. The ESP32 displays
"--" for null fields.
"""

from __future__ import annotations

import argparse
import json
import random
import subprocess
import sys
import time
from dataclasses import dataclass
from typing import Optional

import psutil
import serial
from serial.serialutil import SerialException
from serial.tools import list_ports

from claude_words import WORDS as CLAUDE_WORDS

# CH340 USB-serial chip on the CYD board
CYD_VID = 0x1A86
CYD_PID = 0x7523

try:
    import pynvml
    _HAS_PYNVML = True
except ImportError:
    _HAS_PYNVML = False

try:
    import wmi
    _HAS_WMI = True
except ImportError:
    _HAS_WMI = False


TICK_SECONDS = 1.0


def find_port() -> Optional[str]:
    """Return the COM device of the connected CYD, or None if not present."""
    for p in list_ports.comports():
        if p.vid == CYD_VID and p.pid == CYD_PID:
            return p.device
    # Fallback: any port whose description mentions CH340 (rebranded boards).
    for p in list_ports.comports():
        desc = (p.description or "") + " " + (p.manufacturer or "")
        if "CH340" in desc.upper():
            return p.device
    return None


@dataclass
class GpuReader:
    """Wraps pynvml with a nvidia-smi subprocess fallback."""

    handle: object = None
    use_smi: bool = False

    def __post_init__(self) -> None:
        if _HAS_PYNVML:
            try:
                pynvml.nvmlInit()
                self.handle = pynvml.nvmlDeviceGetHandleByIndex(0)
                return
            except Exception as exc:
                print(f"[gpu] pynvml init failed ({exc}); falling back to nvidia-smi", file=sys.stderr)
        self.use_smi = True

    def read(self) -> tuple[Optional[float], Optional[float], Optional[float]]:
        """Returns (gpu_util_pct, vram_used_gb, vram_total_gb) or Nones."""
        if not self.use_smi and self.handle is not None:
            try:
                mem = pynvml.nvmlDeviceGetMemoryInfo(self.handle)
                util = pynvml.nvmlDeviceGetUtilizationRates(self.handle)
                return (
                    float(util.gpu),
                    mem.used / (1024 ** 3),
                    mem.total / (1024 ** 3),
                )
            except Exception:
                return None, None, None
        try:
            out = subprocess.check_output(
                [
                    "nvidia-smi",
                    "--query-gpu=utilization.gpu,memory.used,memory.total",
                    "--format=csv,noheader,nounits",
                ],
                text=True,
                timeout=2,
            )
            util_s, used_s, total_s = [x.strip() for x in out.strip().splitlines()[0].split(",")]
            return float(util_s), float(used_s) / 1024.0, float(total_s) / 1024.0
        except Exception:
            return None, None, None


class CpuTempReader:
    """Reads CPU package temperature from LibreHardwareMonitor's WMI provider.

    Returns None if LHM isn't running or the WMI module isn't installed.
    """

    def __init__(self) -> None:
        self._wmi = None
        if not _HAS_WMI:
            return
        try:
            self._wmi = wmi.WMI(namespace="root\\LibreHardwareMonitor")
        except Exception:
            self._wmi = None

    def read(self) -> Optional[float]:
        if self._wmi is None:
            return None
        try:
            sensors = self._wmi.Sensor()
            for s in sensors:
                if s.SensorType == "Temperature" and "Package" in (s.Name or ""):
                    return round(float(s.Value), 1)
            for s in sensors:
                if s.SensorType == "Temperature" and "CPU" in (s.Name or ""):
                    return round(float(s.Value), 1)
        except Exception:
            return None
        return None


_CLAUDE_NAMES = ("claude.exe", "claude", "claude-code.exe", "claude-code")

# Substrings that uniquely identify the CLI's `node` invocation. The VS Code
# Claude extension is excluded because its path uses 'extensions/anthropic.
# claude-code-X.Y.Z/out/extension.js' — no '@anthropic-ai/claude-code' or
# '/claude-code/cli.js' anywhere.
_CLI_MARKERS = (
    "@anthropic-ai\\claude-code",
    "@anthropic-ai/claude-code",
    "\\claude-code\\cli.js",
    "/claude-code/cli.js",
)


def claude_active(debug: bool = False) -> bool:
    """True iff a Claude Code CLI session is running on this PC."""
    for p in psutil.process_iter(["name", "cmdline"]):
        try:
            name = (p.info["name"] or "").lower()
            if name in _CLAUDE_NAMES:
                if debug:
                    print(f"[claude] match name={name} pid={p.pid}", file=sys.stderr)
                return True
            if name.startswith("node"):
                cmdl = " ".join(p.info["cmdline"] or []).lower()
                if any(marker in cmdl for marker in _CLI_MARKERS):
                    if debug:
                        print(f"[claude] match node cmdl pid={p.pid}: {cmdl[:120]}",
                              file=sys.stderr)
                    return True
        except (psutil.NoSuchProcess, psutil.AccessDenied):
            continue
    return False


_word_state = {"idx": 0, "ticks": 0}


def current_word() -> str:
    """Cycle through CLAUDE_WORDS, picking a new one every 3 ticks."""
    _word_state["ticks"] += 1
    if _word_state["ticks"] >= 3:
        _word_state["ticks"] = 0
        _word_state["idx"] = random.randrange(len(CLAUDE_WORDS))
    return CLAUDE_WORDS[_word_state["idx"]]


def _short_name(name: str) -> str:
    """Trim trailing .exe and clamp length to keep JSON frames small."""
    if name.lower().endswith(".exe"):
        name = name[:-4]
    if len(name) > 20:
        name = name[:19] + "…"
    return name


def collect_top_procs(sort_by: str = "cpu", n: int = 3) -> list[list]:
    """Return top-n processes as [name, cpu%, mem_mb] triples.

    sort_by: "cpu" or "mem".
    """
    procs = []
    for p in psutil.process_iter(["name", "cpu_percent", "memory_info"]):
        try:
            cpu = p.info["cpu_percent"] or 0.0
            mi = p.info["memory_info"]
            mem_mb = (mi.rss / (1024 * 1024)) if mi else 0.0
            procs.append((p.info["name"] or "?", cpu, mem_mb))
        except (psutil.NoSuchProcess, psutil.AccessDenied):
            continue
    key = (lambda x: x[2]) if sort_by == "mem" else (lambda x: x[1])
    procs.sort(key=key, reverse=True)
    return [[_short_name(name), round(cpu, 1), round(mem_mb, 0)]
            for name, cpu, mem_mb in procs[:n]]


_sort_state = {"key": "cpu", "ticks": 0}


def current_sort() -> str:
    """Cycle between 'cpu' and 'mem' every 10 ticks."""
    _sort_state["ticks"] += 1
    if _sort_state["ticks"] >= 10:
        _sort_state["ticks"] = 0
        _sort_state["key"] = "mem" if _sort_state["key"] == "cpu" else "cpu"
    return _sort_state["key"]


_debug_claude = False


def build_frame(gpu: GpuReader, temp: CpuTempReader) -> dict:
    vm = psutil.virtual_memory()
    gpu_util, vram_used, vram_total = gpu.read()
    active = claude_active(debug=_debug_claude)
    sort_key = current_sort()
    frame = {
        "cpu": round(psutil.cpu_percent(interval=None), 1),
        "cpu_t": temp.read(),
        "ram_u": round(vm.used / (1024 ** 3), 1),
        "ram_t": round(vm.total / (1024 ** 3), 1),
        "gpu": None if gpu_util is None else round(gpu_util, 1),
        "vram_u": None if vram_used is None else round(vram_used, 2),
        "vram_t": None if vram_total is None else round(vram_total, 2),
        "procs": collect_top_procs(sort_key, 3),
        "psort": "m" if sort_key == "mem" else "c",
        "claude": {
            "active": active,
            "word": current_word() if active else "",
        },
    }
    return frame


def run(port: str, baud: int) -> None:
    # Prime psutil percent counters so the first frame isn't all zeros.
    psutil.cpu_percent(interval=None)
    for p in psutil.process_iter(["cpu_percent"]):
        try:
            p.cpu_percent(None)
        except (psutil.NoSuchProcess, psutil.AccessDenied):
            pass

    gpu = GpuReader()
    temp = CpuTempReader()

    ser = None
    next_tick = time.monotonic()
    auto = (port.lower() == "auto")
    active_port = None if auto else port
    while True:
        if ser is None:
            if auto:
                active_port = find_port()
                if active_port is None:
                    print("[serial] CYD not found; retrying in 3s", file=sys.stderr)
                    time.sleep(3)
                    continue
            try:
                ser = serial.Serial(active_port, baud, timeout=1, write_timeout=2)
                print(f"[serial] opened {active_port} @ {baud}", file=sys.stderr)
            except SerialException as exc:
                print(f"[serial] {active_port} unavailable ({exc}); retrying in 2s", file=sys.stderr)
                time.sleep(2)
                if auto:
                    active_port = None
                continue

        try:
            frame = build_frame(gpu, temp)
            line = json.dumps(frame, separators=(",", ":")) + "\n"
            ser.write(line.encode("ascii", errors="ignore"))
        except SerialException as exc:
            print(f"[serial] write failed ({exc}); reconnecting", file=sys.stderr)
            try:
                ser.close()
            except Exception:
                pass
            ser = None
            continue
        except Exception as exc:
            print(f"[stats] frame error: {exc}", file=sys.stderr)

        next_tick += TICK_SECONDS
        sleep_for = next_tick - time.monotonic()
        if sleep_for > 0:
            time.sleep(sleep_for)
        else:
            next_tick = time.monotonic()


def main() -> None:
    ap = argparse.ArgumentParser(description="ESP32 CYD PC stats agent")
    ap.add_argument("--port", default="auto",
                    help="serial port, or 'auto' to find the CYD by VID/PID (default: auto)")
    ap.add_argument("--baud", type=int, default=115200, help="baud rate (default 115200)")
    ap.add_argument("--debug-claude", action="store_true",
                    help="print which process matched claude_active() on every tick")
    args = ap.parse_args()
    global _debug_claude
    _debug_claude = args.debug_claude
    try:
        run(args.port, args.baud)
    except KeyboardInterrupt:
        print("\n[exit] bye", file=sys.stderr)


if __name__ == "__main__":
    main()
