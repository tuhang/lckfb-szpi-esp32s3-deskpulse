use std::ffi::c_void;
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

use image::imageops::FilterType;
use windows::core::PCWSTR;
use windows::Media::Control::{
    GlobalSystemMediaTransportControlsSessionManager,
    GlobalSystemMediaTransportControlsSessionPlaybackStatus,
};
use windows::Storage::Streams::{Buffer, InputStreamOptions};
use windows::Win32::Networking::WinHttp::{
    WinHttpCloseHandle, WinHttpConnect, WinHttpOpen, WinHttpOpenRequest, WinHttpQueryDataAvailable,
    WinHttpReadData, WinHttpReceiveResponse, WinHttpSendRequest, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
    WINHTTP_FLAG_SECURE,
};
use windows::Win32::System::Com::{CoInitializeEx, COINIT_MULTITHREADED};

pub const BMP_W: i32 = 224;
pub const BMP_H: i32 = 16;
pub const BMP_BYTES: usize = (BMP_W as usize / 8) * BMP_H as usize; // 448 bytes

#[derive(Clone, Default)]
pub struct MediaState {
    pub active: bool,
    pub playing: bool,
    pub title: String,
    pub artist: String,
    pub pos_sec: i32,
    pub dur_sec: i32,
    pub current_lyric: String,
    pub cover_rgb565: Option<Vec<u8>>, // 64*64*2 = 8192 bytes (big-endian RGB565)
    pub cover_png_b64: String,         // For Web Console preview
    pub title_bmp: Option<[u8; BMP_BYTES]>,
    pub lyric_bmp: Option<[u8; BMP_BYTES]>,
    pub cover_ver: u64,
    pub title_ver: u64,
    pub lyric_ver: u64,
}

// ---- Win32 GDI 1-bit CJK Bitmap Renderer (Microsoft YaHei, crisp 224x16) ----
type HDC = *mut c_void;
type HBITMAP = *mut c_void;
type HFONT = *mut c_void;
type HGDIOBJ = *mut c_void;

#[repr(C)]
struct BITMAPINFOHEADER {
    biSize: u32,
    biWidth: i32,
    biHeight: i32,
    biPlanes: u16,
    biBitCount: u16,
    biCompression: u32,
    biSizeImage: u32,
    biXPelsPerMeter: i32,
    biYPelsPerMeter: i32,
    biClrUsed: u32,
    biClrImportant: u32,
}

#[repr(C)]
struct BITMAPINFO {
    bmiHeader: BITMAPINFOHEADER,
    bmiColors: [u32; 1],
}

#[repr(C)]
struct RECT {
    left: i32,
    top: i32,
    right: i32,
    bottom: i32,
}

#[link(name = "gdi32")]
extern "system" {
    fn CreateCompatibleDC(hdc: HDC) -> HDC;
    fn DeleteDC(hdc: HDC) -> i32;
    fn CreateDIBSection(
        hdc: HDC,
        pbmi: *const BITMAPINFO,
        usage: u32,
        ppvBits: *mut *mut c_void,
        hSection: *mut c_void,
        offset: u32,
    ) -> HBITMAP;
    fn SelectObject(hdc: HDC, h: HGDIOBJ) -> HGDIOBJ;
    fn DeleteObject(ho: HGDIOBJ) -> i32;
    fn CreateFontW(
        cHeight: i32, cWidth: i32, cEscapement: i32, cOrientation: i32, cWeight: i32,
        bItalic: u32, bUnderline: u32, bStrikeOut: u32, iCharSet: u32, iOutPrecision: u32,
        iClipPrecision: u32, iQuality: u32, iPitchAndFamily: u32, pszFaceName: *const u16,
    ) -> HFONT;
    fn SetTextColor(hdc: HDC, color: u32) -> u32;
    fn SetBkColor(hdc: HDC, color: u32) -> u32;
    fn SetBkMode(hdc: HDC, mode: i32) -> i32;
}

#[link(name = "user32")]
extern "system" {
    fn DrawTextW(hdc: HDC, lpchText: *const u16, cchText: i32, lprc: *mut RECT, format: u32) -> i32;
    fn keybd_event(bVk: u8, bScan: u8, dwFlags: u32, dwExtraInfo: usize);
}

pub fn send_media_key(cmd: &str) {
    let vk: u8 = match cmd {
        "prev" => 0xB1, // VK_MEDIA_PREV_TRACK
        "next" => 0xB0, // VK_MEDIA_NEXT_TRACK
        "play" => 0xB3, // VK_MEDIA_PLAY_PAUSE
        _ => return,
    };
    unsafe {
        keybd_event(vk, 0, 0, 0);
        keybd_event(vk, 0, 0x0002, 0); // KEYEVENTF_KEYUP
    }
}

pub fn render_text_bitmap_1bit(text: &str) -> [u8; BMP_BYTES] {
    let mut out = [0u8; BMP_BYTES];
    if text.trim().is_empty() {
        return out;
    }
    unsafe {
        let hdc = CreateCompatibleDC(std::ptr::null_mut());
        if hdc.is_null() {
            return out;
        }
        let bmi = BITMAPINFO {
            bmiHeader: BITMAPINFOHEADER {
                biSize: std::mem::size_of::<BITMAPINFOHEADER>() as u32,
                biWidth: BMP_W,
                biHeight: -BMP_H, // top-down DIB
                biPlanes: 1,
                biBitCount: 32,
                biCompression: 0, // BI_RGB
                biSizeImage: 0,
                biXPelsPerMeter: 0,
                biYPelsPerMeter: 0,
                biClrUsed: 0,
                biClrImportant: 0,
            },
            bmiColors: [0],
        };
        let mut bits_ptr: *mut c_void = std::ptr::null_mut();
        let hbm = CreateDIBSection(hdc, &bmi, 0, &mut bits_ptr, std::ptr::null_mut(), 0);
        if hbm.is_null() || bits_ptr.is_null() {
            DeleteDC(hdc);
            return out;
        }
        let old_bm = SelectObject(hdc, hbm);
        // Zero background to black
        std::ptr::write_bytes(bits_ptr as *mut u8, 0, (BMP_W * BMP_H * 4) as usize);

        let face: Vec<u16> = "Microsoft YaHei UI\0".encode_utf16().collect();
        // NONANTIALIASED_QUALITY (3) yields razor-sharp 1-bit CJK glyphs at 14-15px
        let hfont = CreateFontW(-14, 0, 0, 0, 600, 0, 0, 0, 1, 0, 0, 3, 0, face.as_ptr());
        let old_font = SelectObject(hdc, hfont);
        SetTextColor(hdc, 0x00FFFFFF);
        SetBkColor(hdc, 0x00000000);
        SetBkMode(hdc, 1); // TRANSPARENT

        let wtext: Vec<u16> = text.encode_utf16().collect();
        let mut rc = RECT { left: 0, top: 0, right: BMP_W, bottom: BMP_H };
        // DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS
        DrawTextW(hdc, wtext.as_ptr(), wtext.len() as i32, &mut rc, 0x0000_8824);

        let px = std::slice::from_raw_parts(bits_ptr as *const u8, (BMP_W * BMP_H * 4) as usize);
        for y in 0..BMP_H as usize {
            for x in 0..BMP_W as usize {
                let off = (y * BMP_W as usize + x) * 4;
                // B, G, R channels
                let luma = px[off] as u16 + px[off + 1] as u16 + px[off + 2] as u16;
                if luma > 240 {
                    out[y * (BMP_W as usize / 8) + (x >> 3)] |= 0x80 >> (x & 7);
                }
            }
        }

        SelectObject(hdc, old_font);
        DeleteObject(hfont);
        SelectObject(hdc, old_bm);
        DeleteObject(hbm);
        DeleteDC(hdc);
    }
    out
}

pub fn base64_encode(data: &[u8]) -> String {
    const TBL: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = String::with_capacity((data.len() + 2) / 3 * 4);
    let mut i = 0;
    while i < data.len() {
        let b0 = data[i] as u32;
        let b1 = if i + 1 < data.len() { data[i + 1] as u32 } else { 0 };
        let b2 = if i + 2 < data.len() { data[i + 2] as u32 } else { 0 };
        let n = (b0 << 16) | (b1 << 8) | b2;
        out.push(TBL[((n >> 18) & 63) as usize] as char);
        out.push(TBL[((n >> 12) & 63) as usize] as char);
        out.push(if i + 1 < data.len() { TBL[((n >> 6) & 63) as usize] as char } else { '=' });
        out.push(if i + 2 < data.len() { TBL[(n & 63) as usize] as char } else { '=' });
        i += 3;
    }
    out
}

// ---- Online Synced Lyrics via lrclib.net (native WinHTTP, zero reqwest bloat) ----
fn url_encode(s: &str) -> String {
    let mut out = String::new();
    for b in s.as_bytes() {
        match *b {
            b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'-' | b'_' | b'.' | b'~' => out.push(*b as char),
            b' ' => out.push_str("%20"),
            _ => out.push_str(&format!("%{:02X}", b)),
        }
    }
    out
}

fn winhttp_get_https(host: &str, path: &str) -> Option<String> {
    let ua: Vec<u16> = "DeskPulse/0.3\0".encode_utf16().collect();
    let h_w: Vec<u16> = host.encode_utf16().chain(std::iter::once(0)).collect();
    let p_w: Vec<u16> = path.encode_utf16().chain(std::iter::once(0)).collect();
    let verb: Vec<u16> = "GET\0".encode_utf16().collect();

    unsafe {
        let h_sess = WinHttpOpen(PCWSTR(ua.as_ptr()), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, PCWSTR::null(), PCWSTR::null(), 0);
        if h_sess.is_null() { return None; }
        let h_conn = WinHttpConnect(h_sess, PCWSTR(h_w.as_ptr()), 443, 0);
        if h_conn.is_null() { let _ = WinHttpCloseHandle(h_sess); return None; }
        let h_req = WinHttpOpenRequest(
            h_conn, PCWSTR(verb.as_ptr()), PCWSTR(p_w.as_ptr()),
            PCWSTR::null(), PCWSTR::null(), std::ptr::null(), WINHTTP_FLAG_SECURE,
        );
        if h_req.is_null() {
            let _ = WinHttpCloseHandle(h_conn);
            let _ = WinHttpCloseHandle(h_sess);
            return None;
        }
        let ok = WinHttpSendRequest(h_req, None, None, 0, 0, 0).is_ok()
            && WinHttpReceiveResponse(h_req, std::ptr::null_mut()).is_ok();
        let mut body = Vec::new();
        if ok {
            loop {
                let mut avail = 0u32;
                if WinHttpQueryDataAvailable(h_req, &mut avail).is_err() || avail == 0 { break; }
                let mut chunk = vec![0u8; avail as usize];
                let mut read = 0u32;
                if WinHttpReadData(h_req, chunk.as_mut_ptr() as *mut _, avail, &mut read).is_err() || read == 0 {
                    break;
                }
                body.extend_from_slice(&chunk[..read as usize]);
                if body.len() > 256_000 { break; }
            }
        }
        let _ = WinHttpCloseHandle(h_req);
        let _ = WinHttpCloseHandle(h_conn);
        let _ = WinHttpCloseHandle(h_sess);
        if body.is_empty() { None } else { String::from_utf8(body).ok() }
    }
}

fn parse_lrc(lrc: &str) -> Vec<(f32, String)> {
    let mut lines = Vec::new();
    for raw in lrc.lines() {
        let s = raw.trim();
        if !s.starts_with('[') { continue; }
        let Some(end) = s.find(']') else { continue };
        let ts = &s[1..end];
        let txt = s[end + 1..].trim();
        if txt.is_empty() { continue; }
        let mut parts = ts.split(':');
        let Some(mm) = parts.next().and_then(|x| x.parse::<f32>().ok()) else { continue };
        let Some(ss) = parts.next().and_then(|x| x.parse::<f32>().ok()) else { continue };
        lines.push((mm * 60.0 + ss, txt.to_string()));
    }
    lines.sort_by(|a, b| a.0.partial_cmp(&b.0).unwrap_or(std::cmp::Ordering::Equal));
    lines
}

fn fetch_synced_lyrics(title: &str, artist: &str) -> Vec<(f32, String)> {
    if title.trim().is_empty() { return Vec::new(); }
    let path = format!(
        "/api/get?track_name={}&artist_name={}",
        url_encode(title),
        url_encode(artist)
    );
    let Some(json_txt) = winhttp_get_https("lrclib.net", &path) else { return Vec::new() };
    let Ok(v) = serde_json::from_str::<serde_json::Value>(&json_txt) else { return Vec::new() };
    if let Some(synced) = v.get("syncedLyrics").and_then(|x| x.as_str()) {
        return parse_lrc(synced);
    }
    Vec::new()
}

fn convert_thumb_to_cover(bytes: &[u8]) -> Option<(Vec<u8>, String)> {
    let img = image::load_from_memory(bytes).ok()?;
    let rgb = img.resize_to_fill(64, 64, FilterType::Triangle).to_rgb8();
    let mut out = Vec::with_capacity(64 * 64 * 2);
    for p in rgb.pixels() {
        let r = p[0] as u16;
        let g = p[1] as u16;
        let b = p[2] as u16;
        let c: u16 = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
        // Big-endian RGB565 for ST7789 DMA
        out.push((c >> 8) as u8);
        out.push((c & 0xFF) as u8);
    }
    // Also keep a tiny PNG base64 for Web Console preview
    let mut png_buf = std::io::Cursor::new(Vec::new());
    let _ = img
        .resize_to_fill(96, 96, FilterType::Triangle)
        .write_to(&mut png_buf, image::ImageFormat::Png);
    let b64 = base64_encode(&png_buf.into_inner());
    Some((out, b64))
}

pub fn spawn_smtc_thread(out: Arc<Mutex<MediaState>>) {
    thread::spawn(move || unsafe {
        let _ = CoInitializeEx(None, COINIT_MULTITHREADED);
        let mut last_track_key = String::new();
        let mut lyrics: Vec<(f32, String)> = Vec::new();
        let mut last_lyric_txt = String::new();
        let mut last_pos_sec = 0.0f32;
        let mut last_pos_time = Instant::now();

        loop {
            let mgr = GlobalSystemMediaTransportControlsSessionManager::RequestAsync()
                .ok()
                .and_then(|op| op.join().ok());

            let session = mgr.and_then(|m| m.GetCurrentSession().ok());
            if let Some(sess) = session {
                let props = sess.TryGetMediaPropertiesAsync().ok().and_then(|op| op.join().ok());
                let pb = sess.GetPlaybackInfo().ok();
                let tl = sess.GetTimelineProperties().ok();

                let playing = pb
                    .and_then(|p| p.PlaybackStatus().ok())
                    .map(|s| s == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing)
                    .unwrap_or(false);

                let mut pos_s = tl
                    .as_ref()
                    .and_then(|t| t.Position().ok())
                    .map(|d| (d.Duration as f32) / 10_000_000.0)
                    .unwrap_or(0.0);
                let dur_s = tl
                    .as_ref()
                    .and_then(|t| t.EndTime().ok())
                    .map(|d| (d.Duration as f32) / 10_000_000.0)
                    .unwrap_or(0.0);

                // Smoothly extrapolate playback position between SMTC timeline ticks
                if (pos_s - last_pos_sec).abs() > 0.25 {
                    last_pos_sec = pos_s;
                    last_pos_time = Instant::now();
                } else if playing {
                    pos_s = last_pos_sec + last_pos_time.elapsed().as_secs_f32();
                }

                if let Some(info) = props {
                    let title = info.Title().map(|s| s.to_string()).unwrap_or_default();
                    let artist = info.Artist().map(|s| s.to_string()).unwrap_or_default();
                    let track_key = format!("{}||{}", title, artist);

                    if track_key != last_track_key && !title.is_empty() {
                        last_track_key = track_key;
                        last_pos_sec = pos_s;
                        last_pos_time = Instant::now();

                        // 1) Render CJK Title bitmap
                        let display_title = if artist.is_empty() {
                            title.clone()
                        } else {
                            format!("{} - {}", title, artist)
                        };
                        let t_bmp = render_text_bitmap_1bit(&display_title);

                        // 2) Extract Album Art Thumbnail
                        let mut cover_rgb = None;
                        let mut cover_png = String::new();
                        if let Ok(thumb_ref) = info.Thumbnail() {
                            if let Ok(op) = thumb_ref.OpenReadAsync() {
                                if let Ok(stream) = op.join() {
                                    let sz = stream.Size().unwrap_or(0).min(2_000_000) as u32;
                                    if sz > 0 {
                                        if let Ok(buf) = Buffer::Create(sz) {
                                            if let Ok(rop) = stream.ReadAsync(&buf, sz, InputStreamOptions::None) {
                                                if let Ok(ibuf) = rop.join() {
                                                    if let Ok(len) = ibuf.Length() {
                                                        if let Ok(reader) = windows::Storage::Streams::DataReader::FromBuffer(&ibuf) {
                                                            let mut raw = vec![0u8; len as usize];
                                                            if reader.ReadBytes(&mut raw).is_ok() {
                                                                if let Some((rgb, png)) = convert_thumb_to_cover(&raw) {
                                                                    cover_rgb = Some(rgb);
                                                                    cover_png = png;
                                                                }
                                                            }
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        {
                            let mut st = out.lock().unwrap();
                            st.active = true;
                            st.playing = playing;
                            st.title = title.clone();
                            st.artist = artist.clone();
                            st.pos_sec = pos_s as i32;
                            st.dur_sec = dur_s as i32;
                            st.title_bmp = Some(t_bmp);
                            st.title_ver += 1;
                            st.cover_rgb565 = cover_rgb;
                            st.cover_png_b64 = cover_png;
                            st.cover_ver += 1;
                            st.current_lyric.clear();
                            st.lyric_bmp = None;
                            st.lyric_ver += 1;
                        }

                        // 3) Fetch synced LRC lyrics for new track
                        lyrics = fetch_synced_lyrics(&title, &artist);
                        last_lyric_txt.clear();
                    }

                    // Match current synced lyric line to position
                    let mut cur_line = String::new();
                    if !lyrics.is_empty() {
                        for (ts, line) in &lyrics {
                            if *ts <= pos_s + 0.35 {
                                cur_line = line.clone();
                            } else {
                                break;
                            }
                        }
                    }

                    let mut st = out.lock().unwrap();
                    st.active = !title.is_empty();
                    st.playing = playing;
                    st.pos_sec = pos_s as i32;
                    st.dur_sec = dur_s as i32;
                    if cur_line != last_lyric_txt {
                        last_lyric_txt = cur_line.clone();
                        st.current_lyric = cur_line.clone();
                        st.lyric_bmp = if cur_line.is_empty() {
                            None
                        } else {
                            Some(render_text_bitmap_1bit(&cur_line))
                        };
                        st.lyric_ver += 1;
                    }
                }
            } else {
                let mut st = out.lock().unwrap();
                st.active = false;
                st.playing = false;
            }

            thread::sleep(Duration::from_millis(600));
        }
    });
}
