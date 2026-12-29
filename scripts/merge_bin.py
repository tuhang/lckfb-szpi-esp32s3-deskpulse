"""
Merge ESP32-S3 PlatformIO build outputs into a single 0x0 flashable binary
compatible with esptool and ESP Web Tools (Web Serial browser flasher).
"""
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ENV = os.environ.get("PIO_ENV", "lckfb_szpi_esp32s3")
BUILD_DIR = Path(os.environ.get("PIO_BUILD_DIR", f"E:/PlatformIO/builds/ESP32_MSP/{ENV}"))
if not BUILD_DIR.exists():
    BUILD_DIR = ROOT / ".pio" / "build" / ENV

OUT_PATH = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "dist" / "esp32-s3-szpi-merged.bin"
OUT_PATH.parent.mkdir(parents=True, exist_ok=True)

PIO_CORE = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio"))
BOOT_APP0 = PIO_CORE / "packages" / "framework-arduinoespressif32" / "tools" / "partitions" / "boot_app0.bin"

bootloader = BUILD_DIR / "bootloader.bin"
partitions = BUILD_DIR / "partitions.bin"
firmware = BUILD_DIR / "firmware.bin"

for f in (bootloader, partitions, BOOT_APP0, firmware):
    if not f.exists():
        raise FileNotFoundError(f"Missing required binary: {f}")

esptool_exe = PIO_CORE / "packages" / "tool-esptool" / "esptool.exe"
if esptool_exe.exists():
    cmd = [str(esptool_exe)]
else:
    cmd = [sys.executable, "-m", "esptool"]

cmd += [
    "--chip", "esp32s3",
    "merge-bin",
    "-o", str(OUT_PATH),
    "--flash-mode", "qio",
    "--flash-freq", "80m",
    "--flash-size", "16MB",
    "0x0000", str(bootloader),
    "0x8000", str(partitions),
    "0xe000", str(BOOT_APP0),
    "0x10000", str(firmware),
]

print("Running:", " ".join(cmd))
subprocess.check_call(cmd)
print(f"Merged binary created: {OUT_PATH} ({OUT_PATH.stat().st_size:,} bytes)")
