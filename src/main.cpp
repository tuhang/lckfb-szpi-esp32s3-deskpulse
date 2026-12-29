#include <Arduino.h>
#include <string.h>
#include <stdlib.h>
#include "mbedtls/base64.h"
#include "board_szp.h"
#include "gfx.h"
#include "state.h"

AppState g_state;
static GfxCanvas s_gfx;
static ImuData s_imu;

static char s_rx_line[1088];
static size_t s_rx_len = 0;

static float s_face_down_hold = 0.0f;
static float s_face_up_hold = 0.0f;
static ScreenRot s_pending_rot = ScreenRot::ROT_90;
static float s_rot_hold = 0.0f;

// ---- Lightweight JSON extractors ----
static bool json_get_float(const char *json, const char *key, float &out) {
    char pat[32];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t') ++p;
    char *endp = nullptr;
    float v = strtof(p, &endp);
    if (endp == p) return false;
    out = v;
    return true;
}

static bool json_get_int(const char *json, const char *key, int &out) {
    float f = 0;
    if (!json_get_float(json, key, f)) return false;
    out = (int)lroundf(f);
    return true;
}

static bool json_get_str(const char *json, const char *key, char *out, size_t max_len) {
    char pat[32];
    snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < max_len) out[i++] = *p++;
    out[i] = '\0';
    return true;
}

static bool json_decode_b64_field(const char *json, const char *key, uint8_t *dst, size_t max_bytes, size_t &out_len) {
    char pat[32];
    snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    const char *end = strchr(p, '"');
    if (!end || end == p) { out_len = 0; return true; }
    size_t b64_len = (size_t)(end - p);
    return mbedtls_base64_decode(dst, max_bytes, &out_len, (const unsigned char *)p, b64_len) == 0;
}

static void json_parse_u8_array(const char *json, const char *key_prefix, uint8_t *dst, int max_n, int &out_cnt) {
    const char *p = strstr(json, key_prefix);
    if (!p) return;
    p += strlen(key_prefix);
    int idx = 0;
    while (*p && *p != ']' && idx < max_n) {
        while (*p == ' ' || *p == ',') ++p;
        if (*p == ']' || !*p) break;
        char *endp = nullptr;
        long v = strtol(p, &endp, 10);
        if (endp == p) break;
        dst[idx++] = (uint8_t)constrain((int)v, 0, 100);
        p = endp;
    }
    if (idx > 0) out_cnt = idx;
}

static void apply_rotation(ScreenRot next_rot) {
    if (next_rot == g_state.rot) return;
    ScreenRot prev = g_state.rot;
    g_state.rot = next_rot;
    bsp_lcd_set_rotation(next_rot);
    s_gfx.setSize(bsp_lcd_width(), bsp_lcd_height());

    if (g_state.mode == AppMode::LIQUID) mode_liquid_on_rot_change();
    if (g_state.mode == AppMode::HOURGLASS) mode_hg_on_rot_change(prev, next_rot);

    Serial.printf("{\"event\":\"rot\",\"rot\":%d,\"w\":%d,\"h\":%d}\n",
                  (int)next_rot, bsp_lcd_width(), bsp_lcd_height());
}

static void switch_mode(AppMode next_mode) {
    if (next_mode == g_state.mode) return;
    if (g_state.mode == AppMode::CAMERA) mode_camera_exit();
    g_state.mode = next_mode;
    if (g_state.mode == AppMode::CAMERA) mode_camera_enter();
    Serial.printf("{\"event\":\"mode\",\"mode\":%d}\n", (int)g_state.mode);
}

static void handle_serial_json(const char *line) {
    if (line[0] != '{') return;

    // Fast path 1: 20-band WASAPI FFT spectrum (~15-20Hz)
    if (strstr(line, "\"fft\":[")) {
        int cnt = 0;
        json_parse_u8_array(line, "\"fft\":[", g_state.music.bands, MusicData::BANDS, cnt);
        if (cnt > 0) g_state.music.last_fft_ms = millis();
        return;
    }

    // Fast path 2: Album cover 64x64 RGB565 chunk (512 bytes raw per chunk, 16 chunks = 8192 bytes)
    int cov_i = -2;
    if (json_get_int(line, "cov_i", cov_i)) {
        if (cov_i < 0) {
            g_state.music.has_cover = false;
        } else if (cov_i < 16 && g_state.music.cover_rgb565) {
            uint8_t *base = (uint8_t *)g_state.music.cover_rgb565 + cov_i * 512;
            size_t out_len = 0;
            if (json_decode_b64_field(line, "d", base, 512, out_len) && cov_i == 15) {
                g_state.music.has_cover = true;
            }
        }
        return;
    }

    // Fast path 3: CJK Title / Lyric 224x16 1-bit bitmap (448 bytes raw)
    if (strstr(line, "\"b_title\":")) {
        size_t olen = 0;
        if (json_decode_b64_field(line, "b_title", g_state.music.title_bmp, MusicData::BMP_BYTES, olen)) {
            g_state.music.has_title_bmp = (olen == MusicData::BMP_BYTES);
        }
        return;
    }
    if (strstr(line, "\"b_lyric\":")) {
        size_t olen = 0;
        if (json_decode_b64_field(line, "b_lyric", g_state.music.lyric_bmp, MusicData::BMP_BYTES, olen)) {
            g_state.music.has_lyric_bmp = (olen == MusicData::BMP_BYTES);
        }
        return;
    }
    if (strstr(line, "\"b_orca_ws\":")) {
        size_t olen = 0;
        if (json_decode_b64_field(line, "b_orca_ws", g_state.flow.orca_ws_bmp, MusicData::BMP_BYTES, olen)) {
            g_state.flow.has_orca_ws_bmp = (olen == MusicData::BMP_BYTES);
        }
        return;
    }

    float v = 0;
    int iv = 0;
    bool got_aida = false;
    if (json_get_float(line, "cpu_u", v)) { g_state.aida.cpu_util = v; got_aida = true; }
    if (json_get_float(line, "cpu_t", v)) { g_state.aida.cpu_temp = v; got_aida = true; }
    if (json_get_float(line, "cpu_c", v)) { g_state.aida.cpu_clock = v; }
    if (json_get_float(line, "cpu_w", v)) { g_state.aida.cpu_power = v; }
    if (json_get_float(line, "gpu_u", v)) { g_state.aida.gpu_util = v; got_aida = true; }
    if (json_get_float(line, "gpu_t", v)) { g_state.aida.gpu_temp = v; }
    if (json_get_float(line, "gpu_v", v)) { g_state.aida.gpu_vram = v; }
    if (json_get_float(line, "gpu_w", v)) { g_state.aida.gpu_power = v; }
    if (json_get_float(line, "ram_u", v)) { g_state.aida.ram_util = v; }
    if (json_get_float(line, "ram_g", v)) { g_state.aida.ram_used_gb = v; }
    if (json_get_float(line, "ram_t", v)) { g_state.aida.ram_total_gb = v; }
    if (json_get_float(line, "ssd_u", v)) { g_state.aida.ssd_util = v; }
    if (json_get_float(line, "ssd_t", v)) { g_state.aida.ssd_temp = v; }
    if (json_get_float(line, "ssd_r", v)) { g_state.aida.ssd_read = v; }
    if (json_get_float(line, "ssd_w", v)) { g_state.aida.ssd_write = v; }
    if (json_get_int(line, "fan", iv))    { g_state.aida.fan_rpm = iv; }
    if (json_get_float(line, "net_dk", v)){ g_state.aida.net_down_kbs = v; }
    if (json_get_float(line, "net_uk", v)){ g_state.aida.net_up_kbs = v; }
    if (json_get_int(line, "bat", iv))    { g_state.aida.battery_pct = iv; }
    if (json_get_int(line, "ac", iv))     { g_state.aida.ac_online = (iv != 0); }
    json_get_str(line, "src", g_state.aida.source, sizeof(g_state.aida.source));
    json_parse_u8_array(line, "\"c\":[", g_state.aida.core_util, Aida64Data::MAX_CORES, g_state.aida.core_count);

    if (got_aida) {
        g_state.aida.connected = true;
        g_state.aida.last_rx_ms = millis();
        int idx = g_state.aida.hist_head;
        g_state.aida.cpu_hist[idx] = (uint8_t)constrain((int)lroundf(g_state.aida.cpu_util), 0, 100);
        g_state.aida.gpu_hist[idx] = (uint8_t)constrain((int)lroundf(g_state.aida.gpu_util), 0, 100);
        g_state.aida.net_d_hist[idx] = max(0.0f, g_state.aida.net_down_kbs);
        g_state.aida.net_u_hist[idx] = max(0.0f, g_state.aida.net_up_kbs);
        g_state.aida.hist_head = (idx + 1) % Aida64Data::HIST_LEN;
    }

    // AI Quota
    if (json_get_float(line, "ai_q", v))  { g_state.quota.ai_quota_pct = v; }
    if (json_get_float(line, "tok_p", v)) { g_state.quota.token_pct = v; }
    if (json_get_int(line, "tok_k", iv))  { g_state.quota.tokens_k = iv; }
    json_get_str(line, "model", g_state.quota.model_name, sizeof(g_state.quota.model_name));
    json_get_str(line, "reset", g_state.quota.reset_in, sizeof(g_state.quota.reset_in));

    // Media metadata
    if (json_get_int(line, "m_st", iv))  { g_state.music.playing = (iv == 1); g_state.music.active = (iv >= 0); }
    if (json_get_int(line, "m_pos", iv)) { g_state.music.pos_sec = iv; }
    if (json_get_int(line, "m_dur", iv)) { g_state.music.dur_sec = iv; }
    json_get_str(line, "m_t", g_state.music.title_ascii, sizeof(g_state.music.title_ascii));
    json_get_str(line, "m_a", g_state.music.artist_ascii, sizeof(g_state.music.artist_ascii));

    // Focus Flow + Orca telemetry
    if (json_get_int(line, "kpm", iv))     { g_state.flow.kpm = iv; if (iv > g_state.flow.kpm_peak) g_state.flow.kpm_peak = iv; }
    if (json_get_int(line, "k_day", iv))   { g_state.flow.keys_today = (uint32_t)max(0, iv); }
    if (json_get_int(line, "sit_m", iv))   { g_state.flow.sit_min = iv; }
    if (json_get_int(line, "sit_lim", iv)) { g_state.flow.sit_limit_min = max(1, iv); }
    if (json_get_int(line, "sit_al", iv))  { g_state.flow.sit_alert = (iv != 0); }
    if (json_get_int(line, "orca_on", iv))  { g_state.flow.orca_online = (iv != 0); }
    if (json_get_int(line, "orca_r", iv))   { g_state.flow.orca_running = iv; }
    if (json_get_int(line, "orca_w", iv))   { g_state.flow.orca_waiting = iv; }
    if (json_get_int(line, "orca_d", iv))   { g_state.flow.orca_done = iv; }
    if (json_get_int(line, "orca_e", iv))   { g_state.flow.orca_error = iv; }
    if (json_get_int(line, "orca_int", iv)) { g_state.flow.orca_poll_sec = iv; }
    json_get_str(line, "orca_ag", g_state.flow.orca_agent, sizeof(g_state.flow.orca_agent));
    json_get_str(line, "orca_ws", g_state.flow.orca_workspace, sizeof(g_state.flow.orca_workspace));

    // DND Traffic Light
    char dnd_s[16] = "";
    if (json_get_str(line, "dnd", dnd_s, sizeof(dnd_s))) {
        if (strcmp(dnd_s, "GREEN") == 0) g_state.dnd.state = DndState::GREEN;
        else if (strcmp(dnd_s, "YELLOW") == 0) g_state.dnd.state = DndState::YELLOW;
        else if (strcmp(dnd_s, "RED") == 0) g_state.dnd.state = DndState::RED;
    }
    json_get_str(line, "dnd_lbl", g_state.dnd.label, sizeof(g_state.dnd.label));
    json_get_str(line, "dnd_sub", g_state.dnd.sublabel, sizeof(g_state.dnd.sublabel));

    // Remote controls & DisplayConfig
    if (json_get_int(line, "set_mode", iv) && iv >= 0 && iv < (int)AppMode::COUNT) switch_mode((AppMode)iv);
    if (json_get_int(line, "set_style", iv)) g_state.mon_style = (iv == 1) ? MonitorStyle::CRT : MonitorStyle::BTOP;
    if (json_get_int(line, "auto_rot", iv))  g_state.cfg.auto_rotate = (iv != 0);
    if (json_get_int(line, "rot_inv", iv))   g_state.cfg.rot_invert = (iv != 0);
    if (json_get_int(line, "set_rot", iv) && iv >= 0 && iv <= 3) apply_rotation((ScreenRot)iv);
    if (json_get_int(line, "bright", iv)) {
        g_state.cfg.brightness = (uint8_t)constrain(iv, 5, 100);
        if (!g_state.dnd.muted_face_down) bsp_lcd_set_brightness(g_state.cfg.brightness);
    }
    if (json_get_int(line, "show_cores", iv)) g_state.cfg.show_cores = (iv != 0);
    if (json_get_int(line, "show_net", iv))   g_state.cfg.show_net = (iv != 0);
    if (json_get_int(line, "show_ssd", iv))   g_state.cfg.show_ssd = (iv != 0);
    if (json_get_int(line, "orca_auto", iv))  g_state.cfg.orca_auto_dnd = (iv != 0);
    json_get_str(line, "title", g_state.cfg.custom_title, sizeof(g_state.cfg.custom_title));
    if (json_get_int(line, "shutter", iv) && iv == 1) {
        if (g_state.mode != AppMode::CAMERA) switch_mode(AppMode::CAMERA);
        mode_camera_trigger_shutter();
    }
    if (json_get_int(line, "get_imu", iv) && iv == 1) {
        Serial.printf("{\"event\":\"imu\",\"ax\":%.3f,\"ay\":%.3f,\"az\":%.3f,\"rot\":%d}\n",
                      s_imu.ax, s_imu.ay, s_imu.az, (int)g_state.rot);
    }
}

static void poll_serial() {
    while (Serial.available() > 0) {
        char c = (char)Serial.read();
        if (c == '\n' || c == '\r') {
            if (s_rx_len > 0) {
                s_rx_line[s_rx_len] = '\0';
                handle_serial_json(s_rx_line);
                s_rx_len = 0;
            }
        } else if (s_rx_len + 1 < sizeof(s_rx_line)) {
            s_rx_line[s_rx_len++] = c;
        } else {
            s_rx_len = 0;
        }
    }
}

static void poll_boot_button() {
    static bool last_down = false;
    static uint32_t press_ms = 0;
    bool down = (digitalRead(PIN_BOOT_BTN) == LOW);
    uint32_t now = millis();

    if (down && !last_down) {
        last_down = true;
        press_ms = now;
    } else if (!down && last_down) {
        last_down = false;
        uint32_t dur = now - press_ms;
        if (dur > 35) {
            if (g_state.mode == AppMode::CAMERA && dur >= 450) {
                // In Camera mode: tap screen or long-press BOOT to shoot; short-press BOOT always cycles page!
                mode_camera_trigger_shutter();
            } else {
                uint8_t next = ((uint8_t)g_state.mode + 1) % (uint8_t)AppMode::COUNT;
                switch_mode((AppMode)next);
            }
        }
    }
}

static void draw_mode_dots(GfxCanvas &gfx) {
    int n = (int)AppMode::COUNT;
    int spacing = 11;
    int start_x = gfx.width() / 2 - ((n - 1) * spacing) / 2;
    int y = gfx.height() - 6;
    for (int i = 0; i < n; ++i) {
        bool active = (i == (int)g_state.mode);
        gfx.fillCircle(start_x + i * spacing, y, active ? 3 : 2,
                       active ? rgb565_be(240, 248, 255) : rgb565_be(68, 86, 114));
    }
}

void setup() {
    // Crucial: default ESP32 HardwareSerial RX buffer is only 256B, which overflows
    // during 60MHz LCD DMA flush when receiving 500-700B JSON/cover/bitmap packets!
    Serial.setRxBufferSize(4096);
    Serial.begin(460800);
    delay(250);

    bool ok = bsp_init();
    g_state.sd_ok = bsp_sd_available();
    bool gfx_ok = s_gfx.init();

    bsp_imu_read(s_imu);
    if (s_imu.ok) {
        ScreenRot boot_rot = bsp_imu_detect_rot(s_imu, ScreenRot::ROT_90, 0.55f);
        g_state.rot = boot_rot;
        s_pending_rot = boot_rot;
        bsp_lcd_set_rotation(boot_rot);
        s_gfx.setSize(bsp_lcd_width(), bsp_lcd_height());
    }

    mode_liquid_init();
    mode_hg_init();
    mode_music_init();

    Serial.printf("{\"event\":\"boot\",\"bsp\":%d,\"gfx\":%d,\"sd\":%d,\"psram\":%u,\"rot\":%d}\n",
                  ok ? 1 : 0, gfx_ok ? 1 : 0, g_state.sd_ok ? 1 : 0,
                  (unsigned)ESP.getPsramSize(), (int)g_state.rot);
}

void loop() {
    static uint32_t last_ms = millis();
    uint32_t now = millis();
    float dt = (now - last_ms) / 1000.0f;
    last_ms = now;
    if (dt < 0.001f) dt = 0.001f;
    if (dt > 0.1f)   dt = 0.1f;

    poll_serial();
    poll_boot_button();
    bsp_imu_read(s_imu);

    if (s_imu.ok) {
        bool face_down = (s_imu.az < -0.82f && fabsf(s_imu.ax) < 0.42f && fabsf(s_imu.ay) < 0.42f);
        if (face_down) {
            s_face_down_hold += dt;
            s_face_up_hold = 0.0f;
            if (!g_state.dnd.muted_face_down && s_face_down_hold > 0.65f) {
                g_state.dnd.muted_face_down = true;
                bsp_lcd_set_brightness(0);
                Serial.println("{\"event\":\"flip_mute\",\"muted\":true}");
            }
        } else {
            s_face_up_hold += dt;
            s_face_down_hold = 0.0f;
            if (g_state.dnd.muted_face_down && s_face_up_hold > 0.30f) {
                g_state.dnd.muted_face_down = false;
                bsp_lcd_set_brightness(g_state.cfg.brightness);
                Serial.println("{\"event\":\"flip_mute\",\"muted\":false}");
            }
        }

        if (g_state.cfg.auto_rotate) {
            float rot_thresh = (g_state.mode == AppMode::LIQUID) ? 0.78f : 0.52f;
            ScreenRot want = bsp_imu_detect_rot(s_imu, g_state.rot, rot_thresh);
            if (g_state.cfg.rot_invert) {
                want = (ScreenRot)(((int)want + 2) % 4);
            }
            if (want != g_state.rot) {
                if (want == s_pending_rot) {
                    s_rot_hold += dt;
                    if (s_rot_hold >= 0.42f) {
                        apply_rotation(want);
                        s_rot_hold = 0.0f;
                    }
                } else {
                    s_pending_rot = want;
                    s_rot_hold = 0.0f;
                }
            } else {
                s_pending_rot = g_state.rot;
                s_rot_hold = 0.0f;
            }
        }
    }

    TouchEvent tev = bsp_touch_poll();
    if (tev.gesture == Gesture::SWIPE_LEFT) {
        uint8_t next = ((uint8_t)g_state.mode + 1) % (uint8_t)AppMode::COUNT;
        switch_mode((AppMode)next);
    } else if (tev.gesture == Gesture::SWIPE_RIGHT) {
        uint8_t prev = ((uint8_t)g_state.mode + (uint8_t)AppMode::COUNT - 1) % (uint8_t)AppMode::COUNT;
        switch_mode((AppMode)prev);
    } else if (tev.gesture == Gesture::TAP) {
        switch (g_state.mode) {
            case AppMode::AIDA64:    mode_aida64_on_tap(tev.x, tev.y); break;
            case AppMode::ORCA:      mode_orca_on_tap(tev.x, tev.y); break;
            case AppMode::LIQUID:    mode_liquid_on_tap(tev.x, tev.y); break;
            case AppMode::DND:       mode_dnd_on_tap(tev.x, tev.y); break;
            case AppMode::HOURGLASS: mode_hg_on_tap(tev.x, tev.y); break;
            case AppMode::CAMERA:    mode_camera_trigger_shutter(); break;
            case AppMode::MUSIC:     mode_music_on_tap(tev.x, tev.y); break;
            case AppMode::FLOW:      mode_flow_on_tap(tev.x, tev.y); break;
            default: break;
        }
    }

    if (!g_state.dnd.muted_face_down) {
        switch (g_state.mode) {
            case AppMode::AIDA64:    mode_aida64_update(dt); mode_aida64_render(s_gfx); break;
            case AppMode::ORCA:      mode_orca_update(dt); mode_orca_render(s_gfx); break;
            case AppMode::LIQUID:    mode_liquid_update(dt, s_imu); mode_liquid_render(s_gfx); break;
            case AppMode::DND:       mode_dnd_update(dt); mode_dnd_render(s_gfx); break;
            case AppMode::HOURGLASS: mode_hg_update(dt, s_imu); mode_hg_render(s_gfx); break;
            case AppMode::CAMERA:    mode_camera_update(dt); mode_camera_render(s_gfx); break;
            case AppMode::MUSIC:     mode_music_update(dt); mode_music_render(s_gfx); break;
            case AppMode::FLOW:      mode_flow_update(dt); mode_flow_render(s_gfx); break;
            default: break;
        }
        draw_mode_dots(s_gfx);
        bsp_lcd_flush(s_gfx.buffer());
        poll_serial();
    } else {
        delay(40);
    }
}
