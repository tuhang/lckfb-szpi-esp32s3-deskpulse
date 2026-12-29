#include "state.h"
#include "board_szp.h"
#include "gfx.h"
#include <Arduino.h>
#include <math.h>
#include <stdio.h>

// ============================================================================
// Mode 1: Gravity Glowing Liquid Vessel (Landscape 320x240 & Portrait 240x320)
// ============================================================================

static constexpr int WAVE_N = 56;

struct Bubble {
    float x;     // normalized 0..1
    float y;     // normalized 0..1 (0=top, 1=bottom)
    float r;     // radius px
    float speed; // normalized height/sec
    float phase;
};

static uint8_t s_submode = 0; // 0 = AI Quota, 1 = Token Burn, 2 = PC Battery
static float s_wave_h[WAVE_N] = {0};
static float s_wave_v[WAVE_N] = {0};
static float s_tilt_smooth = 0.0f;
static float s_prev_tilt = 0.0f;
static float s_level_smooth = 0.76f;
static float s_time = 0.0f;
static Bubble s_bubbles[18];

static float get_target_ratio() {
    if (s_submode == 0) return constrain(g_state.quota.ai_quota_pct, 0.0f, 100.0f) / 100.0f;
    if (s_submode == 1) return constrain(g_state.quota.token_pct, 0.0f, 100.0f) / 100.0f;
    return constrain((float)g_state.aida.battery_pct, 0.0f, 100.0f) / 100.0f;
}

void mode_liquid_init() {
    for (int i = 0; i < WAVE_N; ++i) {
        s_wave_h[i] = 0.0f;
        s_wave_v[i] = 0.0f;
    }
    for (int i = 0; i < 18; ++i) {
        s_bubbles[i].x = 0.08f + (esp_random() % 84) * 0.01f;
        s_bubbles[i].y = 0.25f + (esp_random() % 72) * 0.01f;
        s_bubbles[i].r = 1.6f + (esp_random() % 28) * 0.1f;
        s_bubbles[i].speed = 0.12f + (esp_random() % 18) * 0.01f;
        s_bubbles[i].phase = (esp_random() % 628) * 0.01f;
    }
}

void mode_liquid_on_tap(int x, int y) {
    (void)x; (void)y;
    s_submode = (s_submode + 1) % 3;
    for (int i = 0; i < WAVE_N; ++i) {
        s_wave_v[i] += sinf(i * 0.42f) * 65.0f;
    }
}

void mode_liquid_on_rot_change() {
    for (int i = 0; i < WAVE_N; ++i) {
        s_wave_v[i] += cosf(i * 0.35f) * 48.0f;
    }
}

void mode_liquid_update(float dt, const ImuData &imu) {
    if (dt > 0.06f) dt = 0.06f;
    s_time += dt;

    float target_level = get_target_ratio();
    s_level_smooth += (target_level - s_level_smooth) * (1.0f - expf(-dt * 4.0f));

    // Project real gravity into current screen coordinates
    float raw_tilt = 0.0f;
    if (imu.ok) {
        float sgx = 0.0f, sgy = 1.0f;
        bsp_imu_screen_gravity(imu, g_state.rot, sgx, sgy);
        float denom = fabsf(sgy) + 0.18f;
        raw_tilt = constrain(sgx / denom, -1.1f, 1.1f);
    } else {
        raw_tilt = 0.10f * sinf(s_time * 1.2f);
    }

    s_tilt_smooth += (raw_tilt - s_tilt_smooth) * (1.0f - expf(-dt * 9.0f));
    float tilt_vel = (s_tilt_smooth - s_prev_tilt) / (dt > 0.001f ? dt : 0.02f);
    s_prev_tilt = s_tilt_smooth;

    float impulse = constrain(tilt_vel * 16.0f, -90.0f, 90.0f);
    if (imu.ok && imu.shake > 0.22f) {
        float s_imp = constrain(imu.shake * 55.0f, 0.0f, 90.0f);
        s_wave_v[esp_random() % WAVE_N] -= s_imp;
    }
    s_wave_v[1]          -= impulse * dt * 20.0f;
    s_wave_v[WAVE_N - 2] += impulse * dt * 20.0f;
    s_wave_v[WAVE_N / 2] += sinf(s_time * 2.8f) * 3.5f * dt;

    const float k_spring = 42.0f, k_spread = 110.0f, k_damp = 2.6f;
    float next_v[WAVE_N];
    for (int i = 0; i < WAVE_N; ++i) {
        float left  = (i > 0) ? s_wave_h[i - 1] : s_wave_h[i];
        float right = (i < WAVE_N - 1) ? s_wave_h[i + 1] : s_wave_h[i];
        float acc = -k_spring * s_wave_h[i] + k_spread * (left + right - 2.0f * s_wave_h[i]) - k_damp * s_wave_v[i];
        next_v[i] = s_wave_v[i] + acc * dt;
    }
    for (int i = 0; i < WAVE_N; ++i) {
        s_wave_v[i] = next_v[i];
        s_wave_h[i] = constrain(s_wave_h[i] + s_wave_v[i] * dt, -24.0f, 24.0f);
    }

    float surf_base = 1.0f - s_level_smooth;
    for (int i = 0; i < 18; ++i) {
        Bubble &b = s_bubbles[i];
        b.y -= b.speed * dt;
        b.x += (-s_tilt_smooth * 0.12f + sinf(s_time * 2.5f + b.phase) * 0.05f) * dt;
        b.x = constrain(b.x, 0.05f, 0.95f);
        float surf_y = surf_base + (b.x - 0.5f) * s_tilt_smooth * 0.36f;
        if (b.y < surf_y + 0.03f || b.y > 0.98f) {
            b.y = 0.94f - (esp_random() % 10) * 0.01f;
            b.x = 0.07f + (esp_random() % 86) * 0.01f;
        }
    }
}

void mode_liquid_render(GfxCanvas &gfx) {
    const int W = gfx.width();
    const int H = gfx.height();
    const bool isL = (W > H);

    gfx.fillVGradient(0, 0, W, H, 6, 10, 18, 12, 16, 28);

    uint8_t top_r, top_g, top_b, bot_r, bot_g, bot_b, rim_r, rim_g, rim_b;
    const char *title = "AI QUOTA";
    char subtitle[32] = "";
    int pct = (int)lroundf(s_level_smooth * 100.0f);

    if (s_submode == 0) {
        title = g_state.quota.model_name;
        snprintf(subtitle, sizeof(subtitle), "RESET %s", g_state.quota.reset_in);
        if (pct <= 20) {
            top_r=255; top_g=76;  top_b=96;  bot_r=128; bot_g=16;  bot_b=42;  rim_r=255; rim_g=188; rim_b=196;
        } else if (pct <= 45) {
            top_r=255; top_g=186; top_b=42;  bot_r=148; bot_g=72;  bot_b=10;  rim_r=255; rim_g=236; rim_b=156;
        } else {
            top_r=38;  top_g=248; top_b=168; bot_r=8;   bot_g=112; bot_b=92;  rim_r=196; rim_g=255; rim_b=232;
        }
    } else if (s_submode == 1) {
        title = "TODAY TOKENS";
        snprintf(subtitle, sizeof(subtitle), "%dK USED", g_state.quota.tokens_k);
        top_r=80;  top_g=216; top_b=255; bot_r=68;  bot_g=38;  bot_b=168; rim_r=212; rim_g=246; rim_b=255;
    } else {
        title = "PC BATTERY";
        snprintf(subtitle, sizeof(subtitle), "%s", g_state.aida.ac_online ? "AC PLUGGED" : "ON BATTERY");
        if (pct <= 20) {
            top_r=255; top_g=68;  top_b=68;  bot_r=120; bot_g=14;  bot_b=20;  rim_r=255; rim_g=180; rim_b=180;
        } else {
            top_r=124; top_g=255; top_b=76;  bot_r=22;  bot_g=118; bot_b=34;  rim_r=220; rim_g=255; rim_b=186;
        }
    }

    const uint16_t txt_hi  = rgb565_be(244, 248, 255);
    const uint16_t txt_dim = rgb565_be(140, 162, 192);
    const uint16_t rim_col = rgb565_be(rim_r, rim_g, rim_b);
    const uint16_t top_col = rgb565_be(top_r, top_g, top_b);

    // Responsive glass vessel rect
    int tx = isL ? 16 : 24;
    int ty = isL ? 34 : 56;
    int tw = W - tx * 2;
    int th = isL ? (H - ty - 28) : (H - ty - 34);
    const int rad = 16;

    if (isL) {
        gfx.drawText(tx, 10, title, top_col, 2);
        gfx.drawTextRight(W - tx, 15, subtitle, txt_dim, 1);
    } else {
        gfx.drawTextCentered(W / 2, 12, title, top_col, 2);
        gfx.drawTextCentered(W / 2, 34, subtitle, txt_dim, 1);
    }

    gfx.fillRoundRect(tx, ty, tw, th, rad, rgb565_be(11, 17, 30));

    float base_y = th * (1.0f - s_level_smooth);
    float slope_amp = isL ? 96.0f : 78.0f;
    uint16_t *fb = gfx.buffer();

    for (int lx = 2; lx < tw - 2; ++lx) {
        int clip_top = 2, clip_bot = th - 3;
        if (lx < rad) {
            int dx = rad - lx;
            int dy = rad - (int)sqrtf((float)(rad * rad - dx * dx));
            clip_top = dy + 1;
            clip_bot = th - 2 - dy;
        } else if (lx >= tw - rad) {
            int dx = lx - (tw - 1 - rad);
            int dy = rad - (int)sqrtf((float)(rad * rad - dx * dx));
            clip_top = dy + 1;
            clip_bot = th - 2 - dy;
        }

        float fx = (float)lx / (float)(tw - 1);
        float wpos = fx * (WAVE_N - 1);
        int wi = (int)wpos;
        float wf = wpos - wi;
        float wh = s_wave_h[wi];
        if (wi + 1 < WAVE_N) wh = wh * (1.0f - wf) + s_wave_h[wi + 1] * wf;

        int sy = (int)lroundf(base_y + (fx - 0.5f) * s_tilt_smooth * slope_amp + wh);
        if (sy < clip_top) sy = clip_top;
        if (sy > clip_bot + 1) sy = clip_bot + 1;

        int sx = tx + lx;

        for (int gy = sy - 7; gy < sy; ++gy) {
            if (gy >= clip_top && gy <= clip_bot) {
                uint8_t a = (uint8_t)((7 - (sy - gy)) * 14);
                fb[(ty + gy) * W + sx] = blend565_be(fb[(ty + gy) * W + sx], top_col, a);
            }
        }

        int liquid_h = max(1, clip_bot - sy);
        for (int ly = sy; ly <= clip_bot; ++ly) {
            int depth = ly - sy;
            uint16_t c;
            if (depth <= 2) c = rim_col;
            else if (depth <= 6) c = top_col;
            else {
                float t = constrain((float)(depth - 6) / (float)liquid_h, 0.0f, 1.0f);
                c = rgb565_be(
                    (uint8_t)(top_r + (bot_r - top_r) * t),
                    (uint8_t)(top_g + (bot_g - top_g) * t),
                    (uint8_t)(top_b + (bot_b - top_b) * t));
            }
            fb[(ty + ly) * W + sx] = c;
        }
    }

    for (int i = 0; i < 18; ++i) {
        const Bubble &b = s_bubbles[i];
        int bx = tx + (int)(b.x * tw);
        int by = ty + (int)(b.y * th);
        int br = (int)lroundf(b.r);
        if (by > ty + 6 && by < ty + th - 6) {
            gfx.fillCircleGlow(bx, by, br / 2, br + 1, rim_col, 145);
            gfx.setPixel(bx - 1, by - 1, rgb565_be(255, 255, 255));
        }
    }

    // Specular glass streak + graduation ticks
    for (int y = ty + 20; y < ty + th - 20; ++y) {
        gfx.blendPixel(tx + 10, y, rgb565_be(255, 255, 255), 55);
        gfx.blendPixel(tx + 11, y, rgb565_be(255, 255, 255), 85);
        gfx.blendPixel(tx + 12, y, rgb565_be(255, 255, 255), 40);
    }
    const uint16_t tick_c = rgb565_be(160, 185, 215);
    for (int k = 1; k <= 3; ++k) {
        gfx.drawHLine(tx + tw - 18, ty + (th * k) / 4, 12, tick_c);
    }
    gfx.drawRoundRect(tx, ty, tw, th, rad, rgb565_be(92, 122, 162));
    gfx.drawRoundRect(tx - 1, ty - 1, tw + 2, th + 2, rad + 1, rgb565_be(44, 62, 92));

    // Centered translucent readout badge
    char pbuf[10];
    snprintf(pbuf, sizeof(pbuf), "%d%%", pct);
    int pill_w = 104, pill_h = 44;
    int px = (W - pill_w) / 2;
    int py = ty + (th - pill_h) / 2;
    for (int y = py; y < py + pill_h; ++y)
        for (int x = px; x < px + pill_w; ++x)
            gfx.blendPixel(x, y, rgb565_be(8, 12, 22), 165);
    gfx.drawRoundRect(px, py, pill_w, pill_h, 12, rgb565_be(90, 120, 160));
    gfx.drawTextCentered(W / 2, py + 12, pbuf, txt_hi, 3);

    gfx.drawTextCentered(W / 2, H - 22, "TAP:SWITCH  TILT:SLOSH", txt_dim, 1);
}
