#include "state.h"
#include "gfx.h"
#include <Arduino.h>
#include <math.h>
#include <string.h>

// ============================================================================
// Mode 2: Independent Traffic Light / DND Signal (Landscape & Portrait)
// ============================================================================

static float s_pulse_t = 0.0f;

static void apply_dnd_labels() {
    if (g_state.dnd.state == DndState::GREEN) {
        strcpy(g_state.dnd.label, "AVAILABLE");
        strcpy(g_state.dnd.sublabel, "OPEN TO CHAT");
    } else if (g_state.dnd.state == DndState::YELLOW) {
        strcpy(g_state.dnd.label, "FOCUSING");
        strcpy(g_state.dnd.sublabel, "WAIT / APPROVAL");
    } else {
        strcpy(g_state.dnd.label, "DO NOT DISTURB");
        strcpy(g_state.dnd.sublabel, "ON AIR / BUSY");
    }
}

void mode_dnd_on_tap(int x, int y) {
    (void)x; (void)y;
    uint8_t next = ((uint8_t)g_state.dnd.state + 1) % 3;
    g_state.dnd.state = (DndState)next;
    apply_dnd_labels();
    const char *sname = (g_state.dnd.state == DndState::GREEN) ? "GREEN"
                      : (g_state.dnd.state == DndState::YELLOW) ? "YELLOW" : "RED";
    Serial.printf("{\"event\":\"dnd\",\"state\":\"%s\"}\n", sname);
}

void mode_dnd_update(float dt) {
    s_pulse_t += dt;
}

static void draw_lens(GfxCanvas &gfx, int cx, int cy, int r,
                      uint8_t cr, uint8_t cg, uint8_t cb, bool active) {
    gfx.fillCircle(cx, cy, r + 4, rgb565_be(14, 18, 26));
    gfx.drawCircle(cx, cy, r + 4, rgb565_be(48, 58, 76));

    if (active) {
        uint16_t main_c = rgb565_be(cr, cg, cb);
        uint16_t hot_c  = rgb565_be(
            (uint8_t)min(255, cr + 90),
            (uint8_t)min(255, cg + 90),
            (uint8_t)min(255, cb + 90));
        gfx.fillCircleGlow(cx, cy, r - 2, r + 18, main_c, 150);
        gfx.fillCircle(cx, cy, r, main_c);
        gfx.fillCircleGlow(cx - 2, cy - 2, r / 3, r - 3, hot_c, 190);
        gfx.fillCircle(cx - r / 3, cy - r / 3, r / 4, rgb565_be(255, 255, 255));
    } else {
        gfx.fillCircle(cx, cy, r, rgb565_be(cr / 8, cg / 8, cb / 8));
        gfx.drawCircle(cx, cy, r - 2, rgb565_be(cr / 5, cg / 5, cb / 5));
        gfx.fillCircle(cx - r / 3, cy - r / 3, r / 6, rgb565_be(45, 52, 66));
    }
}

void mode_dnd_render(GfxCanvas &gfx) {
    const int W = gfx.width();
    const int H = gfx.height();
    const bool isL = (W > H);

    gfx.fillVGradient(0, 0, W, H, 8, 10, 16, 14, 17, 26);

    const uint16_t txt_hi  = rgb565_be(244, 248, 255);
    const uint16_t txt_dim = rgb565_be(134, 152, 180);

    bool is_red    = (g_state.dnd.state == DndState::RED);
    bool is_yellow = (g_state.dnd.state == DndState::YELLOW);
    bool is_green  = (g_state.dnd.state == DndState::GREEN);
    bool yellow_lit = is_yellow && (sinf(s_pulse_t * 5.0f) > -0.35f);

    uint16_t accent = is_red ? rgb565_be(255, 84, 98)
                    : (is_yellow ? rgb565_be(255, 206, 62) : rgb565_be(54, 242, 156));

    gfx.drawTextCentered(W / 2, 10, "SIGNAL LIGHT", txt_dim, 1);

    if (isL) {
        // Sleek horizontal 3-lens studio / F1 light bar
        int hx = 28, hy = 34, hw = W - 56, hh = 104;
        gfx.fillRoundRect(hx, hy, hw, hh, 26, rgb565_be(22, 27, 38));
        gfx.drawRoundRect(hx, hy, hw, hh, 26, rgb565_be(64, 78, 102));
        gfx.drawRoundRect(hx + 2, hy + 2, hw - 4, hh - 4, 24, rgb565_be(34, 42, 58));

        int cy = hy + hh / 2;
        draw_lens(gfx, hx + 48,        cy, 27, 255, 56,  72,  is_red);
        draw_lens(gfx, W / 2,          cy, 27, 255, 198, 36,  yellow_lit);
        draw_lens(gfx, hx + hw - 48,   cy, 27, 38,  238, 142, is_green);

        gfx.drawTextCentered(W / 2, 156, g_state.dnd.label, accent, 2);
        gfx.drawTextCentered(W / 2, 180, g_state.dnd.sublabel, txt_hi, 1);
        gfx.drawTextCentered(W / 2, H - 24, "TAP TO SWITCH STATE", txt_dim, 1);
    } else {
        // Classic vertical traffic light
        int hx = 68, hy = 26, hw = 104, hh = 208;
        gfx.fillRoundRect(hx, hy, hw, hh, 24, rgb565_be(22, 27, 38));
        gfx.drawRoundRect(hx, hy, hw, hh, 24, rgb565_be(64, 78, 102));
        gfx.drawRoundRect(hx + 2, hy + 2, hw - 4, hh - 4, 22, rgb565_be(34, 42, 58));

        draw_lens(gfx, W / 2, hy + 38,  24, 255, 56,  72,  is_red);
        draw_lens(gfx, W / 2, hy + 104, 24, 255, 198, 36,  yellow_lit);
        draw_lens(gfx, W / 2, hy + 170, 24, 38,  238, 142, is_green);

        gfx.drawTextCentered(W / 2, 248, g_state.dnd.label, accent, 2);
        gfx.drawTextCentered(W / 2, 270, g_state.dnd.sublabel, txt_hi, 1);
        gfx.drawTextCentered(W / 2, H - 24, "TAP TO SWITCH STATE", txt_dim, 1);
    }
}
