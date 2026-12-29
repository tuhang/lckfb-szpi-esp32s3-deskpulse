#include "state.h"
#include "board_szp.h"
#include "gfx.h"
#include <Arduino.h>
#include <stdio.h>
#include <string.h>
#include "img_converters.h"
#include "mbedtls/base64.h"

// ============================================================================
// Mode 4: Orientation-Matched Retro CCD Camera (GC0308)
// - Native GC0308 320x240 frame aligns with ROT_90 (official LCKFB landscape)
// - Dynamically rotates BOTH live viewfinder AND captured RGB565->JPEG in PSRAM
//   for all 4 orientations (ROT_0 / ROT_90 / ROT_180 / ROT_270) so saved photos
//   always open right-side up!
// ============================================================================

static bool s_cam_ok = false;
static bool s_want_shutter = false;
static float s_flash_t = 0.0f;
static float s_saved_banner_t = 0.0f;
static char s_status_msg[36] = "TAP TO SHOOT";
static uint16_t *s_oriented_rgb = nullptr; // Full 320x240 or 240x320 rotated RGB565_BE frame
static int s_oriented_w = 320;
static int s_oriented_h = 240;

// Rotate native 320x240 GC0308 frame (aligned to ROT_90) into target ScreenRot
static void orient_camera_frame(const uint16_t *src, ScreenRot rot,
                                uint16_t *dst, int &out_w, int &out_h) {
    constexpr int SW = 320, SH = 240;
    if (rot == ScreenRot::ROT_90) {
        // 0 deg: already matches official landscape!
        out_w = SW; out_h = SH;
        memcpy(dst, src, SW * SH * sizeof(uint16_t));
    } else if (rot == ScreenRot::ROT_270) {
        // 180 deg rotation
        out_w = SW; out_h = SH;
        int total = SW * SH;
        for (int i = 0; i < total; ++i) {
            dst[total - 1 - i] = src[i];
        }
    } else if (rot == ScreenRot::ROT_0) {
        // 90 deg CW: 320x240 -> 240x320
        out_w = SH; out_h = SW;
        for (int sy = 0; sy < SH; ++sy) {
            const uint16_t *srow = src + sy * SW;
            int dx = (SH - 1) - sy;
            for (int sx = 0; sx < SW; ++sx) {
                dst[sx * out_w + dx] = srow[sx];
            }
        }
    } else {
        // ROT_180: 90 deg CCW: 320x240 -> 240x320
        out_w = SH; out_h = SW;
        for (int sy = 0; sy < SH; ++sy) {
            const uint16_t *srow = src + sy * SW;
            int dx = sy;
            for (int sx = 0; sx < SW; ++sx) {
                int dy = (SW - 1) - sx;
                dst[dy * out_w + dx] = srow[sx];
            }
        }
    }
}

static void stream_jpeg_over_serial(const uint8_t *jpg, size_t len) {
    if (!jpg || len == 0) return;
    Serial.printf("{\"event\":\"photo_begin\",\"len\":%u,\"seq\":%lu,\"w\":%d,\"h\":%d}\n",
                  (unsigned)len, (unsigned long)g_state.photo_count, s_oriented_w, s_oriented_h);

    static constexpr size_t RAW_CHUNK = 180;
    uint8_t b64[256];
    size_t offset = 0;
    while (offset < len) {
        size_t chunk = (len - offset > RAW_CHUNK) ? RAW_CHUNK : (len - offset);
        size_t olen = 0;
        mbedtls_base64_encode(b64, sizeof(b64), &olen, jpg + offset, chunk);
        b64[olen] = '\0';
        Serial.print("{\"event\":\"photo_chunk\",\"d\":\"");
        Serial.print((const char *)b64);
        Serial.println("\"}");
        offset += chunk;
        delay(2);
    }
    Serial.printf("{\"event\":\"photo_end\",\"seq\":%lu}\n", (unsigned long)g_state.photo_count);
}

void mode_camera_enter() {
    if (!s_oriented_rgb) {
        s_oriented_rgb = (uint16_t *)heap_caps_malloc(320 * 240 * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    s_cam_ok = bsp_camera_start();
    s_want_shutter = false;
    s_flash_t = 0.0f;
    s_saved_banner_t = 0.0f;
    snprintf(s_status_msg, sizeof(s_status_msg), s_cam_ok ? "TAP / BOOT: SHOOT" : "CAMERA INIT ERR");
}

void mode_camera_exit() {
    bsp_camera_stop();
    s_cam_ok = false;
}

void mode_camera_trigger_shutter() {
    if (s_cam_ok) s_want_shutter = true;
}

void mode_camera_update(float dt) {
    if (s_flash_t > 0.0f) s_flash_t = max(0.0f, s_flash_t - dt);
    if (s_saved_banner_t > 0.0f) s_saved_banner_t = max(0.0f, s_saved_banner_t - dt);
    if (!s_cam_ok || s_saved_banner_t > 0.35f) return;

    camera_fb_t *fb = bsp_camera_grab();
    if (!fb) return;

    if (s_oriented_rgb && fb->width == 320 && fb->height == 240) {
        orient_camera_frame((const uint16_t *)fb->buf, g_state.rot, s_oriented_rgb, s_oriented_w, s_oriented_h);
    }

    if (s_want_shutter && s_oriented_rgb) {
        s_want_shutter = false;
        s_flash_t = 0.22f;
        g_state.photo_count++;

        uint8_t *jpg_buf = nullptr;
        size_t jpg_len = 0;
        // Encode the ALREADY-ORIENTED RGB565 buffer so saved JPEG is always upright!
        bool ok = fmt2jpg((uint8_t *)s_oriented_rgb,
                          (size_t)(s_oriented_w * s_oriented_h * 2),
                          (uint16_t)s_oriented_w, (uint16_t)s_oriented_h,
                          PIXFORMAT_RGB565, 82, &jpg_buf, &jpg_len);
        if (ok && jpg_buf && jpg_len > 0) {
            char sd_path[48] = "";
            bool sd_saved = bsp_sd_save_jpeg(jpg_buf, jpg_len, sd_path, sizeof(sd_path));
            stream_jpeg_over_serial(jpg_buf, jpg_len);
            free(jpg_buf);
            snprintf(s_status_msg, sizeof(s_status_msg),
                     sd_saved ? "SAVED SD+PC #%lu" : "SENT TO PC #%lu",
                     (unsigned long)g_state.photo_count);
            s_saved_banner_t = 1.3f;
        } else {
            snprintf(s_status_msg, sizeof(s_status_msg), "JPEG ENCODE ERR");
            s_saved_banner_t = 1.1f;
        }
    }

    bsp_camera_release(fb);
}

void mode_camera_render(GfxCanvas &gfx) {
    const int W = gfx.width();
    const int H = gfx.height();
    const bool isL = (W > H);

    gfx.clear(rgb565_be(8, 10, 14));

    const uint16_t txt_hi  = rgb565_be(244, 248, 255);
    const uint16_t txt_dim = rgb565_be(140, 158, 184);
    const uint16_t accent  = rgb565_be(255, 92, 92);
    const uint16_t mint    = rgb565_be(56, 236, 162);

    // Viewfinder box: Landscape 252x189 on left + right shutter rail; Portrait 180x240 centered
    int vf_x, vf_y, vf_w, vf_h;
    if (isL) {
        vf_w = 252; vf_h = 189;
        vf_x = 6;   vf_y = 28;
    } else {
        vf_w = 180; vf_h = 220;
        vf_x = (W - vf_w) / 2;
        vf_y = 30;
    }

    // Header HUD
    gfx.fillCircle(12, 14, 4, s_cam_ok ? accent : txt_dim);
    gfx.drawText(22, 10, "CCD 0.3MP", txt_hi, 1);
    char cnt_buf[24];
    snprintf(cnt_buf, sizeof(cnt_buf), "%s #%lu", g_state.sd_ok ? "SD+PC" : "PC", (unsigned long)g_state.photo_count);
    gfx.drawTextRight(W - 8, 10, cnt_buf, mint, 1);

    // Scaled blit of oriented RGB565 frame into viewfinder
    if (s_cam_ok && s_oriented_rgb) {
        uint16_t *fb = gfx.buffer();
        for (int dy = 0; dy < vf_h; ++dy) {
            int sy = (dy * s_oriented_h) / vf_h;
            const uint16_t *srow = s_oriented_rgb + sy * s_oriented_w;
            uint16_t *drow = fb + (vf_y + dy) * W + vf_x;
            for (int dx = 0; dx < vf_w; ++dx) {
                int sx = (dx * s_oriented_w) / vf_w;
                drow[dx] = srow[sx];
            }
        }
    } else {
        gfx.fillRect(vf_x, vf_y, vf_w, vf_h, rgb565_be(18, 22, 32));
        gfx.drawTextCentered(vf_x + vf_w / 2, vf_y + vf_h / 2 - 4, "NO CAMERA", accent, 1);
    }

    // Corner brackets & crosshair
    const uint16_t br_c = rgb565_be(255, 255, 255);
    int x0 = vf_x + 6, y0 = vf_y + 6, x1 = vf_x + vf_w - 7, y1 = vf_y + vf_h - 7;
    gfx.drawHLine(x0, y0, 12, br_c); gfx.drawVLine(x0, y0, 12, br_c);
    gfx.drawHLine(x1 - 11, y0, 12, br_c); gfx.drawVLine(x1, y0, 12, br_c);
    gfx.drawHLine(x0, y1, 12, br_c); gfx.drawVLine(x0, y1 - 11, 12, br_c);
    gfx.drawHLine(x1 - 11, y1, 12, br_c); gfx.drawVLine(x1, y1 - 11, 12, br_c);

    int cx = vf_x + vf_w / 2, cy = vf_y + vf_h / 2;
    gfx.drawHLine(cx - 7, cy, 4, br_c); gfx.drawHLine(cx + 4, cy, 4, br_c);
    gfx.drawVLine(cx, cy - 7, 4, br_c); gfx.drawVLine(cx, cy + 4, 4, br_c);

    // Shutter flash
    if (s_flash_t > 0.0f) {
        uint8_t a = (uint8_t)constrain((int)(s_flash_t / 0.22f * 230.0f), 0, 230);
        for (int y = vf_y; y < vf_y + vf_h; ++y)
            for (int x = vf_x; x < vf_x + vf_w; ++x)
                gfx.blendPixel(x, y, rgb565_be(255, 255, 255), a);
    }

    // Shutter button + status
    if (isL) {
        int scx = vf_x + vf_w + (W - (vf_x + vf_w)) / 2;
        int scy = vf_y + vf_h / 2;
        gfx.drawCircle(scx, scy, 22, txt_hi);
        gfx.drawCircle(scx, scy, 21, txt_hi);
        gfx.fillCircle(scx, scy, 16, (s_saved_banner_t > 0.0f) ? mint : rgb565_be(240, 244, 250));
        gfx.drawTextCentered(vf_x + vf_w / 2, H - 19, s_status_msg, (s_saved_banner_t > 0.0f) ? mint : txt_dim, 1);
    } else {
        int scx = W / 2, scy = 276;
        gfx.drawCircle(scx, scy, 20, txt_hi);
        gfx.drawCircle(scx, scy, 19, txt_hi);
        gfx.fillCircle(scx, scy, 15, (s_saved_banner_t > 0.0f) ? mint : rgb565_be(240, 244, 250));
        gfx.drawTextCentered(W / 2, H - 20, s_status_msg, (s_saved_banner_t > 0.0f) ? mint : txt_dim, 1);
    }
}
