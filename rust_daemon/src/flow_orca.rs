use std::collections::VecDeque;
use std::ffi::c_void;
use std::os::windows::process::CommandExt;
use std::process::Command;
use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

const CREATE_NO_WINDOW: u32 = 0x08000000;
const WH_KEYBOARD_LL: i32 = 13;
const WM_KEYDOWN: usize = 0x0100;
const WM_SYSKEYDOWN: usize = 0x0104;

static KEY_COUNTER: AtomicU32 = AtomicU32::new(0);
static RESET_SIT_FLAG: AtomicBool = AtomicBool::new(false);

#[derive(Clone, Default)]
pub struct FlowOrcaState {
    pub kpm: i32,
    pub kpm_peak: i32,
    pub keys_today: u32,
    pub sit_min: i32,
    pub sit_limit_min: i32,
    pub sit_alert: bool,

    pub orca_online: bool,
    pub orca_running: i32,
    pub orca_waiting: i32,
    pub orca_done: i32,
    pub orca_error: i32,
    pub orca_workspace: String,
}

#[repr(C)]
struct LASTINPUTINFO {
    cbSize: u32,
    dwTime: u32,
}

#[repr(C)]
struct MSG {
    hwnd: *mut c_void,
    message: u32,
    wParam: usize,
    lParam: isize,
    time: u32,
    pt_x: i32,
    pt_y: i32,
}

#[link(name = "user32")]
extern "system" {
    fn SetWindowsHookExW(
        idHook: i32,
        lpfn: unsafe extern "system" fn(i32, usize, isize) -> isize,
        hmod: *mut c_void,
        dwThreadId: u32,
    ) -> *mut c_void;
    fn CallNextHookEx(hhk: *mut c_void, nCode: i32, wParam: usize, lParam: isize) -> isize;
    fn GetMessageW(lpMsg: *mut MSG, hWnd: *mut c_void, min: u32, max: u32) -> i32;
    fn GetLastInputInfo(plii: *mut LASTINPUTINFO) -> i32;
}

#[link(name = "kernel32")]
extern "system" {
    fn GetTickCount() -> u32;
}

// Privacy-safe: ONLY increments an integer counter on keydown; NEVER inspects vkCode!
unsafe extern "system" fn kb_hook_proc(code: i32, wparam: usize, lparam: isize) -> isize {
    if code >= 0 && (wparam == WM_KEYDOWN || wparam == WM_SYSKEYDOWN) {
        KEY_COUNTER.fetch_add(1, Ordering::Relaxed);
    }
    CallNextHookEx(std::ptr::null_mut(), code, wparam, lparam)
}

fn get_idle_seconds() -> u32 {
    unsafe {
        let mut lii = LASTINPUTINFO {
            cbSize: std::mem::size_of::<LASTINPUTINFO>() as u32,
            dwTime: 0,
        };
        if GetLastInputInfo(&mut lii) == 0 {
            return 0;
        }
        let now = GetTickCount();
        now.wrapping_sub(lii.dwTime) / 1000
    }
}

pub fn trigger_sit_reset() {
    RESET_SIT_FLAG.store(true, Ordering::Relaxed);
}

fn poll_orca_cli() -> Option<(i32, i32, i32, i32, String)> {
    let orca_bin = std::env::var("ORCA_CLI_COMMAND").unwrap_or_else(|_| "orca".to_string());
    let out = Command::new(&orca_bin)
        .args(["agent", "list", "--json"])
        .creation_flags(CREATE_NO_WINDOW)
        .output()
        .ok()?;
    if !out.status.success() {
        return None;
    }
    let v: serde_json::Value = serde_json::from_slice(&out.stdout).ok()?;
    let agents = v.get("result")?.get("agents")?.as_array()?;

    let mut running = 0i32;
    let mut waiting = 0i32;
    let mut done = 0i32;
    let mut error = 0i32;
    let mut best_ws = String::new();
    let mut best_ts = 0u64;

    for a in agents {
        let st = a
            .get("mainAgentState")
            .or_else(|| a.get("state"))
            .and_then(|x| x.as_str())
            .unwrap_or("")
            .to_lowercase();
        let ts = a.get("updatedAt").and_then(|x| x.as_u64()).unwrap_or(0);
        let ws = a.get("workspace").and_then(|x| x.as_str()).unwrap_or("");

        match st.as_str() {
            "running" | "working" | "in_progress" | "streaming" => {
                running += 1;
                if ts >= best_ts && !ws.is_empty() {
                    best_ts = ts;
                    best_ws = ws.to_string();
                }
            }
            "waiting" | "needs_input" | "needs_you" | "blocked" | "approval" => {
                waiting += 1;
                if ts >= best_ts && !ws.is_empty() {
                    best_ts = ts;
                    best_ws = ws.to_string();
                }
            }
            "error" | "failed" => {
                error += 1;
                if ts >= best_ts && !ws.is_empty() {
                    best_ts = ts;
                    best_ws = ws.to_string();
                }
            }
            _ => {
                done += 1;
                if best_ws.is_empty() && !ws.is_empty() {
                    best_ws = ws.to_string();
                }
            }
        }
    }

    // Keep workspace name clean ASCII for ESP32 5x7 font (fallback "ORCA" if non-ASCII)
    let clean_ws: String = best_ws
        .chars()
        .filter(|c| c.is_ascii_graphic() || *c == ' ')
        .take(18)
        .collect();
    let final_ws = if clean_ws.trim().is_empty() {
        "ORCA".to_string()
    } else {
        clean_ws
    };
    Some((running, waiting, done, error, final_ws))
}

pub fn spawn_flow_orca_threads<F>(out: Arc<Mutex<FlowOrcaState>>, on_sit_alert: F)
where
    F: Fn(i32) + Send + 'static,
{
    // 1) Low-level keyboard count hook thread
    thread::spawn(|| unsafe {
        let h = SetWindowsHookExW(WH_KEYBOARD_LL, kb_hook_proc, std::ptr::null_mut(), 0);
        if h.is_null() {
            return;
        }
        let mut msg: MSG = std::mem::zeroed();
        while GetMessageW(&mut msg, std::ptr::null_mut(), 0, 0) > 0 {}
    });

    // 2) KPM & Sit Eye-Care calculator (1Hz)
    let out_flow = out.clone();
    thread::spawn(move || {
        let mut window_counts: VecDeque<u32> = VecDeque::with_capacity(20);
        let mut sit_secs = 0u32;
        let mut alerted = false;
        let mut prev_total = 0u32;

        loop {
            thread::sleep(Duration::from_secs(1));
            let cur_total = KEY_COUNTER.load(Ordering::Relaxed);
            let delta = cur_total.saturating_sub(prev_total);
            prev_total = cur_total;

            window_counts.push_back(delta);
            if window_counts.len() > 15 {
                window_counts.pop_front();
            }
            let sum15: u32 = window_counts.iter().sum();
            let kpm = ((sum15 as f32) * (60.0 / window_counts.len().max(1) as f32)).round() as i32;

            let idle_s = get_idle_seconds();
            if RESET_SIT_FLAG.swap(false, Ordering::Relaxed) || idle_s >= 300 {
                sit_secs = 0;
                alerted = false;
            } else if idle_s < 45 {
                sit_secs += 1;
            }

            let sit_min = (sit_secs / 60) as i32;
            let mut fire_alert = false;
            let limit;
            {
                let mut st = out_flow.lock().unwrap();
                if st.sit_limit_min <= 0 {
                    st.sit_limit_min = 45;
                }
                limit = st.sit_limit_min;
                st.kpm = kpm;
                if kpm > st.kpm_peak {
                    st.kpm_peak = kpm;
                }
                st.keys_today = cur_total;
                st.sit_min = sit_min;
                st.sit_alert = sit_min >= limit;
                if st.sit_alert && !alerted {
                    alerted = true;
                    fire_alert = true;
                }
            }
            if fire_alert {
                on_sit_alert(limit);
            }
        }
    });

    // 3) Orca CLI poller (every 3.5 seconds)
    thread::spawn(move || {
        let mut last = Instant::now() - Duration::from_secs(10);
        loop {
            if last.elapsed() >= Duration::from_millis(3500) {
                last = Instant::now();
                if let Some((r, w, d, e, ws)) = poll_orca_cli() {
                    let mut st = out.lock().unwrap();
                    st.orca_online = true;
                    st.orca_running = r;
                    st.orca_waiting = w;
                    st.orca_done = d;
                    st.orca_error = e;
                    st.orca_workspace = ws;
                } else {
                    let mut st = out.lock().unwrap();
                    st.orca_online = false;
                }
            }
            thread::sleep(Duration::from_millis(500));
        }
    });
}
