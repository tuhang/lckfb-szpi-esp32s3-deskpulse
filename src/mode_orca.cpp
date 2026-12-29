#include "state.h"
#include "gfx.h"
#include <Arduino.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

// ============================================================================
// Mode 1: Dedicated Large-Font Orca Agent Live Dashboard
// Designed for instant glanceability on 2.0" IPS (320x240 & 240x320)
// ============================================================================

static float s_pulse_t = 0.0f;
static float s_sync_flash = 0.0f;

void mode_orca_on_tap(int x, int y) {
    (void)x; (void)y;
    s_sync_flash = 1.6f;
    Serial.println("{\"event\":\"orca_refresh\"}");
}

void mode_orca_update(float dt) {
    if (dt > 0.06f) dt = 0.06f;
    s_pulse_t += dt;
    if (s_sync_flash > 0.0f) {
        s_sync_flash = max(0.0f, s_sync_flash - dt);
    }
}

static void draw_1bit_bmp(GfxCanvas &gfx, int dst_x, int dst_y, int max_w,
                          const uint8_t *bmp, uint16_t fg) {
    const int bw = MusicData::BMP_W;
    const int bh = MusicData::BMP_H;
    const int stride = bw / 8;
    const int draw_w = min(bw, max_w);
    for (int y = 0; y < bh; ++y) {
        const uint8_t *row = bmp + y * stride;
        for (int x = 0; x < draw_w; ++x) {
            if (row[x >> 3] & (0x80 >> (x & 7))) {
                gfx.setPixel(dst_x + x, dst_y + y, fg);
            }
        }
    }
}

static void draw_big_kpi(GfxCanvas &gfx, int x, int y, int w, int h,
                         const char *label, int value,
                         uint16_t accent, bool highlight,
                         uint16_t card_bg, uint16_t card_bd,
                         uint16_t txt_hi, uint16_t txt_dm) {
    gfx.fillRoundRect(x, y, w, h, 10, card_bg);
    gfx.drawRoundRect(x, y, w, h, 10, highlight ? accent : card_bd);
    if (highlight) {
        gfx.drawRoundRect(x + 1, y + 1, w - 2, h - 2, 9, accent);
        // Subtle top accent bar
        gfx.fillRoundRect(x + 14, y + 3, w - 28, 3, 1, accent);
    }

    int cx = x + w / 2;
    gfx.drawTextCentered(cx, y + 12, label, highlight ? accent : txt_dm, 2);

    char num[12];
    snprintf(num, sizeof(num), "%d", value);
    // Scale 4 (24x32 per digit) for 1-2 digits, Scale 3 (18x24) for 3+ digits
    int sc = (value >= 100 || value <= -10) ? 3 : 4;
    int ny = y + (h - 24) / 2 + (sc == 4 ? 2 : 6);
    gfx.drawTextCentered(cx, ny, num, highlight ? txt_hi : (value > 0 ? accent : txt_dm), sc);
}

void mode_orca_render(GfxCanvas &gfx) {
    const int W = gfx.width();
    const int H = gfx.height();
    const bool isL = (W > H);

    gfx.fillVGradient(0, 0, W, H, 6, 11, 20, 12, 18, 32);

    const uint16_t card_bg = rgb565_be(15, 22, 37);
    const uint16_t card_bd = rgb565_be(38, 54, 82);
    const uint16_t txt_hi  = rgb565_be(246, 250, 255);
    const uint16_t txt_dm  = rgb565_be(134, 154, 186);
    const uint16_t mint    = rgb565_be(46, 232, 165);
    const uint16_t amber   = rgb565_be(255, 192, 48);
    const uint16_t coral   = rgb565_be(255, 78, 110);
    const uint16_t cyan    = rgb565_be(56, 189, 248);
    const uint16_t violet  = rgb565_be(176, 128, 255);

    const auto &f = g_state.flow;
    const bool online = f.orca_online;
    const int total = f.orca_running + f.orca_waiting + f.orca_done + f.orca_error;

    const char *hero_txt = "OFFLINE";
    uint16_t hero_col = txt_dm;
    if (online) {
        if (f.orca_error > 0) {
            hero_txt = "AGENT ERR";
            hero_col = coral;
        } else if (f.orca_waiting > 0) {
            hero_txt = "NEEDS YOU!";
            hero_col = amber;
        } else if (f.orca_running > 0) {
            hero_txt = "WORKING";
            hero_col = mint;
        } else {
            hero_txt = "ALL IDLE";
            hero_col = cyan;
        }
    }

    bool led_bright = !online ? false : (f.orca_waiting > 0 || f.orca_error > 0)
                                            ? (sinf(s_pulse_t * 6.0f) > -0.2f)
                                            : (sinf(s_pulse_t * 2.5f) > -0.6f);

    char poll_badge[24];
    if (s_sync_flash > 0.0f) {
        snprintf(poll_badge, sizeof(poll_badge), "SYNCING..");
    } else if (f.orca_poll_sec <= 0) {
        snprintf(poll_badge, sizeof(poll_badge), "MANUAL");
    } else {
        snprintf(poll_badge, sizeof(poll_badge), "POLL %ds", f.orca_poll_sec);
    }

    if (isL) {
        // ---- Landscape 320x240 ----
        // 1) Top Hero Banner (304x50)
        gfx.fillRoundRect(8, 8, W - 16, 50, 11, card_bg);
        gfx.drawRoundRect(8, 8, W - 16, 50, 11, online ? hero_col : card_bd);

        if (led_bright) {
            gfx.fillCircleGlow(28, 33, 6, 14, hero_col, 150);
            gfx.fillCircle(28, 33, 7, hero_col);
        } else {
            gfx.fillCircle(28, 33, 6, rgb565_be(48, 60, 82));
        }
        gfx.drawText(44, 15, "ORCA", txt_dm, 1);
        gfx.drawText(44, 27, hero_txt, hero_col, 2);

        // Right pill: active engine + total count
        char ag_buf[20];
        snprintf(ag_buf, sizeof(ag_buf), "%s", f.orca_agent[0] ? f.orca_agent : "ORCA");
        gfx.drawTextRight(W - 18, 16, ag_buf, cyan, 2);
        char tot_buf[20];
        snprintf(tot_buf, sizeof(tot_buf), "TOT %d", total);
        gfx.drawTextRight(W - 18, 38, tot_buf, txt_dm, 1);

        // 2) Middle 3 Huge KPI Cards (each 96x96)
        const int ky = 66, kh = 96, kw = 96, gap = 8;
        draw_big_kpi(gfx, 8, ky, kw, kh, "RUN", f.orca_running,
                     mint, online && f.orca_running > 0, card_bg, card_bd, txt_hi, txt_dm);

        bool show_err = (f.orca_error > 0 && f.orca_waiting == 0);
        draw_big_kpi(gfx, 8 + kw + gap, ky, kw, kh,
                     show_err ? "ERR!" : "WAIT",
                     show_err ? f.orca_error : f.orca_waiting,
                     show_err ? coral : amber,
                     online && (show_err ? f.orca_error > 0 : f.orca_waiting > 0),
                     card_bg, card_bd, txt_hi, txt_dm);

        draw_big_kpi(gfx, 8 + (kw + gap) * 2, ky, kw, kh, "DONE", f.orca_done,
                     violet, false, card_bg, card_bd, txt_hi, txt_dm);

        // 3) Bottom Active Workspace Bar (304x54)
        const int wy = 170, wh = 54;
        gfx.fillRoundRect(8, wy, W - 16, wh, 10, card_bg);
        gfx.drawRoundRect(8, wy, W - 16, wh, 10, card_bd);
        gfx.drawText(18, wy + 7, "WORKSPACE", txt_dm, 1);
        gfx.drawTextRight(W - 18, wy + 7, poll_badge,
                          s_sync_flash > 0.0f ? mint : txt_dm, 1);

        if (f.has_orca_ws_bmp) {
            draw_1bit_bmp(gfx, 18, wy + 25, W - 36, f.orca_ws_bmp, txt_hi);
        } else {
            gfx.drawText(18, wy + 24, f.orca_workspace, txt_hi, 2);
        }
    } else {
        // ---- Portrait 240x320 ----
        // 1) Top Hero Banner (224x62)
        gfx.fillRoundRect(8, 8, W - 16, 62, 11, card_bg);
        gfx.drawRoundRect(8, 8, W - 16, 62, 11, online ? hero_col : card_bd);

        if (led_bright) {
            gfx.fillCircleGlow(26, 32, 6, 13, hero_col, 150);
            gfx.fillCircle(26, 32, 7, hero_col);
        } else {
            gfx.fillCircle(26, 32, 6, rgb565_be(48, 60, 82));
        }
        gfx.drawText(42, 16, hero_txt, hero_col, 2);

        char sub_buf[28];
        snprintf(sub_buf, sizeof(sub_buf), "ORCA %s  TOT:%d",
                 f.orca_agent[0] ? f.orca_agent : "", total);
        gfx.drawText(42, 42, sub_buf, cyan, 1);

        // 2) 2x2 Huge KPI Grid (each 108x78)
        const int gx = 8, gy = 78, gw = 108, gh = 78, gap = 8;
        draw_big_kpi(gfx, gx, gy, gw, gh, "RUN", f.orca_running,
                     mint, online && f.orca_running > 0, card_bg, card_bd, txt_hi, txt_dm);
        draw_big_kpi(gfx, gx + gw + gap, gy, gw, gh, "WAIT", f.orca_waiting,
                     amber, online && f.orca_waiting > 0, card_bg, card_bd, txt_hi, txt_dm);
        draw_big_kpi(gfx, gx, gy + gh + gap, gw, gh, "DONE", f.orca_done,
                     violet, false, card_bg, card_bd, txt_hi, txt_dm);
        draw_big_kpi(gfx, gx + gw + gap, gy + gh + gap, gw, gh, "ERR", f.orca_error,
                     coral, online && f.orca_error > 0, card_bg, card_bd, txt_hi, txt_dm);

        // 3) Bottom Active Workspace Bar (224x54)
        const int wy = 250, wh = 54;
        gfx.fillRoundRect(8, wy, W - 16, wh, 10, card_bg);
        gfx.drawRoundRect(8, wy, W - 16, wh, 10, card_bd);
        gfx.drawText(16, wy + 7, "WORKSPACE", txt_dm, 1);
        gfx.drawTextRight(W - 16, wy + 7, poll_badge,
                          s_sync_flash > 0.0f ? mint : txt_dm, 1);

        if (f.has_orca_ws_bmp) {
            draw_1bit_bmp(gfx, 16, wy + 25, W - 32, f.orca_ws_bmp, txt_hi);
        } else {
            gfx.drawText(16, wy + 24, f.orca_workspace, txt_hi, 2);
        }
    }
}
