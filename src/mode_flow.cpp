#include "state.h"
#include "gfx.h"
#include <Arduino.h>
#include <math.h>
#include <stdio.h>

// ============================================================================
// Mode 6: Focus Flow KPM Tachometer + Sit Eye-Care Alert (Spacious Large UI)
// ============================================================================

static float s_kpm_smooth = 0.0f;
static float s_pulse_t = 0.0f;

void mode_flow_on_tap(int x, int y) {
    (void)x; (void)y;
    // Tap acknowledges/resets sit reminder timer
    Serial.println("{\"event\":\"sit_reset\"}");
    g_state.flow.sit_min = 0;
    g_state.flow.sit_alert = false;
}

void mode_flow_update(float dt) {
    if (dt > 0.06f) dt = 0.06f;
    s_pulse_t += dt;
    float target = (float)g_state.flow.kpm;
    s_kpm_smooth += (target - s_kpm_smooth) * (1.0f - expf(-dt * 6.0f));
}

static uint16_t flow_color(float kpm) {
    if (kpm >= 160.0f) return rgb565_be(255, 78, 118); // HYPERFLOW crimson
    if (kpm >= 95.0f)  return rgb565_be(255, 192, 48); // DEEP FLOW amber
    if (kpm >= 35.0f)  return rgb565_be(46, 232, 165); // IN FLOW emerald
    return rgb565_be(56, 189, 248);                    // WARMUP / IDLE cyan
}

static const char *flow_tier(float kpm) {
    if (kpm >= 160.0f) return "HYPERFLOW";
    if (kpm >= 95.0f)  return "DEEP FLOW";
    if (kpm >= 35.0f)  return "IN FLOW";
    if (kpm >= 5.0f)   return "WARMUP";
    return "IDLE";
}

void mode_flow_render(GfxCanvas &gfx) {
    const int W = gfx.width();
    const int H = gfx.height();
    const bool isL = (W > H);

    bool alert = g_state.flow.sit_alert;
    bool flash_red = alert && (sinf(s_pulse_t * 6.0f) > 0.0f);

    if (flash_red) {
        gfx.fillVGradient(0, 0, W, H, 38, 10, 18, 22, 8, 14);
    } else {
        gfx.fillVGradient(0, 0, W, H, 8, 12, 22, 14, 19, 34);
    }

    const uint16_t card_bg = rgb565_be(16, 23, 38);
    const uint16_t card_bd = rgb565_be(38, 54, 82);
    const uint16_t track   = rgb565_be(28, 40, 62);
    const uint16_t txt_hi  = rgb565_be(244, 248, 255);
    const uint16_t txt_dm  = rgb565_be(134, 154, 186);
    const uint16_t mint    = rgb565_be(46, 232, 165);
    const uint16_t amber   = rgb565_be(255, 192, 48);
    const uint16_t coral   = rgb565_be(255, 78, 110);
    const uint16_t cyan    = rgb565_be(56, 189, 248);

    uint16_t kcol = flow_color(s_kpm_smooth);
    float ratio = constrain(s_kpm_smooth / 220.0f, 0.0f, 1.0f);

    auto draw_tach = [&](int cx, int cy, int r) {
        gfx.drawArc(cx, cy, r, 10, 135.0f, 405.0f, track);
        if (ratio > 0.01f) {
            gfx.drawArc(cx, cy, r, 10, 135.0f, 135.0f + 270.0f * ratio, kcol);
        }
        char kbuf[12];
        int kv = (int)lroundf(s_kpm_smooth);
        snprintf(kbuf, sizeof(kbuf), "%d", kv);
        int sc = (kv >= 100) ? 3 : 4;
        gfx.drawTextCentered(cx, cy - (sc == 4 ? 18 : 14), kbuf, txt_hi, sc);
        gfx.drawTextCentered(cx, cy + 16, "KPM", txt_dm, 1);
        gfx.drawTextCentered(cx, cy + 30, flow_tier(s_kpm_smooth), kcol, 1);
    };

    float sit_pct = constrain((float)g_state.flow.sit_min / (float)max(1, g_state.flow.sit_limit_min), 0.0f, 1.0f);
    uint16_t sit_col = alert ? coral : (sit_pct > 0.75f ? amber : mint);

    if (isL) {
        // Left: Large KPM Tachometer; Right: Large Sit Eye-Care + Keys/Peak Cards
        gfx.drawText(12, 8, "FOCUS FLOW", kcol, 1);
        draw_tach(84, 124, 68);

        int rx = 166, rw = W - rx - 8;

        // Top Right: Sit Eye-Care Card
        gfx.fillRoundRect(rx, 16, rw, 100, 11, card_bg);
        gfx.drawRoundRect(rx, 16, rw, 100, 11, alert ? coral : card_bd);
        gfx.drawText(rx + 10, 26, alert ? "STAND UP!" : "SIT / EYES", sit_col, 1);

        char sbuf[20];
        snprintf(sbuf, sizeof(sbuf), "%d/%dm", g_state.flow.sit_min, g_state.flow.sit_limit_min);
        gfx.drawText(rx + 10, 44, sbuf, txt_hi, 2);

        int bx = rx + 10, bw = rw - 20;
        gfx.fillRoundRect(bx, 72, bw, 12, 5, track);
        int fw = (int)(bw * sit_pct);
        if (fw >= 6) gfx.fillRoundRect(bx, 72, fw, 12, 5, sit_col);
        gfx.drawText(rx + 10, 94, "TAP: RESET TIMER", txt_dm, 1);

        // Bottom Right: Today Keys & Peak KPM Card
        int ky = 124, kh = 96;
        gfx.fillRoundRect(rx, ky, rw, kh, 11, card_bg);
        gfx.drawRoundRect(rx, ky, rw, kh, 11, card_bd);
        gfx.drawText(rx + 10, ky + 10, "KEYS TODAY", txt_dm, 1);
        char keys_s[16];
        snprintf(keys_s, sizeof(keys_s), "%lu", (unsigned long)g_state.flow.keys_today);
        gfx.drawText(rx + 10, ky + 24, keys_s, cyan, 2);

        gfx.drawText(rx + 10, ky + 54, "PEAK KPM", txt_dm, 1);
        char pk_s[16];
        snprintf(pk_s, sizeof(pk_s), "%d", g_state.flow.kpm_peak);
        gfx.drawText(rx + 10, ky + 68, pk_s, amber, 2);
    } else {
        // Portrait 240x320
        gfx.drawTextCentered(W / 2, 10, "FOCUS FLOW", kcol, 1);
        draw_tach(W / 2, 98, 64);

        // Sit Eye-Care Card
        int sy = 178;
        gfx.fillRoundRect(10, sy, W - 20, 66, 11, card_bg);
        gfx.drawRoundRect(10, sy, W - 20, 66, 11, alert ? coral : card_bd);
        gfx.drawText(18, sy + 10, alert ? "STAND UP & REST!" : "SIT / EYE-CARE", sit_col, 1);
        char sbuf[20];
        snprintf(sbuf, sizeof(sbuf), "%d/%dm", g_state.flow.sit_min, g_state.flow.sit_limit_min);
        gfx.drawTextRight(W - 18, sy + 8, sbuf, txt_hi, 2);
        gfx.fillRoundRect(18, sy + 34, W - 36, 12, 5, track);
        int fw = (int)((W - 36) * sit_pct);
        if (fw >= 6) gfx.fillRoundRect(18, sy + 34, fw, 12, 5, sit_col);
        gfx.drawText(18, sy + 52, "TAP SCREEN TO RESET", txt_dm, 1);

        // Bottom 2-column Keys & Peak Cards
        int ky = 252, kh = 54, kw = (W - 28) / 2;
        gfx.fillRoundRect(10, ky, kw, kh, 10, card_bg);
        gfx.drawRoundRect(10, ky, kw, kh, 10, card_bd);
        gfx.drawText(18, ky + 8, "KEYS TODAY", txt_dm, 1);
        char keys_s[16];
        snprintf(keys_s, sizeof(keys_s), "%lu", (unsigned long)g_state.flow.keys_today);
        gfx.drawText(18, ky + 24, keys_s, cyan, 2);

        int px = 10 + kw + 8;
        gfx.fillRoundRect(px, ky, kw, kh, 10, card_bg);
        gfx.drawRoundRect(px, ky, kw, kh, 10, card_bd);
        gfx.drawText(px + 8, ky + 8, "PEAK KPM", txt_dm, 1);
        char pk_s[16];
        snprintf(pk_s, sizeof(pk_s), "%d", g_state.flow.kpm_peak);
        gfx.drawText(px + 8, ky + 24, pk_s, amber, 2);
    }
}
