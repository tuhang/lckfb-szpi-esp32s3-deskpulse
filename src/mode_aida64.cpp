#include "state.h"
#include "gfx.h"
#include <Arduino.h>
#include <stdio.h>
#include <math.h>
#include <string.h>

static float s_anim_t = 0.0f;

static void fmt_rate(float kbs, char *buf, size_t sz) {
    if (kbs >= 1000.0f) {
        snprintf(buf, sz, "%.1fM", kbs / 1024.0f);
    } else if (kbs >= 10.0f) {
        snprintf(buf, sz, "%.0fK", kbs);
    } else if (kbs >= 0.1f) {
        snprintf(buf, sz, "%.1fK", kbs);
    } else {
        snprintf(buf, sz, "0K");
    }
}

static uint16_t heat_col(float pct) {
    if (pct >= 80.0f) return rgb565_be(255, 75, 110);
    if (pct >= 55.0f) return rgb565_be(255, 184, 48);
    return rgb565_be(46, 232, 165);
}

static void draw_btop_box(GfxCanvas &gfx, int x, int y, int w, int h,
                          uint16_t bg, uint16_t border,
                          const char *left_lbl, uint16_t lcol,
                          const char *right_lbl, uint16_t rcol) {
    gfx.drawRect(x, y, w, h, border);
    if (left_lbl && *left_lbl) {
        int lw = gfx.textWidth(left_lbl, 1);
        gfx.fillRect(x + 5, y - 3, lw + 6, 7, bg);
        gfx.drawText(x + 8, y - 3, left_lbl, lcol, 1);
    }
    if (right_lbl && *right_lbl) {
        int rw = gfx.textWidth(right_lbl, 1);
        gfx.fillRect(x + w - rw - 11, y - 3, rw + 6, 7, bg);
        gfx.drawText(x + w - rw - 8, y - 3, right_lbl, rcol, 1);
    }
}

void mode_aida64_on_tap(int x, int y) {
    (void)x; (void)y;
    g_state.mon_style = (g_state.mon_style == MonitorStyle::BTOP)
                            ? MonitorStyle::CRT
                            : MonitorStyle::BTOP;
    Serial.printf("{\"event\":\"style\",\"style\":%d}\n", (int)g_state.mon_style);
}

void mode_aida64_update(float dt) {
    s_anim_t += dt;
    if (g_state.aida.connected && (millis() - g_state.aida.last_rx_ms > 5000)) {
        g_state.aida.connected = false;
        strncpy(g_state.aida.source, "WAIT", sizeof(g_state.aida.source) - 1);
    }
}

static float get_core_val(int idx, float base_cpu, bool live) {
    if (live && idx < g_state.aida.core_count) {
        return (float)g_state.aida.core_util[idx];
    }
    float wave = 14.0f * sinf(s_anim_t * 1.4f + idx * 0.7f);
    return constrain(base_cpu + wave, 2.0f, 99.0f);
}

// ============================================================================
// Style A: btop++ Terminal Thermal Area Graph + 12-Core Heatmap + Mirror Net
// ============================================================================
static void render_btop(GfxCanvas &gfx) {
    const int W = gfx.width();
    const int H = gfx.height();
    const bool isL = (W > H);
    const bool live = g_state.aida.connected;

    const uint16_t bg     = rgb565_be(9, 13, 22);
    const uint16_t bd     = rgb565_be(43, 62, 92);
    const uint16_t track  = rgb565_be(22, 32, 51);
    const uint16_t txt_hi = rgb565_be(232, 240, 252);
    const uint16_t txt_dm = rgb565_be(120, 142, 174);
    const uint16_t cyan   = rgb565_be(56, 189, 248);
    const uint16_t mint   = rgb565_be(46, 232, 165);
    const uint16_t pink   = rgb565_be(244, 114, 182);
    const uint16_t violet = rgb565_be(167, 139, 250);
    const uint16_t amber  = rgb565_be(255, 184, 48);

    gfx.clear(bg);

    float cpu_u = live ? g_state.aida.cpu_util : (32.0f + 16.0f * sinf(s_anim_t * 1.1f));
    float cpu_t = live ? g_state.aida.cpu_temp : 54.0f;
    float gpu_u = live ? g_state.aida.gpu_util : (24.0f + 14.0f * cosf(s_anim_t * 0.8f));
    float gpu_t = live ? g_state.aida.gpu_temp : 48.0f;
    float ram_u = live ? g_state.aida.ram_util : 56.0f;
    float dl_k  = live ? g_state.aida.net_down_kbs : (850.0f + 600.0f * sinf(s_anim_t * 1.3f));
    float ul_k  = live ? g_state.aida.net_up_kbs : (180.0f + 120.0f * cosf(s_anim_t * 1.1f));

    // ---- Top Box: CPU thermal gradient waveform + 12-thread per-core bars ----
    int cx = 5, cy = 7, cw = W - 10, ch = isL ? 108 : 132;
    char lbuf[28], rbuf[36];
    if (g_state.cfg.custom_title[0]) {
        snprintf(lbuf, sizeof(lbuf), "%s %2.0f%%", g_state.cfg.custom_title, cpu_u);
    } else {
        snprintf(lbuf, sizeof(lbuf), "%s %2.0f%%", live ? g_state.aida.source : "cpu", cpu_u);
    }
    if (g_state.aida.cpu_power > 0.5f) {
        snprintf(rbuf, sizeof(rbuf), "%.1fG %.0fC %.0fW", g_state.aida.cpu_clock / 1000.0f, cpu_t, g_state.aida.cpu_power);
    } else if (cpu_t > 1.0f) {
        snprintf(rbuf, sizeof(rbuf), "%.1fG %.0fC", g_state.aida.cpu_clock / 1000.0f, cpu_t);
    } else {
        snprintf(rbuf, sizeof(rbuf), "%s", live ? g_state.aida.source : "WAIT PC");
    }
    draw_btop_box(gfx, cx, cy, cw, ch, bg, bd, lbuf, mint, rbuf, amber);

    int gx = cx + 6, gy = cy + 9;
    bool show_cores = g_state.cfg.show_cores;
    int gw = (isL && show_cores) ? 178 : (cw - 12);
    int gh = isL ? (ch - 15) : (show_cores ? 64 : (ch - 15));
    int n = Aida64Data::HIST_LEN;

    // Braille-like dotted thermal gradient area graph
    for (int i = 0; i < n; ++i) {
        int idx = (g_state.aida.hist_head + i) % n;
        float v = live ? (float)g_state.aida.cpu_hist[idx]
                       : constrain(34.0f + 22.0f * sinf(s_anim_t + i * 0.22f), 5.0f, 95.0f);
        int bh = (int)lroundf((v / 100.0f) * gh);
        int px = gx + (i * gw) / n;
        int pw = max(2, gw / n);
        for (int dy = 0; dy < bh; dy += 2) {
            float pct = (float)dy * 100.0f / (float)gh;
            uint16_t c = (pct > 72.0f) ? rgb565_be(255, 75, 110)
                       : ((pct > 45.0f) ? amber : mint);
            gfx.fillRect(px, gy + gh - dy - 2, pw - 1, 1, c);
        }
    }

    // 12-thread Per-Core Bars (optional via DisplayConfig)
    if (show_cores) {
        int px0 = isL ? (gx + gw + 8) : gx;
        int py0 = isL ? (gy + 1) : (gy + gh + 7);
        int pw0 = isL ? (cw - gw - 18) : (cw - 12);
        int cols = isL ? 2 : 3;
        int cellW = pw0 / cols;
        int rowH = isL ? 15 : 12;

        for (int i = 0; i < 12; ++i) {
            int col = i % cols, row = i / cols;
            int bx = px0 + col * cellW;
            int by = py0 + row * rowH;
            char cl[4];
            snprintf(cl, sizeof(cl), "%X", i);
            gfx.drawText(bx, by + 1, cl, txt_dm, 1);
            int barX = bx + 9;
            int barW = cellW - 13;
            float cv = get_core_val(i, cpu_u, live);
            gfx.fillRect(barX, by + 2, barW, 5, track);
            int fw = (int)lroundf((cv / 100.0f) * barW);
            if (fw > 0) gfx.fillRect(barX, by + 2, fw, 5, heat_col(cv));
        }
    }

    // ---- Lower Section: MEM/GPU/SSD + Bidirectional NET Waveform ----
    auto draw_mem_gpu_box = [&](int x, int y, int w, int h) {
        char fan_s[16];
        if (g_state.aida.fan_rpm > 0) snprintf(fan_s, sizeof(fan_s), "FAN %d", g_state.aida.fan_rpm);
        else snprintf(fan_s, sizeof(fan_s), "BAT %d%%", g_state.aida.battery_pct);
        draw_btop_box(gfx, x, y, w, h, bg, bd, "mem & gpu", violet, fan_s, txt_dm);

        char s1[24], s2[24], s3[24];
        if (live && g_state.aida.ram_total_gb > 0.1f && g_state.aida.ram_used_gb > 0.05f) {
            snprintf(s1, sizeof(s1), "%2.0f%% %.1f/%.0fG", ram_u, g_state.aida.ram_used_gb, g_state.aida.ram_total_gb);
        } else {
            snprintf(s1, sizeof(s1), "%2.0f%%", ram_u);
        }
        if (g_state.aida.gpu_power > 0.5f) snprintf(s2, sizeof(s2), "%2.0f%% %.0fC %.1fW", gpu_u, gpu_t, g_state.aida.gpu_power);
        else if (gpu_t > 1.0f) snprintf(s2, sizeof(s2), "%2.0f%% %.0fC", gpu_u, gpu_t);
        else snprintf(s2, sizeof(s2), "%2.0f%%", gpu_u);

        int kpm_v = g_state.flow.kpm;
        int kpm_pk = g_state.flow.kpm_peak;
        if (kpm_pk > 0) snprintf(s3, sizeof(s3), "%d PK:%d", kpm_v, kpm_pk);
        else snprintf(s3, sizeof(s3), "%d /m", kpm_v);
        float kpm_pct = constrain((float)kpm_v * 100.0f / 200.0f, 0.0f, 100.0f);
        uint16_t kpm_col = (kpm_v >= 140) ? rgb565_be(255, 78, 110)
                         : ((kpm_v >= 80) ? amber : mint);

        int rows_cnt = (h >= 78 && g_state.cfg.show_ssd) ? 3 : 2;
        int stepY = (h - 14) / rows_cnt;
        const char *lbls[3] = {"RAM", "GPU", "KPM"};
        const char *vals[3] = {s1, s2, s3};
        float pcts[3]       = {ram_u, gpu_u, kpm_pct};
        uint16_t cols3[3]   = {violet, cyan, kpm_col};

        for (int k = 0; k < rows_cnt; ++k) {
            int ry = y + 9 + k * stepY;
            gfx.drawText(x + 6, ry, lbls[k], cols3[k], 1);
            gfx.drawTextRight(x + w - 6, ry, vals[k], txt_hi, 1);
            int bw = w - 12;
            gfx.fillRect(x + 6, ry + 10, bw, 7, track);
            int fw = (int)lroundf(constrain(pcts[k], 0.0f, 100.0f) * bw / 100.0f);
            if (fw > 0) gfx.fillRect(x + 6, ry + 10, fw, 7, cols3[k]);
        }
    };

    auto draw_net_box = [&](int x, int y, int w, int h) {
        char dstr[12], ustr[12], hdr[28];
        fmt_rate(dl_k, dstr, sizeof(dstr));
        fmt_rate(ul_k, ustr, sizeof(ustr));
        snprintf(hdr, sizeof(hdr), "D:%s U:%s", dstr, ustr);
        draw_btop_box(gfx, x, y, w, h, bg, bd, "net", cyan, hdr, txt_hi);

        int midY = y + (h * 55) / 100;
        gfx.drawHLine(x + 5, midY, w - 10, rgb565_be(34, 50, 77));

        // Dynamic peak scaling (min 64 KB/s so small bursts still look awesome!)
        float max_d = 64.0f, max_u = 32.0f;
        for (int i = 0; i < n; ++i) {
            if (g_state.aida.net_d_hist[i] > max_d) max_d = g_state.aida.net_d_hist[i];
            if (g_state.aida.net_u_hist[i] > max_u) max_u = g_state.aida.net_u_hist[i];
        }
        int up_max_h = midY - (y + 16);
        int dn_max_h = (y + h - 12) - midY;
        int ngw = w - 10;

        for (int i = 0; i < n; ++i) {
            int idx = (g_state.aida.hist_head + i) % n;
            float dv = live ? g_state.aida.net_d_hist[idx]
                            : max(5.0f, 420.0f * (0.4f + 0.6f * sinf(s_anim_t * 1.4f + i * 0.25f)));
            float uv = live ? g_state.aida.net_u_hist[idx]
                            : max(2.0f, 110.0f * (0.4f + 0.6f * cosf(s_anim_t * 1.1f + i * 0.2f)));
            int px = x + 5 + (i * ngw) / n;
            int pw = max(2, ngw / n);
            int dh = (int)lroundf(constrain(dv / max_d, 0.0f, 1.0f) * up_max_h);
            int uh = (int)lroundf(constrain(uv / max_u, 0.0f, 1.0f) * dn_max_h);
            if (dh > 0) gfx.fillRect(px, midY - dh, pw - 1, dh, cyan);
            if (uh > 0) gfx.fillRect(px, midY + 1,  pw - 1, uh, pink);
        }

        gfx.drawText(x + 7, y + 8, "DL", cyan, 1);
        gfx.drawText(x + 7, y + h - 10, "UL", pink, 1);
    };

    if (isL) {
        int ly = cy + ch + 8;
        int lh = H - ly - 15;
        if (g_state.cfg.show_net) {
            int lw = 148;
            draw_mem_gpu_box(5, ly, lw, lh);
            draw_net_box(5 + lw + 6, ly, W - (5 + lw + 6) - 5, lh);
        } else {
            draw_mem_gpu_box(5, ly, W - 10, lh);
        }
    } else {
        int my = cy + ch + 8;
        if (g_state.cfg.show_net) {
            int mh = 80;
            draw_mem_gpu_box(5, my, W - 10, mh);
            int ny = my + mh + 6;
            int nh = H - ny - 16;
            draw_net_box(5, ny, W - 10, nh);
        } else {
            draw_mem_gpu_box(5, my, W - 10, H - my - 16);
        }
    }
}

// ============================================================================
// Style D: Retro Phosphor Green CRT Oscilloscope
// ============================================================================
static void render_crt(GfxCanvas &gfx) {
    const int W = gfx.width();
    const int H = gfx.height();
    const bool live = g_state.aida.connected;

    const uint16_t bg     = rgb565_be(4, 16, 8);
    const uint16_t grid_c = rgb565_be(12, 42, 22);
    const uint16_t phos   = rgb565_be(77, 255, 136);
    const uint16_t phos2  = rgb565_be(138, 255, 178);
    const uint16_t phos_d = rgb565_be(36, 168, 86);
    const uint16_t bar_bg = rgb565_be(11, 46, 24);

    gfx.clear(bg);

    // Oscilloscope 20px graticule grid
    for (int x = 20; x < W; x += 20) gfx.drawVLine(x, 0, H, grid_c);
    for (int y = 20; y < H; y += 20) gfx.drawHLine(0, y, W, grid_c);

    float cpu_u = live ? g_state.aida.cpu_util : (32.0f + 16.0f * sinf(s_anim_t * 1.1f));
    float cpu_t = live ? g_state.aida.cpu_temp : 54.0f;
    float gpu_u = live ? g_state.aida.gpu_util : (24.0f + 14.0f * cosf(s_anim_t * 0.8f));
    float gpu_t = live ? g_state.aida.gpu_temp : 48.0f;
    float ram_u = live ? g_state.aida.ram_util : 56.0f;
    float dl_k  = live ? g_state.aida.net_down_kbs : (850.0f + 600.0f * sinf(s_anim_t * 1.3f));
    float ul_k  = live ? g_state.aida.net_up_kbs : (180.0f + 120.0f * cosf(s_anim_t * 1.1f));

    // Top CRT telemetry header
    char hbuf[44];
    snprintf(hbuf, sizeof(hbuf), "CRT CPU:%2.0f%% %.0fC GPU:%2.0f%% %.0fC", cpu_u, cpu_t, gpu_u, gpu_t);
    gfx.drawText(6, 6, hbuf, phos, 1);

    // Upper Oscilloscope Trace: CPU + GPU
    int y_top = 18;
    int h1 = (H * 34) / 100;
    int n = Aida64Data::HIST_LEN;
    for (int i = 1; i < n; ++i) {
        int idx0 = (g_state.aida.hist_head + i - 1) % n;
        int idx1 = (g_state.aida.hist_head + i) % n;
        int x0 = 6 + ((i - 1) * (W - 12)) / (n - 1);
        int x1 = 6 + (i * (W - 12)) / (n - 1);

        float c0 = live ? g_state.aida.cpu_hist[idx0] : (34 + 22 * sinf(s_anim_t + i * 0.22f));
        float c1 = live ? g_state.aida.cpu_hist[idx1] : (34 + 22 * sinf(s_anim_t + (i + 1) * 0.22f));
        float g0 = live ? g_state.aida.gpu_hist[idx0] : (24 + 14 * cosf(s_anim_t + i * 0.2f));
        float g1 = live ? g_state.aida.gpu_hist[idx1] : (24 + 14 * cosf(s_anim_t + (i + 1) * 0.2f));

        int yc0 = y_top + h1 - (int)(constrain(c0, 0.0f, 100.0f) * h1 / 100.0f);
        int yc1 = y_top + h1 - (int)(constrain(c1, 0.0f, 100.0f) * h1 / 100.0f);
        int yg0 = y_top + h1 - (int)(constrain(g0, 0.0f, 100.0f) * h1 / 100.0f);
        int yg1 = y_top + h1 - (int)(constrain(g1, 0.0f, 100.0f) * h1 / 100.0f);

        gfx.drawLine(x0, yg0, x1, yg1, phos_d);
        gfx.drawLine(x0, yc0, x1, yc1, phos);
        gfx.drawLine(x0, yc0 + 1, x1, yc1 + 1, phos);
    }

    // Middle info rail + 12-core phosphor matrix
    int my = y_top + h1 + 8;
    char mbuf[48];
    if (live && g_state.aida.ram_used_gb > 0.05f) {
        snprintf(mbuf, sizeof(mbuf), "RAM:%2.0f%% %.1f/%.0fG KPM:%d",
                 ram_u, g_state.aida.ram_used_gb, g_state.aida.ram_total_gb, g_state.flow.kpm);
    } else {
        snprintf(mbuf, sizeof(mbuf), "RAM:%2.0f%% KPM:%d FAN:%d",
                 ram_u, g_state.flow.kpm, g_state.aida.fan_rpm);
    }
    gfx.drawText(6, my, mbuf, phos_d, 1);

    int barY = my + 12;
    int barH = 18;
    int slotW = (W - 12) / 12;
    for (int i = 0; i < 12; ++i) {
        int bx = 6 + i * slotW;
        int bw = slotW - 3;
        float cv = get_core_val(i, cpu_u, live);
        int bh = (int)lroundf((cv / 100.0f) * barH);
        gfx.fillRect(bx, barY, bw, barH, bar_bg);
        if (bh > 0) gfx.fillRect(bx, barY + barH - bh, bw, bh, phos);
    }

    // Lower Oscilloscope Trace: Network RX/TX
    int ny = barY + barH + 10;
    char dstr[12], ustr[12], nbuf[40];
    fmt_rate(dl_k, dstr, sizeof(dstr));
    fmt_rate(ul_k, ustr, sizeof(ustr));
    snprintf(nbuf, sizeof(nbuf), "NET RX:%s/S  TX:%s/S", dstr, ustr);
    gfx.drawText(6, ny, nbuf, phos, 1);

    int gy2 = ny + 11;
    int gh2 = H - gy2 - 17;
    if (gh2 > 14) {
        float max_r = 64.0f;
        for (int i = 0; i < n; ++i) {
            if (g_state.aida.net_d_hist[i] > max_r) max_r = g_state.aida.net_d_hist[i];
            if (g_state.aida.net_u_hist[i] > max_r) max_r = g_state.aida.net_u_hist[i];
        }
        for (int i = 1; i < n; ++i) {
            int idx0 = (g_state.aida.hist_head + i - 1) % n;
            int idx1 = (g_state.aida.hist_head + i) % n;
            int x0 = 6 + ((i - 1) * (W - 12)) / (n - 1);
            int x1 = 6 + (i * (W - 12)) / (n - 1);
            float d0 = live ? g_state.aida.net_d_hist[idx0] : (400 + 300 * sinf(s_anim_t + i * 0.25f));
            float d1 = live ? g_state.aida.net_d_hist[idx1] : (400 + 300 * sinf(s_anim_t + (i + 1) * 0.25f));
            float u0 = live ? g_state.aida.net_u_hist[idx0] : (100 + 80 * cosf(s_anim_t + i * 0.2f));
            float u1 = live ? g_state.aida.net_u_hist[idx1] : (100 + 80 * cosf(s_anim_t + (i + 1) * 0.2f));
            int yd0 = gy2 + gh2 - (int)(constrain(d0 / max_r, 0.0f, 1.0f) * gh2);
            int yd1 = gy2 + gh2 - (int)(constrain(d1 / max_r, 0.0f, 1.0f) * gh2);
            int yu0 = gy2 + gh2 - (int)(constrain(u0 / max_r, 0.0f, 1.0f) * gh2);
            int yu1 = gy2 + gh2 - (int)(constrain(u1 / max_r, 0.0f, 1.0f) * gh2);
            gfx.drawLine(x0, yu0, x1, yu1, phos_d);
            gfx.drawLine(x0, yd0, x1, yd1, phos2);
            gfx.drawLine(x0, yd0 + 1, x1, yd1 + 1, phos);
        }
    }

    // Subtle CRT scanline dim every 3rd row
    uint16_t *fb = gfx.buffer();
    for (int y = 0; y < H; y += 3) {
        uint16_t *row = fb + y * W;
        for (int x = 0; x < W; ++x) {
            row[x] = blend565_be(row[x], 0, 56);
        }
    }
}

void mode_aida64_render(GfxCanvas &gfx) {
    if (g_state.mon_style == MonitorStyle::BTOP) render_btop(gfx);
    else render_crt(gfx);
}
