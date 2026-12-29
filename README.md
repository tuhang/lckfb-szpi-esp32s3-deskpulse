# lckfb-szpi-esp32s3-deskpulse

**立创·实战派 ESP32-S3 开发板（V1.0）** 五合一桌搭固件 + 原生 Rust Windows 托盘中枢 **DeskPulse**。

- 硬件仓库：`https://github.com/tuhang/lckfb-szpi-esp32s3-deskpulse`
- 独立前端 & 网页刷机仓库：`https://github.com/tuhang/lckfb-deskpulse-web`

## 核心特性
- **五合一单固件**（RAM 15.0%、Flash 8.2%、8MB OPI PSRAM 全开）：
  1. **PC 监控仪（Style A `btop++` + Style D `Retro CRT`，点屏切换）**：支持 AIDA64 共享内存（12 线程每核热力、全网卡双向实时网速波形、Intel 核显/独显、RAM/SSD/风扇），未开 AIDA64 时自动降级至 Windows 原生采集。
  2. **重力荧光液位缸**：QMI8658 六轴实时物理倾角与波浪，展示 AI 额度（`quota.json`）/ 今日 Token / 电脑电量。
  3. **独立勿扰红绿灯**：横屏三联灯柱 / 竖屏经典红绿灯，点屏或网页遥控。
  4. **独立重力像素沙漏**：避开 Type-C 接线口设计，横向左右 180° 翻转或轻摇重置，支持 `1m / 5m / 15m / 25m`。
  5. **复古 CCD 拍照相机（GC0308）**：按需上电（离开自动休眠降温），取景与保存 JPEG 按陀螺仪角度自动旋正，有 TF 卡存卡并同步通过 USB 传回电脑 `E:\ESP32_MSP_Photos\`。
- **全界面陀螺仪 4 向自适应**：`320×240` 横屏与 `240×320` 竖屏自动切换，同步重映射触摸与手势，支持控制台锁定或 180° 纠偏。
- **DeskPulse 原生 Rust 托盘后台**（零外部 crate，单 `.exe` < 500 KB）：
  - 系统托盘常驻、右键一键「暂停串口（方便烧录）」、内置本地 Web 控制台 (`http://127.0.0.1:8788`)。

## 快速上手（免编译直接刷机）
1. 在 GitHub **Releases** 下载：
   - `esp32-s3-szpi-merged.bin`（`0x0` 整包固件，可用浏览器 Web Flasher 或 `esptool` 一键刷入）
   - `DeskPulse.exe`（Windows 系统托盘后台）
2. 运行 `DeskPulse.exe`，双击右下角托盘图标打开 `http://127.0.0.1:8788` 自定义回显效果。

## 开发者构建命令
```powershell
# 编译并烧录固件（先在 DeskPulse 托盘右键点「暂停串口」释放 COM4）
$env:PLATFORMIO_CORE_DIR="E:\PlatformIO\.platformio"
E:\PlatformIO\venv\Scripts\pio.exe run -t upload

# 生成 0x0 合并刷机固件
E:\PlatformIO\venv\Scripts\python.exe scripts\merge_bin.py dist\esp32-s3-szpi-merged.bin

# 编译并部署 DeskPulse.exe
.\rust_daemon\build.ps1
```
