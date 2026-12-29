#include "state.h"
#include "gfx.h"
#include <Arduino.h>
#include <math.h>
#include <stdio.h>

// ============================================================================
// Mode 6: Focus Flow KPM Tachometer + Sit Eye-Care Alert + Orca Agent Pulse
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
        gfx.drawArc(cx, cy, r, 8, 135.0f, 405.0f, track);
        if (ratio > 0.01f) {
            gfx.drawArc(cx, cy, r, 8, 135.0f, 135.0f + 270.0f * ratio, kcol);
        }
        char kbuf[12];
        snprintf(kbuf, sizeof(kbuf), "%d", (int)lroundf(s_kpm_smooth));
        gfx.drawTextCentered(cx, cy - 15, kbuf, txt_hi, 3);
        gfx.drawTextCentered(cx, cy + 12, "KPM", txt_dm, 1);
        gfx.drawTextCentered(cx, cy + 26, flow_tier(s_kpm_smooth), kcol, 1);
    };

    float sit_pct = constrain((float)g_state.flow.sit_min / (float)max(1, g_state.flow.sit_limit_min), 0.0f, 1.0f);
    uint16_t sit_col = alert ? coral : (sit_pct > 0.75f ? amber : mint);

    if (isL) {
        // Left: KPM Tachometer; Right: Sit Eye-Care + Keys + Orca Card
        gfx.drawText(10, 8, "FOCUS FLOW", kcol, 1);
        draw_tach(82, 120, 62);

        int rx = 158, rw = W - rx - 8;
        // Sit Eye-Care Card
        gfx.fillRoundRect(rx, 24, rw, 78, 10, card_bg);
        gfx.drawRoundRect(rx, 24, rw, 78, 10, alert ? coral : card_bd);
        gfx.drawText(rx + 8, 32, alert ? "STAND UP!" : "SIT / EYES", sit_col, 1);
        char sbuf[20];
        snprintf(sbuf, sizeof(sbuf), "%d/%dm", g_state.flow.sit_min, g_state.flow.sit_limit_min);
        gfx.drawTextRight(rx + rw - 8, 32, sbuf, txt_hi, 1);

        int bx = rx + 8, bw = rw - 16;
        gfx.fillRoundRect(bx, 50, bw, 10, 4, track);
        int fw = (int)(bw * sit_pct);
        if (fw >= 6) gfx.fillRoundRect(bx, 50, fw, 10, 4, sit_col);

        char tbuf[28];
        snprintf(tbuf, sizeof(tbuf), "KEYS %lu  PK %d",
                 (unsigned long)g_state.flow.keys_today, g_state.flow.kpm_peak);
        gfx.drawText(rx + 8, 70, tbuf, txt_dm, 1);
        gfx.drawText(rx + 8, 86, "TAP: RESET SIT", txt_dm, 1);

        // Orca Live Status Card
        int oy = 110;
        gfx.fillRoundRect(rx, oy, rw, 104, 10, card_bg);
        gfx.drawRoundRect(rx, oy, rw, 104, 10, g_state.flow.orca_online ? cyan : card_bd);
        gfx.fillCircle(rx + 12, oy + 13, 4, g_state.flow.orca_online ? mint : txt_dm);
        gfx.drawText(rx + 21, oy + 9, "ORCA AGENTS", cyan, 1);

        char o1[28], o2[28];
        snprintf(o1, sizeof(o1), "RUN:%d  WAIT:%d", g_state.flow.orca_running, g_state.flow.orca_waiting);
        snprintf(o2, sizeof(o2), "DONE:%d ERR:%d", g_state.flow.orca_done, g_state.flow.orca_error);
        gfx.drawText(rx + 10, oy + 32, o1, g_state.flow.orca_waiting > 0 ? amber : txt_hi, 1);
        gfx.drawText(rx + 10, oy + 48, o2, txt_dm, 1);
        gfx.drawText(rx + 10, oy + 68, "WORKSPACE:", txt_dm, 1);
        gfx.drawText(rx + 10, oy + 82, g_state.flow.orca_workspace, mint, 1);
    } else {
        gfx.drawTextCentered(W / 2, 10, "FOCUS FLOW", kcol, 1);
        draw_tach(W / 2, 92, 58);

        int sy = 166;
        gfx.fillRoundRect(10, sy, W - 20, 62, 10, card_bg);
        gfx.drawRoundRect(10, sy, W - 20, 62, 10, alert ? coral : card_bd);
        gfx.drawText(18, sy + 8, alert ? "STAND UP & REST!" : "SIT / EYE-CARE", sit_col, 1);
        char sbuf[20];
        snprintf(sbuf, sizeof(sbuf), "%d / %d MIN", g_state.flow.sit_min, g_state.flow.sit_limit_min);
        gfx.drawTextRight(W - 18, sy + 8, sbuf, txt_hi, 1);
        gfx.fillRoundRect(18, sy + 26, W - 36, 10, 4, track);
        int fw = (int)((W - 36) * sit_pct);
        if (fw >= 6) gfx.fillRoundRect(18, sy + 26, fw, 10, 4, sit_col);
        char kline[36];
        snprintf(kline, sizeof(kline), "KEYS:%lu  PEAK:%d KPM", (unsigned long)g_state.flow.keys_today, g_state.flow.kpm_peak);
        gfx.drawText(18, sy + 44, kline, txt_dm, 1);

        int oy = 236;
        gfx.fillRoundRect(10, oy, W - 20, 62, 10, card_bg);
        gfx.drawRoundRect(10, oy, W - 20, 62, 10, g_state.flow.orca_online ? cyan : card_bd);
        gfx.drawText(18, oy + 8, "ORCA AGENTS", cyan, 1);
        gfx.drawTextRight(W - 18, oy + 8, g_state.flow.orca_workspace, mint, 1);
        char o1[36];
        snprintf(o1, sizeof(o1), "RUN:%d  WAIT:%d  DONE:%d",
                 g_state.flow.orca_running, g_state.flow.orca_waiting, g_state.flow.orca_done);
        gfx.drawText(18, oy + 32, o1, g_state.flow.orca_waiting > 0 ? amber : txt_hi, 1);
    }
}
