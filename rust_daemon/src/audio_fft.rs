use std::f32::consts::PI;
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::Duration;

use windows::Win32::Media::Audio::{
    eConsole, eRender, IAudioCaptureClient, IAudioClient, IMMDeviceEnumerator, MMDeviceEnumerator,
    AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, WAVEFORMATEX,
};
use windows::Win32::System::Com::{
    CoCreateInstance, CoInitializeEx, CoTaskMemFree, CoUninitialize, CLSCTX_ALL,
    COINIT_MULTITHREADED,
};

const FFT_N: usize = 512;
pub const NUM_BANDS: usize = 20;

#[derive(Clone, Default)]
pub struct AudioState {
    pub bands: [u8; NUM_BANDS],
    pub active: bool,
}

fn fft_512(re: &mut [f32; FFT_N], im: &mut [f32; FFT_N]) {
    // Bit-reversal permutation
    let mut j = 0usize;
    for i in 1..FFT_N {
        let mut bit = FFT_N >> 1;
        while j & bit != 0 {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if i < j {
            re.swap(i, j);
            im.swap(i, j);
        }
    }

    // Cooley-Tukey butterflies
    let mut len = 2usize;
    while len <= FFT_N {
        let ang = -2.0 * PI / (len as f32);
        let wlen_r = ang.cos();
        let wlen_i = ang.sin();
        let half = len / 2;
        let mut i = 0usize;
        while i < FFT_N {
            let mut wr = 1.0f32;
            let mut wi = 0.0f32;
            for k in 0..half {
                let u_r = re[i + k];
                let u_i = im[i + k];
                let v_r = re[i + k + half] * wr - im[i + k + half] * wi;
                let v_i = re[i + k + half] * wi + im[i + k + half] * wr;
                re[i + k] = u_r + v_r;
                im[i + k] = u_i + v_i;
                re[i + k + half] = u_r - v_r;
                im[i + k + half] = u_i - v_i;
                let nwr = wr * wlen_r - wi * wlen_i;
                wi = wr * wlen_i + wi * wlen_r;
                wr = nwr;
            }
            i += len;
        }
        len <<= 1;
    }
}

fn capture_loop_once(out: &Arc<Mutex<AudioState>>) -> Result<(), String> {
    unsafe {
        let enumerator: IMMDeviceEnumerator =
            CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL).map_err(|e| e.to_string())?;
        let device = enumerator
            .GetDefaultAudioEndpoint(eRender, eConsole)
            .map_err(|e| e.to_string())?;
        let client: IAudioClient = device.Activate(CLSCTX_ALL, None).map_err(|e| e.to_string())?;
        let fmt_ptr: *mut WAVEFORMATEX = client.GetMixFormat().map_err(|e| e.to_string())?;
        if fmt_ptr.is_null() {
            return Err("null mix format".into());
        }
        let channels = (*fmt_ptr).nChannels as usize;
        let sample_rate = (*fmt_ptr).nSamplesPerSec as f32;
        let bits = (*fmt_ptr).wBitsPerSample;

        // 50ms buffer duration (units of 100ns)
        let init_res = client.Initialize(
            AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_LOOPBACK,
            500_000,
            0,
            fmt_ptr,
            None,
        );
        CoTaskMemFree(Some(fmt_ptr as *const _));
        init_res.map_err(|e| e.to_string())?;

        let capture: IAudioCaptureClient = client.GetService().map_err(|e| e.to_string())?;
        client.Start().map_err(|e| e.to_string())?;

        let mut ring = [0.0f32; FFT_N];
        let mut ring_pos = 0usize;
        let mut hann = [0.0f32; FFT_N];
        for i in 0..FFT_N {
            hann[i] = 0.5 * (1.0 - (2.0 * PI * i as f32 / (FFT_N as f32 - 1.0)).cos());
        }

        // Precompute logarithmic bin ranges (55 Hz .. 13000 Hz)
        let f_min = 55.0f32;
        let f_max = (sample_rate * 0.45).min(13000.0);
        let mut edges = [0usize; NUM_BANDS + 1];
        for b in 0..=NUM_BANDS {
            let f = f_min * (f_max / f_min).powf(b as f32 / NUM_BANDS as f32);
            let bin = ((f * FFT_N as f32) / sample_rate).round() as usize;
            edges[b] = bin.clamp(1, FFT_N / 2 - 1);
        }

        let mut smooth = [0.0f32; NUM_BANDS];
        let mut idle_ticks = 0u32;

        loop {
            thread::sleep(Duration::from_millis(25));
            let mut got_frames = false;
            loop {
                let pkt = match capture.GetNextPacketSize() {
                    Ok(n) => n,
                    Err(e) => {
                        let _ = client.Stop();
                        return Err(e.to_string());
                    }
                };
                if pkt == 0 {
                    break;
                }
                let mut data_ptr = std::ptr::null_mut();
                let mut num_frames = 0u32;
                let mut flags = 0u32;
                if capture
                    .GetBuffer(&mut data_ptr, &mut num_frames, &mut flags, None, None)
                    .is_err()
                {
                    break;
                }
                got_frames = true;
                let silent = (flags & 0x2) != 0; // AUDCLNT_BUFFERFLAGS_SILENT
                if silent || data_ptr.is_null() {
                    for _ in 0..num_frames {
                        ring[ring_pos] = 0.0;
                        ring_pos = (ring_pos + 1) % FFT_N;
                    }
                } else if bits == 32 {
                    let samples = std::slice::from_raw_parts(
                        data_ptr as *const f32,
                        num_frames as usize * channels,
                    );
                    for f in 0..num_frames as usize {
                        let mut mono = 0.0f32;
                        for c in 0..channels {
                            mono += samples[f * channels + c];
                        }
                        ring[ring_pos] = mono / (channels.max(1) as f32);
                        ring_pos = (ring_pos + 1) % FFT_N;
                    }
                } else if bits == 16 {
                    let samples = std::slice::from_raw_parts(
                        data_ptr as *const i16,
                        num_frames as usize * channels,
                    );
                    for f in 0..num_frames as usize {
                        let mut mono = 0.0f32;
                        for c in 0..channels {
                            mono += (samples[f * channels + c] as f32) / 32768.0;
                        }
                        ring[ring_pos] = mono / (channels.max(1) as f32);
                        ring_pos = (ring_pos + 1) % FFT_N;
                    }
                }
                let _ = capture.ReleaseBuffer(num_frames);
            }

            if !got_frames {
                idle_ticks += 1;
                if idle_ticks > 8 {
                    let mut st = out.lock().unwrap();
                    st.bands = [0; NUM_BANDS];
                    st.active = false;
                }
                continue;
            }
            idle_ticks = 0;

            let mut re = [0.0f32; FFT_N];
            let mut im = [0.0f32; FFT_N];
            for i in 0..FFT_N {
                let s = ring[(ring_pos + i) % FFT_N];
                re[i] = s * hann[i];
            }
            fft_512(&mut re, &mut im);

            let mut bands = [0u8; NUM_BANDS];
            let mut max_b = 0u8;
            for b in 0..NUM_BANDS {
                let lo = edges[b];
                let hi = edges[b + 1].max(lo + 1);
                let mut peak = 0.0f32;
                for k in lo..hi {
                    let mag = (re[k] * re[k] + im[k] * im[k]).sqrt() / (FFT_N as f32 * 0.25);
                    if mag > peak {
                        peak = mag;
                    }
                }
                // Slight high-frequency tilt compensation + log dB curve
                let boost = 1.0 + (b as f32 / NUM_BANDS as f32) * 1.4;
                let db = 20.0 * (peak * boost + 1e-6).log10();
                let norm = ((db + 54.0) / 50.0).clamp(0.0, 1.0) * 100.0;
                smooth[b] = smooth[b] * 0.42 + norm * 0.58;
                let v = smooth[b].round().clamp(0.0, 100.0) as u8;
                bands[b] = v;
                if v > max_b {
                    max_b = v;
                }
            }

            let mut st = out.lock().unwrap();
            st.bands = bands;
            st.active = max_b >= 3;
        }
    }
}

pub fn spawn_audio_thread(out: Arc<Mutex<AudioState>>) {
    thread::spawn(move || unsafe {
        let _ = CoInitializeEx(None, COINIT_MULTITHREADED);
        loop {
            let _ = capture_loop_once(&out);
            {
                let mut st = out.lock().unwrap();
                st.bands = [0; NUM_BANDS];
                st.active = false;
            }
            thread::sleep(Duration::from_secs(2));
        }
        #[allow(unreachable_code)]
        CoUninitialize();
    });
}
