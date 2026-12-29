#include "state.h"
#include "board_szp.h"
#include "gfx.h"
#include <Arduino.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

// ============================================================================
// Mode 3: Independent Physical Gravity Hourglass (Landscape & Portrait)
// - Cable-safe flip: flipping horizontally ROT_90 <-> ROT_270 (or shaking)
//   flips & resets the sand without ever resting on the USB-C cable!
// - Tap screen to cycle duration: 1m / 5m / 15m / 25m
// ============================================================================

static constexpr int HG_W = 48;
static constexpr int HG_H = 68;

static uint8_t s_grid[HG_H][HG_W]; // 0=empty, 1..3=sand shade, 9=glass wall
static const int s_presets_sec[4] = {60, 300, 900, 1500}; // 1m / 5m / 15m / 25m
static int s_preset_idx = 0;
static float s_remaining_s = 60.0f;
static float s_drip_accum = 0.0f;
static float s_sim_accum = 0.0f;
static float s_pulse_t = 0.0f;
static float s_grav_x = 0.0f;
static float s_shake_cd = 0.0f;
static int s_total_grains = 600;

static bool is_inside_bulb(int x, int y) {
    float cx = (HG_W - 1) * 0.5f;
    float cy = (HG_H - 1) * 0.5f;
    float dy = fabsf((float)y - cy);
    float ny = dy / cy;
    if (y <= 1 || y >= HG_H - 2) return false;
    float half_w;
    if (ny < 0.08f) {
        half_w = 1.6f;
    } else if (ny < 0.74f) {
        float t = (ny - 0.08f) / 0.66f;
        half_w = 1.6f + powf(t, 0.74f) * (cx - 3.5f);
    } else {
        half_w = cx - 2.2f;
    }
    return fabsf((float)x - cx) <= half_w;
}

static void reset_sand() {
    memset(s_grid, 0, sizeof(s_grid));
    int mid = HG_H / 2;
    s_total_grains = 0;
    for (int y = 0; y < HG_H; ++y) {
        for (int x = 0; x < HG_W; ++x) {
            if (!is_inside_bulb(x, y)) {
                s_grid[y][x] = 9;
            } else if (y < mid - 1 && y >= 8) {
                s_grid[y][x] = (uint8_t)(1 + ((x * 7 + y * 13) % 3));
                s_total_grains++;
            }
        }
    }
    if (s_total_grains < 100) s_total_grains = 500;
    s_remaining_s = (float)s_presets_sec[s_preset_idx];
    s_drip_accum = 0.0f;
}

void mode_hg_init() {
    reset_sand();
}

void mode_hg_on_tap(int x, int y) {
    (void)x; (void)y;
    s_preset_idx = (s_preset_idx + 1) % 4;
    reset_sand();
}

void mode_hg_on_rot_change(ScreenRot prev_rot, ScreenRot new_rot) {
    // Flipping 180 deg (e.g. ROT_90 <-> ROT_270 horizontally, cable-safe!) resets & flips sand
    int diff = ((int)new_rot - (int)prev_rot + 4) % 4;
    if (diff == 2) {
        reset_sand();
    }
}

static void step_sand(bool allow_neck_pass) {
    int mid = HG_H / 2;
    int cx  = HG_W / 2;
    int pref_dx = (s_grav_x > 0.16f) ? 1 : ((s_grav_x < -0.16f) ? -1 : 0);

    for (int y = HG_H - 3; y >= 2; --y) {
        bool ltr = ((y + (int)(s_pulse_t * 30)) & 1) == 0;
        for (int xi = 0; xi < HG_W; ++xi) {
            int x = ltr ? xi : (HG_W - 1 - xi);
            uint8_t v = s_grid[y][x];
            if (v < 1 || v > 3) continue;
            if (y == mid - 1 && !allow_neck_pass) continue;

            int ny = y + 1;
            int d1 = (pref_dx != 0) ? pref_dx : (((esp_random() & 1) == 0) ? -1 : 1);
            int d2 = -d1;

            if (s_grid[ny][x] == 0) {
                s_grid[ny][x] = v; s_grid[y][x] = 0;
            } else if (x + d1 >= 0 && x + d1 < HG_W && s_grid[ny][x + d1] == 0) {
                s_grid[ny][x + d1] = v; s_grid[y][x] = 0;
            } else if (x + d2 >= 0 && x + d2 < HG_W && s_grid[ny][x + d2] == 0) {
                s_grid[ny][x + d2] = v; s_grid[y][x] = 0;
            } else if (fabsf(s_grav_x) > 0.35f) {
                if (x + d1 >= 0 && x + d1 < HG_W && s_grid[y][x + d1] == 0) {
                    s_grid[y][x + d1] = v; s_grid[y][x] = 0;
                }
            }
        }
    }

    if (allow_neck_pass && s_grid[mid][cx] == 0) {
        for (int dx = -1; dx <= 1; ++dx) {
            if (s_grid[mid - 1][cx + dx] >= 1 && s_grid[mid - 1][cx + dx] <= 3) {
                s_grid[mid][cx] = s_grid[mid - 1][cx + dx];
                s_grid[mid - 1][cx + dx] = 0;
                break;
            }
        }
    }
}

void mode_hg_update(float dt, const ImuData &imu) {
    if (dt > 0.06f) dt = 0.06f;
    s_pulse_t += dt;
    if (s_shake_cd > 0.0f) s_shake_cd -= dt;

    if (imu.ok) {
        float sgx = 0.0f, sgy = 1.0f;
        bsp_imu_screen_gravity(imu, g_state.rot, sgx, sgy);
        s_grav_x = sgx;

        // Shake gently to reset hourglass without touching USB cable
        if (imu.shake > 0.90f && s_shake_cd <= 0.0f) {
            reset_sand();
            s_shake_cd = 1.2f;
        }
    }

    if (s_remaining_s > 0.0f) {
        s_remaining_s -= dt;
        if (s_remaining_s < 0.0f) s_remaining_s = 0.0f;
    }

    float grains_per_sec = (float)s_total_grains / (float)s_presets_sec[s_preset_idx];
    s_drip_accum += grains_per_sec * dt;

    s_sim_accum += dt;
    while (s_sim_accum >= 0.032f) {
        s_sim_accum -= 0.032f;
        bool allow = false;
        if (s_remaining_s <= 0.0f) allow = true;
        else if (s_drip_accum >= 1.0f) { allow = true; s_drip_accum -= 1.0f; }
        step_sand(allow);
    }
}

void mode_hg_render(GfxCanvas &gfx) {
    const int W = gfx.width();
    const int H = gfx.height();
    const bool isL = (W > H);

    gfx.fillVGradient(0, 0, W, H, 10, 9, 18, 22, 15, 28);

    const uint16_t glass_c = rgb565_be(118, 152, 194);
    const uint16_t cap_c   = rgb565_be(208, 162, 86);
    const uint16_t sand1   = rgb565_be(255, 214, 96);
    const uint16_t sand2   = rgb565_be(246, 178, 56);
    const uint16_t sand3   = rgb565_be(255, 238, 156);
    const uint16_t txt_dim = rgb565_be(142, 156, 184);

    int cell = isL ? 3 : 3; // 144 x 204 px hourglass
    int hg_pw = HG_W * cell;
    int hg_ph = HG_H * cell;
    int ox = isL ? 18 : ((W - hg_pw) / 2);
    int oy = isL ? ((H - hg_ph) / 2 - 4) : 64;

    // Brass endcaps
    gfx.fillRoundRect(ox + 4, oy - 4, hg_pw - 8, 7, 3, cap_c);
    gfx.fillRoundRect(ox + 4, oy + hg_ph - 3, hg_pw - 8, 7, 3, cap_c);

    for (int y = 0; y < HG_H; ++y) {
        for (int x = 0; x < HG_W; ++x) {
            uint8_t v = s_grid[y][x];
            int px = ox + x * cell;
            int py = oy + y * cell;
            if (v >= 1 && v <= 3) {
                uint16_t col = (v == 1) ? sand1 : (v == 2 ? sand2 : sand3);
                gfx.fillRect(px, py, cell, cell, col);
            } else if (v == 9) {
                bool adj = (x > 0 && s_grid[y][x - 1] != 9) ||
                           (x + 1 < HG_W && s_grid[y][x + 1] != 9);
                if (adj) gfx.fillRect(px, py, cell, cell, glass_c);
            }
        }
    }

    int rem = (int)ceilf(s_remaining_s);
    char tbuf[16], pbuf[16];
    if (rem <= 0) snprintf(tbuf, sizeof(tbuf), "DONE!");
    else snprintf(tbuf, sizeof(tbuf), "%02d:%02d", rem / 60, rem % 60);
    snprintf(pbuf, sizeof(pbuf), "%d MIN", s_presets_sec[s_preset_idx] / 60);

    uint16_t tcol = (rem <= 0 && ((int)(s_pulse_t * 4) & 1))
                        ? rgb565_be(255, 92, 92)
                        : rgb565_be(255, 226, 130);

    if (isL) {
        int rx = ox + hg_pw + 14;
        int rc = rx + (W - rx - 8) / 2;
        gfx.drawTextCentered(rc, 36, "HOURGLASS", txt_dim, 1);
        gfx.drawTextCentered(rc, 68, tbuf, tcol, 3);
        gfx.fillRoundRect(rc - 36, 114, 72, 22, 6, rgb565_be(28, 36, 54));
        gfx.drawRoundRect(rc - 36, 114, 72, 22, 6, cap_c);
        gfx.drawTextCentered(rc, 121, pbuf, rgb565_be(244, 248, 255), 1);

        gfx.drawTextCentered(rc, 160, "TAP: TIME", txt_dim, 1);
        gfx.drawTextCentered(rc, 176, "FLIP/SHAKE", txt_dim, 1);
        gfx.drawTextCentered(rc, 190, "TO RESET", txt_dim, 1);
    } else {
        gfx.drawTextCentered(W / 2, 12, "HOURGLASS", txt_dim, 1);
        gfx.drawTextCentered(W / 2, 28, tbuf, tcol, 3);
        gfx.drawTextCentered(W / 2, oy + hg_ph + 12, pbuf, cap_c, 1);
        gfx.drawTextCentered(W / 2, H - 24, "TAP:TIME  FLIP/SHAKE:RST", txt_dim, 1);
    }
}
