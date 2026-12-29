"""
ESP32-S3 Desk Companion PC Bridge (Zero external pip deps beyond pyserial)
- Primary telemetry: AIDA64 Extreme Shared Memory ("AIDA64_SensorValues")
- Automatic fallback: Windows Win32 API (CPU/RAM/Battery) + nvidia-smi (GPU)
- AI Quota / Token / DND state: hot-reloads pc_bridge/quota.json
- Camera photo receiver: saves incoming JPEG frames from ESP32 to E:\ESP32_MSP_Photos
"""

import base64
import ctypes
import json
import mmap
import os
import re
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path

import serial

PORT = os.environ.get("ESP32_PORT", "COM4")
BAUD = int(os.environ.get("ESP32_BAUD", "460800"))
PHOTO_DIR = Path(os.environ.get("ESP32_PHOTO_DIR", r"E:\ESP32_MSP_Photos"))
QUOTA_FILE = Path(__file__).parent / "quota.json"


# ---- Win32 Native Fallback (CPU, RAM, Battery) ----
class FILETIME(ctypes.Structure):
    _fields_ = [("dwLowDateTime", ctypes.c_uint32), ("dwHighDateTime", ctypes.c_uint32)]


class MEMORYSTATUSEX(ctypes.Structure):
    _fields_ = [
        ("dwLength", ctypes.c_uint32),
        ("dwMemoryLoad", ctypes.c_uint32),
        ("ullTotalPhys", ctypes.c_uint64),
        ("ullAvailPhys", ctypes.c_uint64),
        ("ullTotalPageFile", ctypes.c_uint64),
        ("ullAvailPageFile", ctypes.c_uint64),
        ("ullTotalVirtual", ctypes.c_uint64),
        ("ullAvailVirtual", ctypes.c_uint64),
        ("ullAvailExtendedVirtual", ctypes.c_uint64),
    ]


class SYSTEM_POWER_STATUS(ctypes.Structure):
    _fields_ = [
        ("ACLineStatus", ctypes.c_ubyte),
        ("BatteryFlag", ctypes.c_ubyte),
        ("BatteryLifePercent", ctypes.c_ubyte),
        ("SystemStatusFlag", ctypes.c_ubyte),
        ("BatteryLifeTime", ctypes.c_uint32),
        ("BatteryFullLifeTime", ctypes.c_uint32),
    ]


_prev_cpu_times = None


def _ft_to_int(ft: FILETIME) -> int:
    return (ft.dwHighDateTime << 32) | ft.dwLowDateTime


def read_win_cpu_pct() -> float:
    global _prev_cpu_times
    idle, kernel, user = FILETIME(), FILETIME(), FILETIME()
    if not ctypes.windll.kernel32.GetSystemTimes(
        ctypes.byref(idle), ctypes.byref(kernel), ctypes.byref(user)
    ):
        return 0.0
    cur = (_ft_to_int(idle), _ft_to_int(kernel), _ft_to_int(user))
    if _prev_cpu_times is None:
        _prev_cpu_times = cur
        return 0.0
    d_idle = cur[0] - _prev_cpu_times[0]
    d_total = (cur[1] - _prev_cpu_times[1]) + (cur[2] - _prev_cpu_times[2])
    _prev_cpu_times = cur
    if d_total <= 0:
        return 0.0
    return max(0.0, min(100.0, (1.0 - d_idle / d_total) * 100.0))


def read_win_ram():
    ms = MEMORYSTATUSEX()
    ms.dwLength = ctypes.sizeof(MEMORYSTATUSEX)
    if not ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(ms)):
        return 0.0, 0.0, 0.0
    total_gb = ms.ullTotalPhys / (1024 ** 3)
    used_gb = (ms.ullTotalPhys - ms.ullAvailPhys) / (1024 ** 3)
    return float(ms.dwMemoryLoad), used_gb, total_gb


def read_win_battery():
    st = SYSTEM_POWER_STATUS()
    if not ctypes.windll.kernel32.GetSystemPowerStatus(ctypes.byref(st)):
        return 100, 1
    pct = 100 if st.BatteryLifePercent > 100 else int(st.BatteryLifePercent)
    ac = 1 if st.ACLineStatus != 0 else 0
    return pct, ac


_nv_cache = {"t": 0.0, "util": 0.0, "temp": 0.0, "vram": 0.0, "pwr": 0.0, "ok": True}


def read_nvidia_gpu():
    now = time.time()
    if not _nv_cache["ok"] or (now - _nv_cache["t"] < 2.0):
        return _nv_cache
    _nv_cache["t"] = now
    try:
        out = subprocess.check_output(
            [
                "nvidia-smi",
                "--query-gpu=utilization.gpu,temperature.gpu,memory.used,memory.total,power.draw",
                "--format=csv,noheader,nounits",
            ],
            stderr=subprocess.DEVNULL,
            timeout=1.5,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        ).decode("utf-8", errors="ignore").strip()
        first = out.splitlines()[0].split(",")
        if len(first) >= 5:
            _nv_cache["util"] = float(first[0].strip())
            _nv_cache["temp"] = float(first[1].strip())
            mem_u = float(first[2].strip())
            mem_t = max(1.0, float(first[3].strip()))
            _nv_cache["vram"] = (mem_u / mem_t) * 100.0
            try:
                _nv_cache["pwr"] = float(first[4].strip())
            except ValueError:
                _nv_cache["pwr"] = 0.0
    except Exception:
        _nv_cache["ok"] = False
    return _nv_cache


# ---- AIDA64 Shared Memory Reader ----
_ITEM_RE = re.compile(r"<id>([^<]+)</id><label>[^<]*</label><value>([^<]+)</value>")


def _to_float(val: str, default: float = 0.0) -> float:
    try:
        return float(val.strip().replace(",", "."))
    except Exception:
        return default


def read_aida64_shm():
    try:
        with mmap.mmap(-1, 65536, tagname="AIDA64_SensorValues", access=mmap.ACCESS_READ) as m:
            raw = m.read(65536).split(b"\x00", 1)[0]
            if not raw:
                return None
            text = raw.decode("gbk", errors="ignore")
    except Exception:
        return None

    kv = {m.group(1): m.group(2) for m in _ITEM_RE.finditer(text)}
    if not kv:
        return None

    def pick(*keys, default=0.0):
        for k in keys:
            if k in kv:
                return _to_float(kv[k], default)
        return default

    # Pick highest active NIC rate (KB/s -> MB/s)
    net_d = max(
        pick("SNIC1DLRATE"), pick("SNIC2DLRATE"), pick("SNIC3DLRATE"), pick("SNIC4DLRATE")
    ) / 1024.0
    net_u = max(
        pick("SNIC1ULRATE"), pick("SNIC2ULRATE"), pick("SNIC3ULRATE"), pick("SNIC4ULRATE")
    ) / 1024.0

    ram_used_mb = pick("SUSEDMEM")
    ram_free_mb = pick("SFREEMEM")
    ram_used_gb = ram_used_mb / 1024.0
    ram_total_gb = (ram_used_mb + ram_free_mb) / 1024.0 if (ram_used_mb + ram_free_mb) > 0 else 0.0

    vram_pct = pick("SGPU1MEMUTI")
    if vram_pct <= 0 and "SGPU1USEDMEM" in kv and "SGPU1FREEMEM" in kv:
        u = pick("SGPU1USEDMEM")
        f = pick("SGPU1FREEMEM")
        if u + f > 0:
            vram_pct = (u / (u + f)) * 100.0

    return {
        "cpu_u": round(pick("SCPUUTI"), 1),
        "cpu_t": round(pick("TCPUPKG", "TCPU", "TCPUDIO", "TCC-1-1"), 1),
        "cpu_c": round(pick("SCPUCLK"), 0),
        "cpu_w": round(pick("PCPUPKG", "PCPU"), 1),
        "gpu_u": round(pick("SGPU1UTI"), 1),
        "gpu_t": round(pick("TGPU1DIO", "TGPU1", "TGPU1HOT"), 1),
        "gpu_v": round(vram_pct, 1),
        "gpu_w": round(pick("PGPU1", "PGPU1TDP"), 1),
        "ram_u": round(pick("SMEMUTI"), 1),
        "ram_g": round(ram_used_gb, 1),
        "ram_t": round(ram_total_gb, 1),
        "fan": int(pick("FCPU", "FCHA1", "FGPU1")),
        "net_d": round(net_d, 1),
        "net_u": round(net_u, 1),
        "src": "AIDA64",
    }


def read_quota_config():
    default = {
        "ai_q": 72.0,
        "tok_p": 38.0,
        "tok_k": 142,
        "model": "CODEX",
        "reset": "3h 20m",
    }
    if not QUOTA_FILE.exists():
        return default
    try:
        data = json.loads(QUOTA_FILE.read_text(encoding="utf-8"))
        out = {
            "ai_q": float(data.get("ai_quota_pct", default["ai_q"])),
            "tok_p": float(data.get("token_pct", default["tok_p"])),
            "tok_k": int(data.get("tokens_k", default["tok_k"])),
            "model": str(data.get("model", default["model"]))[:15],
            "reset": str(data.get("reset_in", default["reset"]))[:15],
        }
        if data.get("dnd"):
            out["dnd"] = str(data["dnd"]).upper()
        if data.get("dnd_label"):
            out["dnd_lbl"] = str(data["dnd_label"])[:19]
        if data.get("dnd_sub"):
            out["dnd_sub"] = str(data["dnd_sub"])[:23]
        return out
    except Exception:
        return default


def open_serial_safe(port: str, baud: int) -> serial.Serial:
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = 0.05
    # Prevent CH340K auto-reset when opening COM4
    ser.dtr = False
    ser.rts = False
    ser.open()
    return ser


def main():
    PHOTO_DIR.mkdir(parents=True, exist_ok=True)
    print(f"[ESP32_MSP Bridge] Connecting to {PORT} @ {BAUD}...")
    print(f"[ESP32_MSP Bridge] Photos will save to: {PHOTO_DIR}")
    print(f"[ESP32_MSP Bridge] Quota file: {QUOTA_FILE}")

    photo_chunks = []
    photo_active = False
    last_tx = 0.0
    warned_aida = False

    while True:
        try:
            ser = open_serial_safe(PORT, BAUD)
            print(f"[ESP32_MSP Bridge] Connected to {PORT}!")
            try:
                while True:
                    # 1) Read incoming lines from ESP32 (photos & events)
                    while ser.in_waiting > 0:
                        raw_line = ser.readline().decode("utf-8", errors="ignore").strip()
                        if not raw_line.startswith("{"):
                            continue
                        try:
                            ev = json.loads(raw_line)
                        except Exception:
                            continue

                        etype = ev.get("event")
                        if etype == "photo_begin":
                            photo_chunks = []
                            photo_active = True
                            print(f"[Photo] Receiving #{ev.get('seq')} ({ev.get('len')} bytes)...")
                        elif etype == "photo_chunk" and photo_active:
                            photo_chunks.append(ev.get("d", ""))
                        elif etype == "photo_end" and photo_active:
                            photo_active = False
                            try:
                                jpg_bytes = base64.b64decode("".join(photo_chunks))
                                ts = datetime.now().strftime("%Y%m%d_%H%M%S")
                                fname = PHOTO_DIR / f"IMG_{ts}_{ev.get('seq', 0)}.jpg"
                                fname.write_bytes(jpg_bytes)
                                print(f"[Photo] Saved -> {fname} ({len(jpg_bytes)} bytes)")
                            except Exception as e:
                                print(f"[Photo] Save error: {e}")
                        elif etype in ("boot", "mode", "dnd", "flip_mute", "cam_err"):
                            print(f"[ESP32] {ev}")

                    # 2) Push telemetry + quota at 2Hz (pause briefly during photo stream)
                    now = time.time()
                    if not photo_active and (now - last_tx >= 0.5):
                        last_tx = now
                        bat_pct, ac = read_win_battery()
                        payload = read_aida64_shm()
                        if payload is None:
                            if not warned_aida:
                                print(
                                    "[Info] AIDA64 Shared Memory not active yet -> using Windows/GPU fallback.\n"
                                    "       Tip: In AIDA64 Extreme -> 文件 -> 设置 -> 外部程序 -> 勾选 '启用共享内存' 即可无缝切到 AIDA64!"
                                )
                                warned_aida = True
                            ram_u, ram_g, ram_t = read_win_ram()
                            gpu = read_nvidia_gpu()
                            payload = {
                                "cpu_u": round(read_win_cpu_pct(), 1),
                                "cpu_t": 0.0,
                                "cpu_c": 0.0,
                                "cpu_w": 0.0,
                                "gpu_u": round(gpu["util"], 1),
                                "gpu_t": round(gpu["temp"], 1),
                                "gpu_v": round(gpu["vram"], 1),
                                "gpu_w": round(gpu["pwr"], 1),
                                "ram_u": round(ram_u, 1),
                                "ram_g": round(ram_g, 1),
                                "ram_t": round(ram_t, 1),
                                "fan": 0,
                                "net_d": 0.0,
                                "net_u": 0.0,
                                "src": "WIN+GPU" if gpu["ok"] else "WIN",
                            }
                        else:
                            if warned_aida:
                                print("[Info] AIDA64 Shared Memory detected! Live AIDA64 sensors active.")
                                warned_aida = False

                        payload["bat"] = bat_pct
                        payload["ac"] = ac
                        payload.update(read_quota_config())

                        line = json.dumps(payload, separators=(",", ":")) + "\n"
                        ser.write(line.encode("utf-8"))

                    time.sleep(0.02)
            finally:
                ser.close()
        except KeyboardInterrupt:
            print("\n[ESP32_MSP Bridge] Stopped.")
            break
        except Exception as e:
            print(f"[ESP32_MSP Bridge] Serial error ({e}), retrying in 2s...")
            time.sleep(2.0)


if __name__ == "__main__":
    main()
