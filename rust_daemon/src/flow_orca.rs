use crate::media_smtc::{render_text_bitmap_1bit, BMP_BYTES};
use std::collections::VecDeque;
use std::os::windows::process::CommandExt;
use std::process::Command;
use std::sync::atomic::{AtomicBool, AtomicU32, AtomicU8, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

const CREATE_NO_WINDOW: u32 = 0x08000000;

static KEY_COUNTER: AtomicU32 = AtomicU32::new(0);
static RESET_SIT_FLAG: AtomicBool = AtomicBool::new(false);

static ORCA_POLL_SEC: AtomicU32 = AtomicU32::new(10);
static ORCA_ACTIVE_MODE: AtomicU8 = AtomicU8::new(0);
static ORCA_AUTO_DND: AtomicBool = AtomicBool::new(true);
static ORCA_REFRESH_NOW: AtomicBool = AtomicBool::new(true);

#[derive(Clone)]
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
    pub orca_poll_sec: i32,
    pub orca_agent: String,
    pub orca_workspace: String,
    pub orca_workspace_ascii: String,
    pub ws_bmp: Option<[u8; BMP_BYTES]>,
    pub ws_ver: u64,
}

impl Default for FlowOrcaState {
    fn default() -> Self {
        Self {
            kpm: 0,
            kpm_peak: 0,
            keys_today: 0,
            sit_min: 0,
            sit_limit_min: 45,
            sit_alert: false,
            orca_online: false,
            orca_running: 0,
            orca_waiting: 0,
            orca_done: 0,
            orca_error: 0,
            orca_poll_sec: 10,
            orca_agent: "ORCA".to_string(),
            orca_workspace: "ORCA".to_string(),
            orca_workspace_ascii: "ORCA".to_string(),
            ws_bmp: None,
            ws_ver: 0,
        }
    }
}

#[repr(C)]
struct LASTINPUTINFO {
    cbSize: u32,
    dwTime: u32,
}

#[link(name = "user32")]
extern "system" {
    fn GetAsyncKeyState(vKey: i32) -> i16;
    fn GetLastInputInfo(plii: *mut LASTINPUTINFO) -> i32;
}

#[link(name = "kernel32")]
extern "system" {
    fn GetTickCount() -> u32;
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

pub fn trigger_orca_refresh() {
    ORCA_REFRESH_NOW.store(true, Ordering::Relaxed);
}

pub fn set_orca_poll_sec(sec: i32) {
    let clamped = if sec <= 0 { 0 } else { sec.clamp(5, 120) as u32 };
    ORCA_POLL_SEC.store(clamped, Ordering::Relaxed);
}

pub fn set_orca_mode_hint(mode: u8, auto_dnd: bool) {
    let prev = ORCA_ACTIVE_MODE.swap(mode, Ordering::Relaxed);
    ORCA_AUTO_DND.store(auto_dnd, Ordering::Relaxed);
    // Entering Mode 1 (dedicated Orca screen) triggers an immediate fresh fetch
    if mode == 1 && prev != 1 {
        ORCA_REFRESH_NOW.store(true, Ordering::Relaxed);
    }
}

fn short_agent_name(raw: &str) -> String {
    let low = raw.trim().to_lowercase();
    if low.contains("antigravity") || low == "agy" {
        "AGY".to_string()
    } else if low.contains("codex") {
        "CODEX".to_string()
    } else if low.contains("claude") {
        "CLAUDE".to_string()
    } else if low.contains("gemini") {
        "GEMINI".to_string()
    } else {
        let clean: String = raw
            .chars()
            .filter(|c| c.is_ascii_alphanumeric() || *c == '-')
            .take(8)
            .collect::<String>()
            .to_uppercase();
        if clean.is_empty() { "ORCA".to_string() } else { clean }
    }
}

fn poll_orca_cli() -> Option<(i32, i32, i32, i32, String, String)> {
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
    let mut best_ag = String::new();
    let mut best_prio = 0u8;
    let mut best_ts = 0u64;

    for a in agents {
        let st = a
            .get("mainAgentState")
            .or_else(|| a.get("state"))
            .and_then(|x| x.as_str())
            .unwrap_or("")
            .to_lowercase();
        let ts = a.get("updatedAt").and_then(|x| x.as_u64()).unwrap_or(0);
        let ws = a
            .get("workspace")
            .or_else(|| a.get("title"))
            .and_then(|x| x.as_str())
            .unwrap_or("");
        let ag = a.get("agent").and_then(|x| x.as_str()).unwrap_or("");

        let prio: u8 = match st.as_str() {
            "error" | "failed" => {
                error += 1;
                4
            }
            "waiting" | "needs_input" | "needs_you" | "blocked" | "approval" => {
                waiting += 1;
                3
            }
            "running" | "working" | "in_progress" | "streaming" => {
                running += 1;
                2
            }
            _ => {
                done += 1;
                1
            }
        };

        if !ws.is_empty() && (prio > best_prio || (prio == best_prio && ts >= best_ts)) {
            best_prio = prio;
            best_ts = ts;
            best_ws = ws.to_string();
            best_ag = ag.to_string();
        }
    }

    let final_ws = if best_ws.trim().is_empty() {
        "ORCA".to_string()
    } else {
        best_ws.trim().chars().take(24).collect()
    };
    let final_ag = short_agent_name(&best_ag);
    Some((running, waiting, done, error, final_ws, final_ag))
}

pub fn spawn_flow_orca_threads<F>(out: Arc<Mutex<FlowOrcaState>>, on_sit_alert: F)
where
    F: Fn(i32) + Send + 'static,
{
    // 1) Privacy-safe 50Hz rising-edge keyboard cadence counter (counts keypresses only, never logs keys)
    thread::spawn(|| {
        let mut prev_down = [false; 256];
        loop {
            let mut inc = 0u32;
            unsafe {
                for vk in 0x08usize..=0xDEusize {
                    if vk == 0x10 || vk == 0x11 || vk == 0x12 {
                        continue;
                    }
                    let down = (GetAsyncKeyState(vk as i32) as u16 & 0x8000) != 0;
                    if down && !prev_down[vk] {
                        inc += 1;
                    }
                    prev_down[vk] = down;
                }
            }
            if inc > 0 {
                KEY_COUNTER.fetch_add(inc, Ordering::Relaxed);
            }
            thread::sleep(Duration::from_millis(20));
        }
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

    // 3) Adaptive Low-Overhead Orca CLI Poller
    //    - Active on Orca page (Mode 1) or DND auto-link (Mode 3): polls every `orca_poll_sec` (default 10s)
    //    - Background on other pages: relaxes automatically to max(30s, poll_sec * 3)
    //    - poll_sec == 0: manual / on-enter only (zero background CLI spawns)
    thread::spawn(move || {
        let mut last = Instant::now() - Duration::from_secs(60);
        let mut last_ws_rendered = String::new();

        loop {
            let base_sec = ORCA_POLL_SEC.load(Ordering::Relaxed);
            let mode = ORCA_ACTIVE_MODE.load(Ordering::Relaxed);
            let auto_dnd = ORCA_AUTO_DND.load(Ordering::Relaxed);
            let on_orca_focus = mode == 1 || (mode == 3 && auto_dnd);

            let effective_sec = if base_sec == 0 {
                0
            } else if on_orca_focus {
                base_sec
            } else {
                (base_sec * 3).max(30)
            };

            let force = ORCA_REFRESH_NOW.load(Ordering::Relaxed)
                && last.elapsed() >= Duration::from_millis(1500);
            let due = effective_sec > 0 && last.elapsed() >= Duration::from_secs(effective_sec as u64);

            if force || due {
                ORCA_REFRESH_NOW.store(false, Ordering::Relaxed);
                last = Instant::now();

                if let Some((r, w, d, e, ws, ag)) = poll_orca_cli() {
                    let ascii_ws: String = ws
                        .chars()
                        .filter(|c| c.is_ascii_graphic() || *c == ' ')
                        .take(18)
                        .collect();
                    let ascii_ws = if ascii_ws.trim().is_empty() {
                        "ORCA".to_string()
                    } else {
                        ascii_ws
                    };

                    let new_bmp = if ws != last_ws_rendered {
                        last_ws_rendered = ws.clone();
                        Some(render_text_bitmap_1bit(&ws))
                    } else {
                        None
                    };

                    let mut st = out.lock().unwrap();
                    st.orca_online = true;
                    st.orca_running = r;
                    st.orca_waiting = w;
                    st.orca_done = d;
                    st.orca_error = e;
                    st.orca_poll_sec = base_sec as i32;
                    st.orca_agent = ag;
                    st.orca_workspace = ws;
                    st.orca_workspace_ascii = ascii_ws;
                    if let Some(bmp) = new_bmp {
                        st.ws_bmp = Some(bmp);
                        st.ws_ver = st.ws_ver.wrapping_add(1);
                    }
                } else {
                    let mut st = out.lock().unwrap();
                    st.orca_online = false;
                    st.orca_poll_sec = base_sec as i32;
                }
            } else {
                // Keep displayed poll interval in sync immediately even between polls
                if let Ok(mut st) = out.try_lock() {
                    st.orca_poll_sec = base_sec as i32;
                }
            }
            thread::sleep(Duration::from_millis(450));
        }
    });
}
