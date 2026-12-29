#![windows_subsystem = "windows"]
#![allow(non_snake_case, non_camel_case_types, dead_code)]

mod audio_fft;
mod flow_orca;
mod media_smtc;

use std::collections::HashMap;
use std::ffi::c_void;
use std::fs;
use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream};
use std::os::windows::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, OnceLock};
use std::thread;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

// ============================================================================
// Minimal Win32 FFI (Zero external crate bloat — fast compile, ~450KB exe)
// ============================================================================
type HANDLE = *mut c_void;
type HWND = *mut c_void;
type HMENU = *mut c_void;
type HICON = *mut c_void;
type HINSTANCE = *mut c_void;
type HBRUSH = *mut c_void;
type HCURSOR = *mut c_void;
type WPARAM = usize;
type LPARAM = isize;
type LRESULT = isize;
type BOOL = i32;

const INVALID_HANDLE_VALUE: HANDLE = -1isize as HANDLE;
const GENERIC_READ: u32 = 0x80000000;
const GENERIC_WRITE: u32 = 0x40000000;
const OPEN_EXISTING: u32 = 3;
const FILE_MAP_READ: u32 = 0x0004;
const CREATE_NO_WINDOW: u32 = 0x08000000;

const WM_USER: u32 = 0x0400;
const WM_TRAYICON: u32 = WM_USER + 1;
const WM_COMMAND: u32 = 0x0111;
const WM_DESTROY: u32 = 0x0002;
const WM_RBUTTONUP: u32 = 0x0205;
const WM_LBUTTONDBLCLK: u32 = 0x0203;

const NIM_ADD: u32 = 0x00000000;
const NIM_MODIFY: u32 = 0x00000001;
const NIM_DELETE: u32 = 0x00000002;
const NIF_MESSAGE: u32 = 0x00000001;
const NIF_ICON: u32 = 0x00000002;
const NIF_TIP: u32 = 0x00000004;
const NIF_INFO: u32 = 0x00000010;
const NIIF_INFO: u32 = 0x00000001;

const MF_STRING: u32 = 0x00000000;
const MF_SEPARATOR: u32 = 0x00000800;
const MF_GRAYED: u32 = 0x00000001;
const TPM_RIGHTBUTTON: u32 = 0x0002;
const TPM_BOTTOMALIGN: u32 = 0x0020;

const IDI_APPLICATION: *const u16 = 32512 as *const u16;
const IDI_APP_CUSTOM: *const u16 = 1 as *const u16;
const SW_SHOWNORMAL: i32 = 1;

const CMD_OPEN_CONSOLE: usize = 1000;
const CMD_TOGGLE_PAUSE: usize = 1001;
const CMD_TOGGLE_STYLE: usize = 1002;
const CMD_DND_GREEN: usize = 1003;
const CMD_DND_YELLOW: usize = 1004;
const CMD_DND_RED: usize = 1005;
const CMD_SHUTTER: usize = 1006;
const CMD_OPEN_PHOTOS: usize = 1007;
const CMD_START_AIDA64: usize = 1009;
const CMD_EXIT: usize = 1099;

const HTTP_ADDR: &str = "127.0.0.1:8788";

#[repr(C)]
struct DCB {
    DCBlength: u32,
    BaudRate: u32,
    flags: u32,
    wReserved: u16,
    XonLim: u16,
    XoffLim: u16,
    ByteSize: u8,
    Parity: u8,
    StopBits: u8,
    XonChar: i8,
    XoffChar: i8,
    ErrorChar: i8,
    EofChar: i8,
    EvtChar: i8,
    wReserved1: u16,
}

#[repr(C)]
struct COMMTIMEOUTS {
    ReadIntervalTimeout: u32,
    ReadTotalTimeoutMultiplier: u32,
    ReadTotalTimeoutConstant: u32,
    WriteTotalTimeoutMultiplier: u32,
    WriteTotalTimeoutConstant: u32,
}

#[repr(C)]
struct FILETIME {
    dwLowDateTime: u32,
    dwHighDateTime: u32,
}

#[repr(C)]
struct MEMORYSTATUSEX {
    dwLength: u32,
    dwMemoryLoad: u32,
    ullTotalPhys: u64,
    ullAvailPhys: u64,
    ullTotalPageFile: u64,
    ullAvailPageFile: u64,
    ullTotalVirtual: u64,
    ullAvailVirtual: u64,
    ullAvailExtendedVirtual: u64,
}

#[repr(C)]
struct SYSTEM_POWER_STATUS {
    ACLineStatus: u8,
    BatteryFlag: u8,
    BatteryLifePercent: u8,
    SystemStatusFlag: u8,
    BatteryLifeTime: u32,
    BatteryFullLifeTime: u32,
}

#[repr(C)]
struct POINT {
    x: i32,
    y: i32,
}

#[repr(C)]
struct MSG {
    hwnd: HWND,
    message: u32,
    wParam: WPARAM,
    lParam: LPARAM,
    time: u32,
    pt: POINT,
}

#[repr(C)]
struct WNDCLASSW {
    style: u32,
    lpfnWndProc: Option<unsafe extern "system" fn(HWND, u32, WPARAM, LPARAM) -> LRESULT>,
    cbClsExtra: i32,
    cbWndExtra: i32,
    hInstance: HINSTANCE,
    hIcon: HICON,
    hCursor: HCURSOR,
    hbrBackground: HBRUSH,
    lpszMenuName: *const u16,
    lpszClassName: *const u16,
}

#[repr(C)]
struct NOTIFYICONDATAW {
    cbSize: u32,
    hWnd: HWND,
    uID: u32,
    uFlags: u32,
    uCallbackMessage: u32,
    hIcon: HICON,
    szTip: [u16; 128],
    dwState: u32,
    dwStateMask: u32,
    szInfo: [u16; 256],
    uTimeoutOrVersion: u32,
    szInfoTitle: [u16; 64],
    dwInfoFlags: u32,
}

#[repr(C)]
struct MIB_IFROW {
    wszName: [u16; 256],
    dwIndex: u32,
    dwType: u32,
    dwMtu: u32,
    dwSpeed: u32,
    dwPhysAddrLen: u32,
    bPhysAddr: [u8; 8],
    dwAdminStatus: u32,
    dwOperStatus: u32,
    dwLastChange: u32,
    dwInOctets: u32,
    dwInUcastPkts: u32,
    dwInNUcastPkts: u32,
    dwInDiscards: u32,
    dwInErrors: u32,
    dwInUnknownProtos: u32,
    dwOutOctets: u32,
    dwOutUcastPkts: u32,
    dwOutNUcastPkts: u32,
    dwOutDiscards: u32,
    dwOutErrors: u32,
    dwOutQLen: u32,
    dwDescrLen: u32,
    bDescr: [u8; 256],
}

#[link(name = "kernel32")]
extern "system" {
    fn GetModuleHandleW(lpModuleName: *const u16) -> HINSTANCE;
    fn CreateFileW(
        lpFileName: *const u16, dwDesiredAccess: u32, dwShareMode: u32,
        lpSecurityAttributes: *mut c_void, dwCreationDisposition: u32,
        dwFlagsAndAttributes: u32, hTemplateFile: HANDLE,
    ) -> HANDLE;
    fn CloseHandle(hObject: HANDLE) -> BOOL;
    fn ReadFile(hFile: HANDLE, lpBuffer: *mut u8, nNumberOfBytesToRead: u32, lpNumberOfBytesRead: *mut u32, lpOverlapped: *mut c_void) -> BOOL;
    fn WriteFile(hFile: HANDLE, lpBuffer: *const u8, nNumberOfBytesToWrite: u32, lpNumberOfBytesWritten: *mut u32, lpOverlapped: *mut c_void) -> BOOL;
    fn GetCommState(hFile: HANDLE, lpDCB: *mut DCB) -> BOOL;
    fn SetCommState(hFile: HANDLE, lpDCB: *const DCB) -> BOOL;
    fn SetCommTimeouts(hFile: HANDLE, lpCommTimeouts: *const COMMTIMEOUTS) -> BOOL;
    fn PurgeComm(hFile: HANDLE, dwFlags: u32) -> BOOL;
    fn OpenFileMappingW(dwDesiredAccess: u32, bInheritHandle: BOOL, lpName: *const u16) -> HANDLE;
    fn MapViewOfFile(hFileMappingObject: HANDLE, dwDesiredAccess: u32, dwFileOffsetHigh: u32, dwFileOffsetLow: u32, dwNumberOfBytesToMap: usize) -> *const u8;
    fn UnmapViewOfFile(lpBaseAddress: *const u8) -> BOOL;
    fn GetSystemTimes(lpIdleTime: *mut FILETIME, lpKernelTime: *mut FILETIME, lpUserTime: *mut FILETIME) -> BOOL;
    fn GlobalMemoryStatusEx(lpBuffer: *mut MEMORYSTATUSEX) -> BOOL;
    fn GetSystemPowerStatus(lpSystemPowerStatus: *mut SYSTEM_POWER_STATUS) -> BOOL;
    fn GetDiskFreeSpaceExW(lpDirectoryName: *const u16, lpFreeBytesAvailableToCaller: *mut u64, lpTotalNumberOfBytes: *mut u64, lpTotalNumberOfFreeBytes: *mut u64) -> BOOL;
    fn CreateMutexW(lpMutexAttributes: *mut c_void, bInitialOwner: BOOL, lpName: *const u16) -> HANDLE;
    fn GetLastError() -> u32;
}

#[link(name = "user32")]
extern "system" {
    fn RegisterClassW(lpWndClass: *const WNDCLASSW) -> u16;
    fn CreateWindowExW(
        dwExStyle: u32, lpClassName: *const u16, lpWindowName: *const u16, dwStyle: u32,
        x: i32, y: i32, nWidth: i32, nHeight: i32, hWndParent: HWND, hMenu: HMENU,
        hInstance: HINSTANCE, lpParam: *mut c_void,
    ) -> HWND;
    fn DefWindowProcW(hWnd: HWND, msg: u32, wParam: WPARAM, lParam: LPARAM) -> LRESULT;
    fn GetMessageW(lpMsg: *mut MSG, hWnd: HWND, wMsgFilterMin: u32, wMsgFilterMax: u32) -> BOOL;
    fn TranslateMessage(lpMsg: *const MSG) -> BOOL;
    fn DispatchMessageW(lpMsg: *const MSG) -> LRESULT;
    fn PostQuitMessage(nExitCode: i32);
    fn DestroyWindow(hWnd: HWND) -> BOOL;
    fn LoadIconW(hInstance: HINSTANCE, lpIconName: *const u16) -> HICON;
    fn CreatePopupMenu() -> HMENU;
    fn AppendMenuW(hMenu: HMENU, uFlags: u32, uIDNewItem: usize, lpNewItem: *const u16) -> BOOL;
    fn TrackPopupMenu(hMenu: HMENU, uFlags: u32, x: i32, y: i32, nReserved: i32, hWnd: HWND, prcRect: *const c_void) -> BOOL;
    fn DestroyMenu(hMenu: HMENU) -> BOOL;
    fn GetCursorPos(lpPoint: *mut POINT) -> BOOL;
    fn SetForegroundWindow(hWnd: HWND) -> BOOL;
}

#[link(name = "shell32")]
extern "system" {
    fn Shell_NotifyIconW(dwMessage: u32, lpData: *const NOTIFYICONDATAW) -> BOOL;
    fn ShellExecuteW(hwnd: HWND, lpOperation: *const u16, lpFile: *const u16, lpParameters: *const u16, lpDirectory: *const u16, nShowCmd: i32) -> isize;
}

#[link(name = "iphlpapi")]
extern "system" {
    fn GetIfTable(pIfTable: *mut u8, pdwSize: *mut u32, bOrder: BOOL) -> u32;
}

fn to_wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(std::iter::once(0)).collect()
}

fn copy_wide(dst: &mut [u16], s: &str) {
    dst.fill(0);
    for (i, ch) in s.encode_utf16().take(dst.len() - 1).enumerate() {
        dst[i] = ch;
    }
}

fn json_escape(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    for c in s.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => {}
            _ => out.push(c),
        }
    }
    out
}

fn base64_decode(input: &str) -> Vec<u8> {
    let mut out = Vec::with_capacity(input.len() * 3 / 4);
    let mut buf: u32 = 0;
    let mut bits: u32 = 0;
    for b in input.bytes() {
        let v = match b {
            b'A'..=b'Z' => (b - b'A') as u32,
            b'a'..=b'z' => (b - b'a' + 26) as u32,
            b'0'..=b'9' => (b - b'0' + 52) as u32,
            b'+' => 62,
            b'/' => 63,
            b'=' => break,
            _ => continue,
        };
        buf = (buf << 6) | v;
        bits += 6;
        if bits >= 8 {
            bits -= 8;
            out.push(((buf >> bits) & 0xFF) as u8);
        }
    }
    out
}

// ============================================================================
// Shared Daemon State & Config
// ============================================================================
#[derive(Clone)]
struct DisplayConfig {
    mode: u8,
    style: u8,
    auto_rot: bool,
    rot_inv: bool,
    rot: u8,
    bright: u8,
    show_cores: bool,
    show_net: bool,
    show_ssd: bool,
    orca_auto: bool,
    orca_poll_sec: i32,
    sit_limit_min: i32,
    title: String,
    dnd: String,
    dnd_lbl: String,
    dnd_sub: String,
}

impl Default for DisplayConfig {
    fn default() -> Self {
        Self {
            mode: 0,
            style: 0,
            auto_rot: true,
            rot_inv: false,
            rot: 1,
            bright: 88,
            show_cores: true,
            show_net: true,
            show_ssd: true,
            orca_auto: true,
            orca_poll_sec: 10,
            sit_limit_min: 45,
            title: String::new(),
            dnd: "GREEN".to_string(),
            dnd_lbl: "AVAILABLE".to_string(),
            dnd_sub: "OPEN TO CHAT".to_string(),
        }
    }
}

#[derive(Clone)]
struct QuotaConfig {
    model: String,
    ai_quota_pct: f32,
    token_pct: f32,
    tokens_k: i32,
    reset_in: String,
}

impl Default for QuotaConfig {
    fn default() -> Self {
        Self {
            model: "CODEX".to_string(),
            ai_quota_pct: 76.0,
            token_pct: 34.0,
            tokens_k: 148,
            reset_in: "3h 15m".to_string(),
        }
    }
}

#[derive(Clone, Default)]
struct Telemetry {
    cpu_u: f32,
    cpu_t: f32,
    cpu_c: f32,
    cpu_w: f32,
    gpu_u: f32,
    gpu_t: f32,
    gpu_v: f32,
    gpu_w: f32,
    ram_u: f32,
    ram_g: f32,
    ram_t: f32,
    ssd_u: f32,
    ssd_t: f32,
    ssd_r: f32,
    ssd_w: f32,
    fan: i32,
    net_dk: f32,
    net_uk: f32,
    bat: i32,
    ac: i32,
    src: String,
    cores: Vec<u8>,
}

struct SharedState {
    paused: AtomicBool,
    connected: AtomicBool,
    status_text: Mutex<String>,
    pending_cmds: Mutex<Vec<String>>,
    cfg: Mutex<DisplayConfig>,
    quota: Mutex<QuotaConfig>,
    last_telem: Mutex<Telemetry>,
    audio: Arc<Mutex<audio_fft::AudioState>>,
    media: Arc<Mutex<media_smtc::MediaState>>,
    flow: Arc<Mutex<flow_orca::FlowOrcaState>>,
    tray_hwnd: Mutex<usize>,
    photo_dir: PathBuf,
    quota_path: PathBuf,
    web_dir: PathBuf,
    port_name: String,
    baud_rate: u32,
}

static GLOBAL_STATE: OnceLock<Arc<SharedState>> = OnceLock::new();

fn state() -> &'static Arc<SharedState> {
    GLOBAL_STATE.get().expect("state initialized")
}

fn show_balloon(title: &str, msg: &str) {
    let hwnd_val = *state().tray_hwnd.lock().unwrap();
    if hwnd_val == 0 {
        return;
    }
    unsafe {
        let mut nid: NOTIFYICONDATAW = std::mem::zeroed();
        nid.cbSize = std::mem::size_of::<NOTIFYICONDATAW>() as u32;
        nid.hWnd = hwnd_val as HWND;
        nid.uID = 1;
        nid.uFlags = NIF_INFO;
        nid.dwInfoFlags = NIIF_INFO;
        copy_wide(&mut nid.szInfoTitle, title);
        copy_wide(&mut nid.szInfo, msg);
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }
}

fn update_tray_tip(tip: &str) {
    let hwnd_val = *state().tray_hwnd.lock().unwrap();
    if hwnd_val == 0 {
        return;
    }
    unsafe {
        let mut nid: NOTIFYICONDATAW = std::mem::zeroed();
        nid.cbSize = std::mem::size_of::<NOTIFYICONDATAW>() as u32;
        nid.hWnd = hwnd_val as HWND;
        nid.uID = 1;
        nid.uFlags = NIF_TIP;
        copy_wide(&mut nid.szTip, tip);
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }
}

// ============================================================================
// Serial Port (Safe CH340K Open — DTR=0, RTS=0)
// ============================================================================
struct WinSerial {
    handle: HANDLE,
}

impl WinSerial {
    fn open(port: &str, baud: u32) -> Option<Self> {
        let full = format!(r"\\.\{}", port);
        let w = to_wide(&full);
        unsafe {
            let h = CreateFileW(
                w.as_ptr(), GENERIC_READ | GENERIC_WRITE, 0,
                std::ptr::null_mut(), OPEN_EXISTING, 0, std::ptr::null_mut(),
            );
            if h == INVALID_HANDLE_VALUE || h.is_null() {
                return None;
            }
            let mut dcb: DCB = std::mem::zeroed();
            dcb.DCBlength = std::mem::size_of::<DCB>() as u32;
            if GetCommState(h, &mut dcb) == 0 {
                CloseHandle(h);
                return None;
            }
            dcb.BaudRate = baud;
            dcb.ByteSize = 8;
            dcb.Parity = 0;
            dcb.StopBits = 0;
            dcb.flags = 0x0001; // fBinary=1, DTR/RTS disabled
            if SetCommState(h, &dcb) == 0 {
                CloseHandle(h);
                return None;
            }
            let timeouts = COMMTIMEOUTS {
                ReadIntervalTimeout: u32::MAX,
                ReadTotalTimeoutMultiplier: 0,
                ReadTotalTimeoutConstant: 0,
                WriteTotalTimeoutMultiplier: 1,
                WriteTotalTimeoutConstant: 200,
            };
            SetCommTimeouts(h, &timeouts);
            PurgeComm(h, 0x000F);
            Some(Self { handle: h })
        }
    }

    fn write_all(&self, data: &[u8]) -> bool {
        let mut written: u32 = 0;
        unsafe {
            WriteFile(self.handle, data.as_ptr(), data.len() as u32, &mut written, std::ptr::null_mut()) != 0
                && written as usize == data.len()
        }
    }

    fn read_chunk(&self, buf: &mut [u8]) -> usize {
        let mut n: u32 = 0;
        unsafe {
            if ReadFile(self.handle, buf.as_mut_ptr(), buf.len() as u32, &mut n, std::ptr::null_mut()) != 0 {
                n as usize
            } else {
                0
            }
        }
    }
}

impl Drop for WinSerial {
    fn drop(&mut self) {
        unsafe {
            if !self.handle.is_null() && self.handle != INVALID_HANDLE_VALUE {
                CloseHandle(self.handle);
            }
        }
    }
}

// ============================================================================
// Telemetry Collectors: AIDA64 Shared Memory (with Intel iGPU!) + Win32 Fallback
// ============================================================================
fn parse_aida64_shm() -> Option<HashMap<String, String>> {
    for name in ["AIDA64_SensorValues", r"Global\AIDA64_SensorValues"] {
        let w = to_wide(name);
        unsafe {
            let h = OpenFileMappingW(FILE_MAP_READ, 0, w.as_ptr());
            if h.is_null() {
                continue;
            }
            let ptr = MapViewOfFile(h, FILE_MAP_READ, 0, 0, 0);
            if ptr.is_null() {
                CloseHandle(h);
                continue;
            }
            let mut len = 0usize;
            while len < 131072 && *ptr.add(len) != 0 {
                len += 1;
            }
            let bytes = std::slice::from_raw_parts(ptr, len);
            let text = String::from_utf8_lossy(bytes).into_owned();
            UnmapViewOfFile(ptr);
            CloseHandle(h);

            if text.is_empty() {
                continue;
            }
            let mut map = HashMap::new();
            let mut rest = text.as_str();
            while let Some(i_start) = rest.find("<id>") {
                rest = &rest[i_start + 4..];
                let Some(i_end) = rest.find("</id>") else { break };
                let id = &rest[..i_end];
                rest = &rest[i_end + 5..];
                let Some(v_start) = rest.find("<value>") else { break };
                rest = &rest[v_start + 7..];
                let Some(v_end) = rest.find("</value>") else { break };
                let val = &rest[..v_end];
                rest = &rest[v_end + 8..];
                map.insert(id.to_string(), val.to_string());
            }
            if !map.is_empty() {
                return Some(map);
            }
        }
    }
    None
}

fn pick_f32(kv: &HashMap<String, String>, keys: &[&str]) -> f32 {
    for k in keys {
        if let Some(v) = kv.get(*k) {
            if let Ok(n) = v.trim().replace(',', ".").parse::<f32>() {
                return n;
            }
        }
    }
    0.0
}

struct WinFallback {
    prev_cpu: Option<(u64, u64, u64)>,
    prev_net: Option<(Instant, u64, u64)>,
    last_nv: Instant,
    nv_ok: bool,
    nv_u: f32,
    nv_t: f32,
    nv_v: f32,
    nv_w: f32,
}

impl WinFallback {
    fn new() -> Self {
        Self {
            prev_cpu: None,
            prev_net: None,
            last_nv: Instant::now() - Duration::from_secs(10),
            nv_ok: true,
            nv_u: 0.0, nv_t: 0.0, nv_v: 0.0, nv_w: 0.0,
        }
    }

    fn read_cpu(&mut self) -> f32 {
        unsafe {
            let mut idle = FILETIME { dwLowDateTime: 0, dwHighDateTime: 0 };
            let mut kern = FILETIME { dwLowDateTime: 0, dwHighDateTime: 0 };
            let mut user = FILETIME { dwLowDateTime: 0, dwHighDateTime: 0 };
            if GetSystemTimes(&mut idle, &mut kern, &mut user) == 0 {
                return 0.0;
            }
            let to_u64 = |f: FILETIME| ((f.dwHighDateTime as u64) << 32) | (f.dwLowDateTime as u64);
            let cur = (to_u64(idle), to_u64(kern), to_u64(user));
            let res = if let Some(prev) = self.prev_cpu {
                let d_idle = cur.0.saturating_sub(prev.0);
                let d_tot = cur.1.saturating_sub(prev.1) + cur.2.saturating_sub(prev.2);
                if d_tot > 0 {
                    ((1.0 - (d_idle as f64 / d_tot as f64)) * 100.0).clamp(0.0, 100.0) as f32
                } else { 0.0 }
            } else { 0.0 };
            self.prev_cpu = Some(cur);
            res
        }
    }

    fn read_ram(&self) -> (f32, f32, f32) {
        unsafe {
            let mut ms: MEMORYSTATUSEX = std::mem::zeroed();
            ms.dwLength = std::mem::size_of::<MEMORYSTATUSEX>() as u32;
            if GlobalMemoryStatusEx(&mut ms) == 0 {
                return (0.0, 0.0, 32.0);
            }
            let tot = ms.ullTotalPhys as f32 / (1024.0 * 1024.0 * 1024.0);
            let used = (ms.ullTotalPhys.saturating_sub(ms.ullAvailPhys)) as f32 / (1024.0 * 1024.0 * 1024.0);
            (ms.dwMemoryLoad as f32, used, tot)
        }
    }

    fn read_battery(&self) -> (i32, i32) {
        unsafe {
            let mut st: SYSTEM_POWER_STATUS = std::mem::zeroed();
            if GetSystemPowerStatus(&mut st) == 0 {
                return (100, 1);
            }
            let pct = if st.BatteryLifePercent > 100 { 100 } else { st.BatteryLifePercent as i32 };
            let ac = if st.ACLineStatus != 0 { 1 } else { 0 };
            (pct, ac)
        }
    }

    fn read_c_drive_pct(&self) -> f32 {
        let w = to_wide("C:\\");
        let (mut avail, mut tot, mut free) = (0u64, 0u64, 0u64);
        unsafe {
            if GetDiskFreeSpaceExW(w.as_ptr(), &mut avail, &mut tot, &mut free) != 0 && tot > 0 {
                return ((tot.saturating_sub(free)) as f64 * 100.0 / tot as f64) as f32;
            }
        }
        0.0
    }

    fn read_net_kbs(&mut self) -> (f32, f32) {
        let mut sz: u32 = 0;
        unsafe {
            GetIfTable(std::ptr::null_mut(), &mut sz, 0);
            if sz < 4 || sz > 2_000_000 { return (0.0, 0.0); }
            let mut buf = vec![0u8; sz as usize];
            if GetIfTable(buf.as_mut_ptr(), &mut sz, 0) != 0 { return (0.0, 0.0); }
            let num = u32::from_ne_bytes([buf[0], buf[1], buf[2], buf[3]]) as usize;
            let row_sz = std::mem::size_of::<MIB_IFROW>();
            let mut in_tot: u64 = 0;
            let mut out_tot: u64 = 0;
            for i in 0..num {
                let off = 4 + i * row_sz;
                if off + row_sz > buf.len() { break; }
                let row = &*(buf.as_ptr().add(off) as *const MIB_IFROW);
                if row.dwType == 24 || row.dwType == 131 { continue; }
                in_tot = in_tot.wrapping_add(row.dwInOctets as u64);
                out_tot = out_tot.wrapping_add(row.dwOutOctets as u64);
            }
            let now = Instant::now();
            let res = if let Some((pt, pin, pout)) = self.prev_net {
                let dt = now.duration_since(pt).as_secs_f64();
                if dt > 0.05 {
                    let din = in_tot.wrapping_sub(pin) as f64;
                    let dout = out_tot.wrapping_sub(pout) as f64;
                    let dl = if din < 500_000_000.0 { (din / 1024.0 / dt) as f32 } else { 0.0 };
                    let ul = if dout < 500_000_000.0 { (dout / 1024.0 / dt) as f32 } else { 0.0 };
                    (dl.max(0.0), ul.max(0.0))
                } else { (0.0, 0.0) }
            } else { (0.0, 0.0) };
            self.prev_net = Some((now, in_tot, out_tot));
            res
        }
    }

    fn poll_nvidia(&mut self) {
        if !self.nv_ok || self.last_nv.elapsed() < Duration::from_secs(2) { return; }
        self.last_nv = Instant::now();
        let out = Command::new("nvidia-smi")
            .args(["--query-gpu=utilization.gpu,temperature.gpu,memory.used,memory.total,power.draw", "--format=csv,noheader,nounits"])
            .creation_flags(CREATE_NO_WINDOW)
            .output();
        match out {
            Ok(o) if o.status.success() => {
                let s = String::from_utf8_lossy(&o.stdout);
                if let Some(first) = s.lines().next() {
                    let parts: Vec<&str> = first.split(',').map(|x| x.trim()).collect();
                    if parts.len() >= 5 {
                        self.nv_u = parts[0].parse().unwrap_or(0.0);
                        self.nv_t = parts[1].parse().unwrap_or(0.0);
                        let mu: f32 = parts[2].parse().unwrap_or(0.0);
                        let mt: f32 = parts[3].parse::<f32>().unwrap_or(1.0).max(1.0);
                        self.nv_v = (mu / mt) * 100.0;
                        self.nv_w = parts[4].parse().unwrap_or(0.0);
                    }
                }
            }
            _ => { self.nv_ok = false; }
        }
    }

    fn collect(&mut self) -> Telemetry {
        let (bat, ac) = self.read_battery();
        let (win_dl, win_ul) = self.read_net_kbs();
        let c_pct = self.read_c_drive_pct();

        if let Some(kv) = parse_aida64_shm() {
            let mut aida_dl = 0.0f32;
            let mut aida_ul = 0.0f32;
            for (k, v) in &kv {
                if k.starts_with("SNIC") && k.ends_with("DLRATE") {
                    if let Ok(n) = v.trim().replace(',', ".").parse::<f32>() { aida_dl += n.max(0.0); }
                } else if k.starts_with("SNIC") && k.ends_with("ULRATE") {
                    if let Ok(n) = v.trim().replace(',', ".").parse::<f32>() { aida_ul += n.max(0.0); }
                }
            }
            let net_dk = if aida_dl > 0.05 { aida_dl } else { win_dl };
            let net_uk = if aida_ul > 0.05 { aida_ul } else { win_ul };

            let mut cores = Vec::with_capacity(12);
            for i in 1..=12 {
                if let Some(v) = kv.get(&format!("SCPU{}UTI", i)) {
                    if let Ok(n) = v.trim().parse::<f32>() { cores.push(n.clamp(0.0, 100.0) as u8); }
                }
            }

            let used_mb = pick_f32(&kv, &["SUSEDMEM"]);
            let free_mb = pick_f32(&kv, &["SFREEMEM"]);
            let (ram_g, ram_t) = if used_mb + free_mb > 0.0 {
                (used_mb / 1024.0, (used_mb + free_mb) / 1024.0)
            } else {
                let (_, g, t) = self.read_ram();
                (g, t)
            };

            // Dedicated GPU OR Intel Integrated GPU (TCPUGTC / PCPUGTC / SGPU1CLK / SGPU1USEDDYMEM)
            let mut gpu_u = pick_f32(&kv, &["SGPU1UTI"]);
            let mut gpu_t = pick_f32(&kv, &["TGPU1DIO", "TGPU1", "TGPU1HOT", "TCPUGTC"]);
            let mut gpu_w = pick_f32(&kv, &["PGPU1", "PGPU1TDP", "PCPUGTC"]);
            let mut gpu_v = pick_f32(&kv, &["SGPU1MEMUTI"]);
            if gpu_u <= 0.0 {
                self.poll_nvidia();
                if self.nv_ok && (self.nv_u > 0.0 || self.nv_t > 0.0) {
                    gpu_u = self.nv_u; gpu_t = self.nv_t; gpu_v = self.nv_v; gpu_w = self.nv_w;
                } else {
                    // Intel iGPU fallback: estimate activity from iGPU clock (350..1200 MHz)
                    let clk = pick_f32(&kv, &["SGPU1CLK"]);
                    if clk > 0.0 {
                        gpu_u = ((clk / 1200.0) * 100.0).clamp(5.0, 100.0);
                    }
                    let dyn_mb = pick_f32(&kv, &["SGPU1USEDDYMEM"]);
                    if gpu_v <= 0.0 && dyn_mb > 0.0 {
                        gpu_v = (dyn_mb / 8192.0 * 100.0).clamp(1.0, 100.0);
                    }
                }
            }

            let ssd_u = { let a = pick_f32(&kv, &["SDRVCUTI"]); if a > 0.0 { a } else { c_pct } };

            return Telemetry {
                cpu_u: pick_f32(&kv, &["SCPUUTI"]),
                cpu_t: pick_f32(&kv, &["TCPUPKG", "TCPUIAC", "TCC-1-1", "TCPU"]),
                cpu_c: pick_f32(&kv, &["SCPUCLK"]),
                cpu_w: pick_f32(&kv, &["PCPUPKG", "PCPU"]),
                gpu_u, gpu_t, gpu_v, gpu_w,
                ram_u: pick_f32(&kv, &["SMEMUTI"]),
                ram_g, ram_t,
                ssd_u,
                ssd_t: pick_f32(&kv, &["THDD1", "THDD2"]),
                ssd_r: pick_f32(&kv, &["SDSK1READSPD"]),
                ssd_w: pick_f32(&kv, &["SDSK1WRITESPD"]),
                fan: pick_f32(&kv, &["FCPU", "FCHA1", "FGPU1"]) as i32,
                net_dk, net_uk, bat, ac,
                src: "AIDA64".to_string(),
                cores,
            };
        }

        let cpu_u = self.read_cpu();
        let (ram_u, ram_g, ram_t) = self.read_ram();
        self.poll_nvidia();
        Telemetry {
            cpu_u, cpu_t: 0.0, cpu_c: 0.0, cpu_w: 0.0,
            gpu_u: self.nv_u, gpu_t: self.nv_t, gpu_v: self.nv_v, gpu_w: self.nv_w,
            ram_u, ram_g, ram_t, ssd_u: c_pct, ssd_t: 0.0, ssd_r: 0.0, ssd_w: 0.0,
            fan: 0, net_dk: win_dl, net_uk: win_ul, bat, ac,
            src: if self.nv_ok { "WIN+GPU".to_string() } else { "WIN".to_string() },
            cores: Vec::new(),
        }
    }
}

fn json_str_val<'a>(s: &'a str, key: &str) -> Option<&'a str> {
    let pat = format!("\"{}\":", key);
    let idx = s.find(&pat)?;
    let rest = s[idx + pat.len()..].trim_start();
    let rest = rest.strip_prefix('"')?;
    let end = rest.find('"')?;
    Some(&rest[..end])
}

fn json_num_val(s: &str, key: &str) -> Option<f32> {
    let pat = format!("\"{}\":", key);
    let idx = s.find(&pat)?;
    let rest = s[idx + pat.len()..].trim_start();
    let end = rest.find(|c: char| !(c.is_ascii_digit() || c == '.' || c == '-')).unwrap_or(rest.len());
    rest[..end].parse::<f32>().ok()
}

fn json_bool_val(s: &str, key: &str) -> Option<bool> {
    let pat = format!("\"{}\":", key);
    let idx = s.find(&pat)?;
    let rest = s[idx + pat.len()..].trim_start();
    if rest.starts_with("true") || rest.starts_with('1') { Some(true) }
    else if rest.starts_with("false") || rest.starts_with('0') { Some(false) }
    else { None }
}

fn load_quota_file(path: &Path) -> QuotaConfig {
    let mut q = QuotaConfig::default();
    if let Ok(raw) = fs::read_to_string(path) {
        if let Some(v) = json_num_val(&raw, "ai_quota_pct") { q.ai_quota_pct = v; }
        if let Some(v) = json_num_val(&raw, "token_pct") { q.token_pct = v; }
        if let Some(v) = json_num_val(&raw, "tokens_k") { q.tokens_k = v as i32; }
        if let Some(s) = json_str_val(&raw, "model") { q.model = s.to_string(); }
        if let Some(s) = json_str_val(&raw, "reset_in") { q.reset_in = s.to_string(); }
    }
    q
}

fn save_quota_file(path: &Path, q: &QuotaConfig) {
    let s = format!(
        "{{\n  \"model\": \"{}\",\n  \"ai_quota_pct\": {:.1},\n  \"token_pct\": {:.1},\n  \"tokens_k\": {},\n  \"reset_in\": \"{}\"\n}}\n",
        json_escape(&q.model), q.ai_quota_pct, q.token_pct, q.tokens_k, json_escape(&q.reset_in)
    );
    let _ = fs::write(path, s);
}

fn save_photo_bytes(dir: &Path, seq: u32, jpg: &[u8]) -> Option<PathBuf> {
    let _ = fs::create_dir_all(dir);
    let secs = SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default().as_secs();
    let fname = dir.join(format!("IMG_{}_{:03}.jpg", secs, seq));
    fs::write(&fname, jpg).ok()?;
    Some(fname)
}

fn push_cmd(json_line: &str) {
    state().pending_cmds.lock().unwrap().push(format!("{}\n", json_line));
}

fn push_full_config(c: &DisplayConfig) {
    let cmd = format!(
        "{{\"set_mode\":{},\"set_style\":{},\"auto_rot\":{},\"rot_inv\":{},\"bright\":{},\"show_cores\":{},\"show_net\":{},\"show_ssd\":{},\"orca_auto\":{},\"sit_lim\":{},\"title\":\"{}\",\"dnd\":\"{}\",\"dnd_lbl\":\"{}\",\"dnd_sub\":\"{}\"}}",
        c.mode, c.style,
        if c.auto_rot { 1 } else { 0 },
        if c.rot_inv { 1 } else { 0 },
        c.bright,
        if c.show_cores { 1 } else { 0 },
        if c.show_net { 1 } else { 0 },
        if c.show_ssd { 1 } else { 0 },
        if c.orca_auto { 1 } else { 0 },
        c.sit_limit_min,
        json_escape(&c.title),
        json_escape(&c.dnd),
        json_escape(&c.dnd_lbl),
        json_escape(&c.dnd_sub),
    );
    push_cmd(&cmd);
    if !c.auto_rot {
        push_cmd(&format!("{{\"set_rot\":{}}}", c.rot));
    }
}

// ============================================================================
// Built-in Lightweight HTTP + CORS API Server (http://127.0.0.1:8788)
// ============================================================================
fn http_reply(stream: &mut TcpStream, status: &str, content_type: &str, body: &[u8]) {
    let hdr = format!(
        "HTTP/1.1 {}\r\nContent-Type: {}\r\nContent-Length: {}\r\nAccess-Control-Allow-Origin: *\r\nAccess-Control-Allow-Methods: GET, POST, OPTIONS\r\nAccess-Control-Allow-Headers: Content-Type\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
        status, content_type, body.len()
    );
    let _ = stream.write_all(hdr.as_bytes());
    let _ = stream.write_all(body);
}

fn build_status_json(st: &SharedState) -> String {
    let t = st.last_telem.lock().unwrap().clone();
    let c = st.cfg.lock().unwrap().clone();
    let q = st.quota.lock().unwrap().clone();
    let m = st.media.lock().unwrap().clone();
    let f = st.flow.lock().unwrap().clone();
    let a = st.audio.lock().unwrap().clone();
    let status_txt = st.status_text.lock().unwrap().clone();

    let cores_s: Vec<String> = t.cores.iter().map(|v| v.to_string()).collect();
    let bands_s: Vec<String> = a.bands.iter().map(|v| v.to_string()).collect();

    let mut photos = Vec::new();
    if let Ok(rd) = fs::read_dir(&st.photo_dir) {
        let mut entries: Vec<(u64, String, u64)> = rd
            .flatten()
            .filter_map(|e| {
                let name = e.file_name().to_string_lossy().into_owned();
                if !name.to_lowercase().ends_with(".jpg") { return None; }
                let meta = e.metadata().ok()?;
                let mtime = meta.modified().ok()?.duration_since(UNIX_EPOCH).ok()?.as_secs();
                Some((mtime, name, meta.len()))
            })
            .collect();
        entries.sort_by(|a, b| b.0.cmp(&a.0));
        for (_, name, sz) in entries.into_iter().take(24) {
            photos.push(format!("{{\"name\":\"{}\",\"size\":{}}}", json_escape(&name), sz));
        }
    }

    format!(
        "{{\"connected\":{},\"paused\":{},\"port\":\"{}\",\"status\":\"{}\",\"telemetry\":{{\"src\":\"{}\",\"cpu_u\":{:.1},\"cpu_t\":{:.1},\"cpu_c\":{:.0},\"cpu_w\":{:.1},\"gpu_u\":{:.1},\"gpu_t\":{:.1},\"gpu_v\":{:.1},\"gpu_w\":{:.1},\"ram_u\":{:.1},\"ram_g\":{:.1},\"ram_t\":{:.1},\"ssd_u\":{:.1},\"ssd_t\":{:.1},\"ssd_r\":{:.1},\"ssd_w\":{:.1},\"fan\":{},\"net_dk\":{:.1},\"net_uk\":{:.1},\"bat\":{},\"ac\":{},\"cores\":[{}]}},\"config\":{{\"mode\":{},\"style\":{},\"auto_rot\":{},\"rot_inv\":{},\"rot\":{},\"bright\":{},\"show_cores\":{},\"show_net\":{},\"show_ssd\":{},\"title\":\"{}\",\"dnd\":\"{}\",\"dnd_lbl\":\"{}\",\"dnd_sub\":\"{}\"}},\"quota\":{{\"model\":\"{}\",\"ai_quota_pct\":{:.1},\"token_pct\":{:.1},\"tokens_k\":{},\"reset_in\":\"{}\"}},\"photos\":[{}]}}",
        st.connected.load(Ordering::Relaxed),
        st.paused.load(Ordering::Relaxed),
        json_escape(&st.port_name),
        json_escape(&status_txt),
        json_escape(&t.src),
        t.cpu_u, t.cpu_t, t.cpu_c, t.cpu_w,
        t.gpu_u, t.gpu_t, t.gpu_v, t.gpu_w,
        t.ram_u, t.ram_g, t.ram_t,
        t.ssd_u, t.ssd_t, t.ssd_r, t.ssd_w,
        t.fan, t.net_dk, t.net_uk, t.bat, t.ac,
        cores_s.join(","),
        c.mode, c.style, c.auto_rot, c.rot_inv, c.rot, c.bright,
        c.show_cores, c.show_net, c.show_ssd,
        json_escape(&c.title), json_escape(&c.dnd), json_escape(&c.dnd_lbl), json_escape(&c.dnd_sub),
        json_escape(&q.model), q.ai_quota_pct, q.token_pct, q.tokens_k, json_escape(&q.reset_in),
        photos.join(",")
    )
    .trim_end_matches('}')
    .to_string()
        + &format!(
            ",\"orca_auto\":{},\"orca_poll_sec\":{},\"sit_limit_min\":{},\"media\":{{\"active\":{},\"playing\":{},\"title\":\"{}\",\"artist\":\"{}\",\"lyric\":\"{}\",\"pos\":{},\"dur\":{},\"cover_png\":\"{}\",\"bands\":[{}]}},\"flow\":{{\"kpm\":{},\"kpm_peak\":{},\"keys_today\":{},\"sit_min\":{},\"sit_limit_min\":{},\"sit_alert\":{},\"orca_online\":{},\"orca_running\":{},\"orca_waiting\":{},\"orca_done\":{},\"orca_error\":{},\"orca_poll_sec\":{},\"orca_agent\":\"{}\",\"orca_workspace\":\"{}\"}}}}",
            c.orca_auto, c.orca_poll_sec, c.sit_limit_min,
            m.active, m.playing, json_escape(&m.title), json_escape(&m.artist), json_escape(&m.current_lyric),
            m.pos_sec, m.dur_sec, m.cover_png_b64, bands_s.join(","),
            f.kpm, f.kpm_peak, f.keys_today, f.sit_min, f.sit_limit_min, f.sit_alert,
            f.orca_online, f.orca_running, f.orca_waiting, f.orca_done, f.orca_error, f.orca_poll_sec, json_escape(&f.orca_agent), json_escape(&f.orca_workspace)
        )
}

fn handle_http_client(mut stream: TcpStream, st: Arc<SharedState>) {
    let _ = stream.set_read_timeout(Some(Duration::from_secs(2)));
    let mut buf = vec![0u8; 16384];
    let n = match stream.read(&mut buf) {
        Ok(n) if n > 0 => n,
        _ => return,
    };
    let req = String::from_utf8_lossy(&buf[..n]);
    let mut lines = req.lines();
    let first = lines.next().unwrap_or("");
    let mut parts = first.split_whitespace();
    let method = parts.next().unwrap_or("GET");
    let raw_path = parts.next().unwrap_or("/");
    let path = raw_path.split('?').next().unwrap_or("/");

    if method == "OPTIONS" {
        http_reply(&mut stream, "204 No Content", "text/plain", b"");
        return;
    }

    let body = req.split("\r\n\r\n").nth(1).unwrap_or("");

    if method == "GET" && path == "/api/status" {
        let j = build_status_json(&st);
        http_reply(&mut stream, "200 OK", "application/json; charset=utf-8", j.as_bytes());
        return;
    }

    if method == "POST" && path == "/api/config" {
        let mut c = st.cfg.lock().unwrap();
        if let Some(v) = json_num_val(body, "mode") { c.mode = (v as u8).min(7); }
        if let Some(v) = json_num_val(body, "style") { c.style = (v as u8).min(1); }
        if let Some(v) = json_bool_val(body, "auto_rot") { c.auto_rot = v; }
        if let Some(v) = json_bool_val(body, "rot_inv") { c.rot_inv = v; }
        if let Some(v) = json_num_val(body, "rot") { c.rot = (v as u8).min(3); }
        if let Some(v) = json_num_val(body, "bright") { c.bright = (v as u8).clamp(5, 100); }
        if let Some(v) = json_bool_val(body, "show_cores") { c.show_cores = v; }
        if let Some(v) = json_bool_val(body, "show_net") { c.show_net = v; }
        if let Some(v) = json_bool_val(body, "show_ssd") { c.show_ssd = v; }
        if let Some(v) = json_bool_val(body, "orca_auto") { c.orca_auto = v; }
        if let Some(v) = json_num_val(body, "orca_poll_sec") {
            let sec = if v <= 0.0 { 0 } else { (v as i32).clamp(5, 120) };
            c.orca_poll_sec = sec;
            flow_orca::set_orca_poll_sec(sec);
        }
        if let Some(v) = json_num_val(body, "sit_limit_min") {
            let lim = (v as i32).clamp(5, 180);
            c.sit_limit_min = lim;
            st.flow.lock().unwrap().sit_limit_min = lim;
        }
        if let Some(s) = json_str_val(body, "title") { c.title = s.chars().take(16).collect(); }
        if let Some(s) = json_str_val(body, "dnd") { c.dnd = s.to_uppercase(); }
        if let Some(s) = json_str_val(body, "dnd_lbl") { c.dnd_lbl = s.chars().take(19).collect(); }
        if let Some(s) = json_str_val(body, "dnd_sub") { c.dnd_sub = s.chars().take(23).collect(); }
        flow_orca::set_orca_mode_hint(c.mode, c.orca_auto);
        let snap = c.clone();
        drop(c);
        push_full_config(&snap);
        http_reply(&mut stream, "200 OK", "application/json", b"{\"ok\":true}");
        return;
    }

    if method == "POST" && path == "/api/quota" {
        let mut q = st.quota.lock().unwrap();
        if let Some(s) = json_str_val(body, "model") { q.model = s.chars().take(15).collect(); }
        if let Some(v) = json_num_val(body, "ai_quota_pct") { q.ai_quota_pct = v.clamp(0.0, 100.0); }
        if let Some(v) = json_num_val(body, "token_pct") { q.token_pct = v.clamp(0.0, 100.0); }
        if let Some(v) = json_num_val(body, "tokens_k") { q.tokens_k = v.max(0.0) as i32; }
        if let Some(s) = json_str_val(body, "reset_in") { q.reset_in = s.chars().take(15).collect(); }
        let snap = q.clone();
        drop(q);
        save_quota_file(&st.quota_path, &snap);
        http_reply(&mut stream, "200 OK", "application/json", b"{\"ok\":true}");
        return;
    }

    if method == "POST" && path == "/api/cmd" {
        if let Some(act) = json_str_val(body, "action") {
            match act {
                "pause" => st.paused.store(true, Ordering::Relaxed),
                "resume" => st.paused.store(false, Ordering::Relaxed),
                "shutter" => push_cmd("{\"shutter\":1}"),
                "media_prev" => media_smtc::send_media_key("prev"),
                "media_play" => media_smtc::send_media_key("play"),
                "media_next" => media_smtc::send_media_key("next"),
                "sit_reset" => flow_orca::trigger_sit_reset(),
                "orca_refresh" => flow_orca::trigger_orca_refresh(),
                "start_aida64" => shell_open(r"E:\AIDA64 Extreme\aida64.exe"),
                "open_photos" => {
                    let _ = fs::create_dir_all(&st.photo_dir);
                    shell_open(&st.photo_dir.to_string_lossy());
                }
                _ => {}
            }
        }
        http_reply(&mut stream, "200 OK", "application/json", b"{\"ok\":true}");
        return;
    }

    if method == "GET" && path.starts_with("/api/photos/") {
        let name = &path["/api/photos/".len()..];
        if !name.contains("..") && !name.contains('/') && !name.contains('\\') {
            let p = st.photo_dir.join(name);
            if let Ok(bytes) = fs::read(&p) {
                http_reply(&mut stream, "200 OK", "image/jpeg", &bytes);
                return;
            }
        }
        http_reply(&mut stream, "404 Not Found", "text/plain", b"not found");
        return;
    }

    // Serve static frontend from web_dir (e.g. C:\0_ycy_code\1_self\esp32-desk-web\public)
    if method == "GET" {
        let rel = if path == "/" { "index.html" } else { path.trim_start_matches('/') };
        if !rel.contains("..") {
            let fpath = st.web_dir.join(rel);
            if let Ok(bytes) = fs::read(&fpath) {
                let ctype = if rel.ends_with(".html") { "text/html; charset=utf-8" }
                    else if rel.ends_with(".js") { "application/javascript; charset=utf-8" }
                    else if rel.ends_with(".css") { "text/css; charset=utf-8" }
                    else if rel.ends_with(".json") { "application/json; charset=utf-8" }
                    else if rel.ends_with(".svg") { "image/svg+xml" }
                    else { "application/octet-stream" };
                http_reply(&mut stream, "200 OK", ctype, &bytes);
                return;
            }
        }
    }

    http_reply(&mut stream, "404 Not Found", "text/plain; charset=utf-8", b"ESP32-MSP Daemon API OK. Frontend index.html not found.");
}

fn run_http_server(st: Arc<SharedState>) {
    let Ok(listener) = TcpListener::bind(HTTP_ADDR) else { return };
    for stream in listener.incoming().flatten() {
        let st_c = st.clone();
        thread::spawn(move || handle_http_client(stream, st_c));
    }
}

// ============================================================================
// Background Serial Worker Thread
// ============================================================================
fn run_serial_worker(st: Arc<SharedState>) {
    let mut fb = WinFallback::new();
    let mut rx_buf = Vec::<u8>::with_capacity(2048);
    let mut photo_b64 = String::new();
    let mut photo_active = false;
    let mut photo_seq: u32 = 0;

    loop {
        if st.paused.load(Ordering::Relaxed) {
            st.connected.store(false, Ordering::Relaxed);
            *st.status_text.lock().unwrap() = format!("{} 已暂停 (可烧录)", st.port_name);
            update_tray_tip(&format!("ESP32-S3: {} 已暂停(可烧录)", st.port_name));
            thread::sleep(Duration::from_millis(250));
            continue;
        }

        let Some(ser) = WinSerial::open(&st.port_name, st.baud_rate) else {
            st.connected.store(false, Ordering::Relaxed);
            *st.status_text.lock().unwrap() = format!("等待连接 {}...", st.port_name);
            update_tray_tip(&format!("ESP32-S3: 等待 {} 连接...", st.port_name));
            // Still update telemetry so Web Console shows live AIDA64 even without board plugged in
            let t = fb.collect();
            *st.last_telem.lock().unwrap() = t;
            thread::sleep(Duration::from_secs(1));
            continue;
        };

        st.connected.store(true, Ordering::Relaxed);
        let mut last_tx = Instant::now() - Duration::from_secs(1);
        let mut last_fft_tx = Instant::now() - Duration::from_secs(1);
        let mut last_qreload = Instant::now() - Duration::from_secs(5);
        let mut sent_cover_ver: u64 = 0;
        let mut sent_title_ver: u64 = 0;
        let mut sent_lyric_ver: u64 = 0;
        let mut sent_orca_ws_ver: u64 = 0;
        let mut tmp = [0u8; 1024];

        while !st.paused.load(Ordering::Relaxed) {
            let n = ser.read_chunk(&mut tmp);
            if n > 0 {
                rx_buf.extend_from_slice(&tmp[..n]);
                while let Some(pos) = rx_buf.iter().position(|&b| b == b'\n') {
                    let line_bytes: Vec<u8> = rx_buf.drain(..=pos).collect();
                    let line = String::from_utf8_lossy(&line_bytes).trim().to_string();
                    if line.starts_with('{') {
                        if let Some(ev) = json_str_val(&line, "event") {
                            match ev {
                                "mode" => {
                                    if let Some(m) = json_num_val(&line, "mode") {
                                        let mut c = st.cfg.lock().unwrap();
                                        c.mode = m as u8;
                                        flow_orca::set_orca_mode_hint(c.mode, c.orca_auto);
                                    }
                                }
                                "style" => {
                                    if let Some(s) = json_num_val(&line, "style") {
                                        st.cfg.lock().unwrap().style = s as u8;
                                    }
                                }
                                "rot" => {
                                    if let Some(r) = json_num_val(&line, "rot") {
                                        st.cfg.lock().unwrap().rot = r as u8;
                                    }
                                }
                                "dnd" => {
                                    if let Some(s) = json_str_val(&line, "state") {
                                        let mut c = st.cfg.lock().unwrap();
                                        c.dnd = s.to_string();
                                        c.orca_auto = false;
                                    }
                                }
                                "media" => {
                                    if let Some(cmd) = json_str_val(&line, "cmd") {
                                        media_smtc::send_media_key(cmd);
                                    }
                                }
                                "sit_reset" => {
                                    flow_orca::trigger_sit_reset();
                                }
                                "orca_refresh" => {
                                    flow_orca::trigger_orca_refresh();
                                }
                                "photo_begin" => {
                                    photo_b64.clear();
                                    photo_active = true;
                                    photo_seq = json_num_val(&line, "seq").unwrap_or(0.0) as u32;
                                }
                                "photo_chunk" if photo_active => {
                                    if let Some(d) = json_str_val(&line, "d") {
                                        photo_b64.push_str(d);
                                    }
                                }
                                "photo_end" if photo_active => {
                                    photo_active = false;
                                    let jpg = base64_decode(&photo_b64);
                                    photo_b64.clear();
                                    if jpg.len() > 100 {
                                        if let Some(saved) = save_photo_bytes(&st.photo_dir, photo_seq, &jpg) {
                                            let name = saved.file_name().unwrap_or_default().to_string_lossy();
                                            show_balloon("ESP32-S3 拍照已保存", &format!("{} ({} KB)", name, jpg.len() / 1024));
                                        }
                                    }
                                }
                                _ => {}
                            }
                        }
                    }
                }
            }

            let cmds: Vec<String> = {
                let mut q = st.pending_cmds.lock().unwrap();
                std::mem::take(&mut *q)
            };
            let mut io_ok = true;
            for c in cmds {
                if !ser.write_all(c.as_bytes()) { io_ok = false; break; }
            }
            if !io_ok { break; }

            if last_qreload.elapsed() >= Duration::from_secs(2) {
                last_qreload = Instant::now();
                let qf = load_quota_file(&st.quota_path);
                *st.quota.lock().unwrap() = qf;
            }

            // Fast-path FFT stream (~16 FPS) while audio active or in Music mode (Mode 5)
            if !photo_active && last_fft_tx.elapsed() >= Duration::from_millis(60) {
                last_fft_tx = Instant::now();
                let a = st.audio.lock().unwrap().clone();
                if a.active || st.cfg.lock().unwrap().mode == 5 {
                    let bs: Vec<String> = a.bands.iter().map(|v| v.to_string()).collect();
                    let fft_line = format!("{{\"fft\":[{}]}}\n", bs.join(","));
                    if !ser.write_all(fft_line.as_bytes()) { break; }
                }
            }

            // Send CJK title/lyric/Orca-workspace bitmaps & 64x64 album cover ONLY when version changes
            if !photo_active {
                let f_ws = {
                    let f = st.flow.lock().unwrap();
                    if f.ws_ver != sent_orca_ws_ver {
                        Some((f.ws_ver, f.ws_bmp))
                    } else {
                        None
                    }
                };
                if let Some((ver, bmp_opt)) = f_ws {
                    sent_orca_ws_ver = ver;
                    if let Some(wb) = bmp_opt {
                        let line = format!("{{\"b_orca_ws\":\"{}\"}}\n", media_smtc::base64_encode(&wb));
                        if !ser.write_all(line.as_bytes()) { break; }
                    }
                }
                let m = st.media.lock().unwrap().clone();
                if m.title_ver != sent_title_ver {
                    sent_title_ver = m.title_ver;
                    if let Some(tb) = m.title_bmp {
                        let line = format!("{{\"b_title\":\"{}\"}}\n", media_smtc::base64_encode(&tb));
                        if !ser.write_all(line.as_bytes()) { break; }
                    }
                }
                if m.lyric_ver != sent_lyric_ver {
                    sent_lyric_ver = m.lyric_ver;
                    let b64 = m.lyric_bmp.map(|lb| media_smtc::base64_encode(&lb)).unwrap_or_default();
                    let line = format!("{{\"b_lyric\":\"{}\"}}\n", b64);
                    if !ser.write_all(line.as_bytes()) { break; }
                }
                if m.cover_ver != sent_cover_ver {
                    sent_cover_ver = m.cover_ver;
                    if let Some(rgb) = m.cover_rgb565 {
                        if rgb.len() == 8192 {
                            let mut ok = true;
                            for i in 0..16 {
                                let chunk = &rgb[i * 512..(i + 1) * 512];
                                let line = format!("{{\"cov_i\":{},\"d\":\"{}\"}}\n", i, media_smtc::base64_encode(chunk));
                                if !ser.write_all(line.as_bytes()) { ok = false; break; }
                                thread::sleep(Duration::from_millis(4));
                            }
                            if !ok { break; }
                        }
                    } else {
                        let _ = ser.write_all(b"{\"cov_i\":-1}\n");
                    }
                }
            }

            if !photo_active && last_tx.elapsed() >= Duration::from_millis(500) {
                last_tx = Instant::now();
                let t = fb.collect();
                *st.last_telem.lock().unwrap() = t.clone();
                let q = st.quota.lock().unwrap().clone();
                let m = st.media.lock().unwrap().clone();
                let f = st.flow.lock().unwrap().clone();

                let cores_json = if t.cores.is_empty() {
                    String::new()
                } else {
                    let s: Vec<String> = t.cores.iter().map(|v| v.to_string()).collect();
                    format!(",\"c\":[{}]", s.join(","))
                };

                let m_t_ascii: String = m.title.chars().filter(|c| c.is_ascii_graphic() || *c == ' ').take(28).collect();
                let m_a_ascii: String = m.artist.chars().filter(|c| c.is_ascii_graphic() || *c == ' ').take(24).collect();

                let payload = format!(
                    "{{\"cpu_u\":{:.1},\"cpu_t\":{:.1},\"cpu_c\":{:.0},\"cpu_w\":{:.1},\"gpu_u\":{:.1},\"gpu_t\":{:.1},\"gpu_v\":{:.1},\"gpu_w\":{:.1},\"ram_u\":{:.1},\"ram_g\":{:.1},\"ram_t\":{:.1},\"ssd_u\":{:.1},\"ssd_t\":{:.1},\"ssd_r\":{:.1},\"ssd_w\":{:.1},\"fan\":{},\"net_dk\":{:.1},\"net_uk\":{:.1},\"bat\":{},\"ac\":{},\"src\":\"{}\"{},\"ai_q\":{:.1},\"tok_p\":{:.1},\"tok_k\":{},\"model\":\"{}\",\"reset\":\"{}\",\"m_st\":{},\"m_pos\":{},\"m_dur\":{},\"m_t\":\"{}\",\"m_a\":\"{}\",\"kpm\":{},\"k_day\":{},\"sit_m\":{},\"sit_lim\":{},\"sit_al\":{},\"orca_on\":{},\"orca_r\":{},\"orca_w\":{},\"orca_d\":{},\"orca_e\":{},\"orca_int\":{},\"orca_ag\":\"{}\",\"orca_ws\":\"{}\"}}\n",
                    t.cpu_u, t.cpu_t, t.cpu_c, t.cpu_w,
                    t.gpu_u, t.gpu_t, t.gpu_v, t.gpu_w,
                    t.ram_u, t.ram_g, t.ram_t,
                    t.ssd_u, t.ssd_t, t.ssd_r, t.ssd_w,
                    t.fan, t.net_dk, t.net_uk, t.bat, t.ac, t.src,
                    cores_json,
                    q.ai_quota_pct, q.token_pct, q.tokens_k, json_escape(&q.model), json_escape(&q.reset_in),
                    if m.active { if m.playing { 1 } else { 0 } } else { -1 },
                    m.pos_sec, m.dur_sec,
                    json_escape(if m_t_ascii.is_empty() { "NOW PLAYING" } else { &m_t_ascii }),
                    json_escape(if m_a_ascii.is_empty() { "MEDIA" } else { &m_a_ascii }),
                    f.kpm, f.keys_today, f.sit_min, f.sit_limit_min, if f.sit_alert { 1 } else { 0 },
                    if f.orca_online { 1 } else { 0 }, f.orca_running, f.orca_waiting, f.orca_done, f.orca_error, f.orca_poll_sec,
                    json_escape(&f.orca_agent), json_escape(&f.orca_workspace_ascii)
                );
                if !ser.write_all(payload.as_bytes()) { break; }
                let st_line = format!("{} 已连接 ({})", st.port_name, t.src);
                *st.status_text.lock().unwrap() = st_line.clone();
                update_tray_tip(&format!("DeskPulse: {}", st_line));
            }

            thread::sleep(Duration::from_millis(15));
        }
    }
}

// ============================================================================
// Win32 System Tray Window Procedure
// ============================================================================
fn shell_open(target: &str) {
    let op = to_wide("open");
    let f = to_wide(target);
    unsafe {
        ShellExecuteW(std::ptr::null_mut(), op.as_ptr(), f.as_ptr(), std::ptr::null(), std::ptr::null(), SW_SHOWNORMAL);
    }
}

unsafe extern "system" fn wnd_proc(hwnd: HWND, msg: u32, wparam: WPARAM, lparam: LPARAM) -> LRESULT {
    match msg {
        WM_TRAYICON => {
            let ev = (lparam as u32) & 0xFFFF;
            if ev == WM_RBUTTONUP {
                let menu = CreatePopupMenu();
                let st_text = state().status_text.lock().unwrap().clone();
                let paused = state().paused.load(Ordering::Relaxed);

                let add = |flags: u32, id: usize, label: &str| {
                    let w = to_wide(label);
                    AppendMenuW(menu, flags, id, w.as_ptr());
                };

                add(MF_STRING | MF_GRAYED, 0, &format!("DeskPulse | {}", st_text));
                add(MF_STRING, CMD_OPEN_CONSOLE, "🖥 打开 DeskPulse 控制台 (127.0.0.1:8788)");
                AppendMenuW(menu, MF_SEPARATOR, 0, std::ptr::null());
                add(MF_STRING, CMD_TOGGLE_PAUSE, if paused { "▶ 恢复串口连接" } else { "⏸ 暂停串口 (方便烧录固件)" });
                add(MF_STRING, CMD_TOGGLE_STYLE, "🎨 切换监控风格 (btop++ / CRT)");
                AppendMenuW(menu, MF_SEPARATOR, 0, std::ptr::null());
                add(MF_STRING, CMD_DND_GREEN,  "🟢 红绿灯：空闲 (GREEN)");
                add(MF_STRING, CMD_DND_YELLOW, "🟡 红绿灯：专注/待确认 (YELLOW)");
                add(MF_STRING, CMD_DND_RED,    "🔴 红绿灯：勿扰 (RED)");
                AppendMenuW(menu, MF_SEPARATOR, 0, std::ptr::null());
                add(MF_STRING, CMD_SHUTTER,     "📸 远程拍照");
                add(MF_STRING, CMD_OPEN_PHOTOS, "📁 打开照片目录");
                add(MF_STRING, CMD_START_AIDA64,"🚀 启动 AIDA64 Extreme");
                AppendMenuW(menu, MF_SEPARATOR, 0, std::ptr::null());
                add(MF_STRING, CMD_EXIT, "❌ 退出后台服务");

                let mut pt = POINT { x: 0, y: 0 };
                GetCursorPos(&mut pt);
                SetForegroundWindow(hwnd);
                TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, std::ptr::null());
                DestroyMenu(menu);
            } else if ev == WM_LBUTTONDBLCLK {
                shell_open(&format!("http://{}", HTTP_ADDR));
            }
            0
        }
        WM_COMMAND => {
            let cmd = wparam & 0xFFFF;
            match cmd {
                CMD_OPEN_CONSOLE => shell_open(&format!("http://{}", HTTP_ADDR)),
                CMD_TOGGLE_PAUSE => {
                    let cur = state().paused.load(Ordering::Relaxed);
                    state().paused.store(!cur, Ordering::Relaxed);
                }
                CMD_TOGGLE_STYLE => {
                    let mut c = state().cfg.lock().unwrap();
                    c.style = (c.style + 1) % 2;
                    let s = c.style;
                    drop(c);
                    push_cmd(&format!("{{\"set_mode\":0,\"set_style\":{}}}", s));
                }
                CMD_DND_GREEN  => push_cmd("{\"set_mode\":3,\"dnd\":\"GREEN\",\"dnd_lbl\":\"AVAILABLE\",\"dnd_sub\":\"OPEN TO CHAT\"}"),
                CMD_DND_YELLOW => push_cmd("{\"set_mode\":3,\"dnd\":\"YELLOW\",\"dnd_lbl\":\"FOCUSING\",\"dnd_sub\":\"WAIT / APPROVAL\"}"),
                CMD_DND_RED    => push_cmd("{\"set_mode\":3,\"dnd\":\"RED\",\"dnd_lbl\":\"DO NOT DISTURB\",\"dnd_sub\":\"ON AIR / BUSY\"}"),
                CMD_SHUTTER    => push_cmd("{\"shutter\":1}"),
                CMD_OPEN_PHOTOS => {
                    let _ = fs::create_dir_all(&state().photo_dir);
                    shell_open(&state().photo_dir.to_string_lossy());
                }
                CMD_START_AIDA64 => shell_open(r"E:\AIDA64 Extreme\aida64.exe"),
                CMD_EXIT => { DestroyWindow(hwnd); }
                _ => {}
            }
            0
        }
        WM_DESTROY => {
            let mut nid: NOTIFYICONDATAW = std::mem::zeroed();
            nid.cbSize = std::mem::size_of::<NOTIFYICONDATAW>() as u32;
            nid.hWnd = hwnd;
            nid.uID = 1;
            Shell_NotifyIconW(NIM_DELETE, &nid);
            PostQuitMessage(0);
            0
        }
        _ => DefWindowProcW(hwnd, msg, wparam, lparam),
    }
}

fn main() {
    let mutex_name = to_wide("Global\\ESP32_MSP_Daemon_SingleInstance");
    unsafe {
        let _m = CreateMutexW(std::ptr::null_mut(), 1, mutex_name.as_ptr());
        if GetLastError() == 183 { return; }
    }

    let port = std::env::var("ESP32_PORT").unwrap_or_else(|_| "COM4".to_string());
    let baud: u32 = std::env::var("ESP32_BAUD").ok().and_then(|s| s.parse().ok()).unwrap_or(460800);
    let photo_dir = PathBuf::from(std::env::var("ESP32_PHOTO_DIR").unwrap_or_else(|_| r"E:\ESP32_MSP_Photos".to_string()));
    let quota_path = PathBuf::from(std::env::var("ESP32_QUOTA_FILE").unwrap_or_else(|_| r"C:\0_ycy_code\1_self\ESP32_MSP\pc_bridge\quota.json".to_string()));
    let web_dir = PathBuf::from(std::env::var("ESP32_WEB_DIR").unwrap_or_else(|_| r"C:\0_ycy_code\1_self\lckfb-deskpulse-web\public".to_string()));

    let _ = fs::create_dir_all(&photo_dir);
    let init_quota = load_quota_file(&quota_path);

    let audio_st = Arc::new(Mutex::new(audio_fft::AudioState::default()));
    let media_st = Arc::new(Mutex::new(media_smtc::MediaState::default()));
    let flow_st = Arc::new(Mutex::new(flow_orca::FlowOrcaState {
        sit_limit_min: 45,
        orca_workspace: "ORCA".to_string(),
        ..Default::default()
    }));

    let st = Arc::new(SharedState {
        paused: AtomicBool::new(false),
        connected: AtomicBool::new(false),
        status_text: Mutex::new(format!("正在连接 {}...", port)),
        pending_cmds: Mutex::new(Vec::new()),
        cfg: Mutex::new(DisplayConfig::default()),
        quota: Mutex::new(init_quota),
        last_telem: Mutex::new(Telemetry::default()),
        audio: audio_st.clone(),
        media: media_st.clone(),
        flow: flow_st.clone(),
        tray_hwnd: Mutex::new(0),
        photo_dir,
        quota_path,
        web_dir,
        port_name: port,
        baud_rate: baud,
    });
    let _ = GLOBAL_STATE.set(st.clone());

    audio_fft::spawn_audio_thread(audio_st);
    media_smtc::spawn_smtc_thread(media_st);
    flow_orca::spawn_flow_orca_threads(flow_st, |lim| {
        show_balloon("DeskPulse 久坐护眼提醒", &format!("已连续专注 {} 分钟，起身喝口水、远眺放松一下眼睛吧！", lim));
    });

    unsafe {
        let hinst = GetModuleHandleW(std::ptr::null());
        let custom_icon = LoadIconW(hinst, IDI_APP_CUSTOM);
        let app_icon = if custom_icon.is_null() { LoadIconW(std::ptr::null_mut(), IDI_APPLICATION) } else { custom_icon };
        let cls_name = to_wide("DESKPULSE_TRAY_CLASS");
        let wc = WNDCLASSW {
            style: 0,
            lpfnWndProc: Some(wnd_proc),
            cbClsExtra: 0,
            cbWndExtra: 0,
            hInstance: hinst,
            hIcon: app_icon,
            hCursor: std::ptr::null_mut(),
            hbrBackground: std::ptr::null_mut(),
            lpszMenuName: std::ptr::null(),
            lpszClassName: cls_name.as_ptr(),
        };
        RegisterClassW(&wc);

        let title = to_wide("DeskPulse");
        let hwnd = CreateWindowExW(
            0, cls_name.as_ptr(), title.as_ptr(), 0,
            0, 0, 0, 0, std::ptr::null_mut(), std::ptr::null_mut(), hinst, std::ptr::null_mut(),
        );
        *st.tray_hwnd.lock().unwrap() = hwnd as usize;

        let mut nid: NOTIFYICONDATAW = std::mem::zeroed();
        nid.cbSize = std::mem::size_of::<NOTIFYICONDATAW>() as u32;
        nid.hWnd = hwnd;
        nid.uID = 1;
        nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        nid.uCallbackMessage = WM_TRAYICON;
        nid.hIcon = app_icon;
        copy_wide(&mut nid.szTip, "DeskPulse — ESP32-S3 桌搭中枢 (双击打开控制台)");
        Shell_NotifyIconW(NIM_ADD, &nid);

        let st_http = st.clone();
        thread::spawn(move || run_http_server(st_http));

        let st_ser = st.clone();
        thread::spawn(move || run_serial_worker(st_ser));

        let mut msg: MSG = std::mem::zeroed();
        while GetMessageW(&mut msg, std::ptr::null_mut(), 0, 0) > 0 {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}
