#include "state.h"
#include "gfx.h"
#include <Arduino.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"

// ============================================================================
// Mode 5: System Audio FFT Spectrum + Now Playing (Cover + Lyrics + Controls)
// - 20-band real-time WASAPI Loopback FFT with floating Peak-Hold caps
// - 64x64 Full-Color RGB565 Album Art Cover (updated per track change)
// - Crisp CJK/English Title & Synced Lyrics rendered as 224x16 1-bit bitmaps
// - Tap Left / Mid / Right to control Prev / Play-Pause / Next on PC!
// ============================================================================

static float s_bars[MusicData::BANDS] = {0};
static float s_peaks[MusicData::BANDS] = {0};
static float s_anim_t = 0.0f;
static float s_btn_flash_t = 0.0f;
static int s_btn_flash_idx = -1; // 0=prev, 1=play, 2=next

void mode_music_init() {
    if (!g_state.music.cover_rgb565) {
        g_state.music.cover_rgb565 = (uint16_t *)heap_caps_malloc(
            MusicData::COVER_SZ * MusicData::COVER_SZ * sizeof(uint16_t),
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
}

void mode_music_on_tap(int x, int y) {
    (void)y;
    int W = bsp_lcd_width();
    const char *cmd = "play";
    if (x < W / 3) {
        cmd = "prev";
        s_btn_flash_idx = 0;
    } else if (x > (W * 2) / 3) {
        cmd = "next";
        s_btn_flash_idx = 2;
    } else {
        cmd = "play";
        s_btn_flash_idx = 1;
    }
    s_btn_flash_t = 0.25f;
    Serial.printf("{\"event\":\"media\",\"cmd\":\"%s\"}\n", cmd);
}

void mode_music_update(float dt) {
    if (dt > 0.06f) dt = 0.06f;
    s_anim_t += dt;
    if (s_btn_flash_t > 0.0f) s_btn_flash_t = max(0.0f, s_btn_flash_t - dt);

    bool fft_live = (millis() - g_state.music.last_fft_ms) < 1500;
    for (int i = 0; i < MusicData::BANDS; ++i) {
        float target = fft_live ? (float)g_state.music.bands[i] : 0.0f;
        if (!fft_live && g_state.music.playing) {
            target = 18.0f + 14.0f * fabsf(sinf(s_anim_t * 3.0f + i * 0.45f));
        }
        // Fast attack, smooth decay
        if (target > s_bars[i]) {
            s_bars[i] += (target - s_bars[i]) * min(1.0f, dt * 26.0f);
        } else {
            s_bars[i] -= dt * 135.0f;
            if (s_bars[i] < target) s_bars[i] = target;
        }
        if (s_bars[i] < 0.0f) s_bars[i] = 0.0f;

        // Floating peak-hold cap
        if (s_bars[i] >= s_peaks[i]) {
            s_peaks[i] = s_bars[i];
        } else {
            s_peaks[i] -= dt * 38.0f;
            if (s_peaks[i] < s_bars[i]) s_peaks[i] = s_bars[i];
        }
    }
}

static void draw_mono_bitmap(GfxCanvas &gfx, int dx, int dy, int max_w,
                             const uint8_t *bmp, uint16_t color_be) {
    constexpr int BW = MusicData::BMP_W;
    constexpr int BH = MusicData::BMP_H;
    int draw_w = min(BW, max_w);
    for (int y = 0; y < BH; ++y) {
        const uint8_t *row = bmp + y * (BW / 8);
        for (int x = 0; x < draw_w; ++x) {
            if (row[x >> 3] & (0x80 >> (x & 7))) {
                gfx.setPixel(dx + x, dy + y, color_be);
            }
        }
    }
}

static void draw_cover(GfxCanvas &gfx, int x, int y) {
    constexpr int S = MusicData::COVER_SZ;
    if (g_state.music.has_cover && g_state.music.cover_rgb565) {
        uint16_t *fb = gfx.buffer();
        int W = gfx.width();
        int H = gfx.height();
        for (int r = 0; r < S; ++r) {
            int yy = y + r;
            if (yy < 0 || yy >= H) continue;
            const uint16_t *src = g_state.music.cover_rgb565 + r * S;
            for (int c = 0; c < S; ++c) {
                int xx = x + c;
                if (xx >= 0 && xx < W) fb[yy * W + xx] = src[c];
            }
        }
        gfx.drawRoundRect(x - 1, y - 1, S + 2, S + 2, 6, rgb565_be(64, 92, 134));
    } else {
        // Stylized vinyl disc placeholder
        gfx.fillRoundRect(x, y, S, S, 8, rgb565_be(18, 26, 42));
        gfx.drawRoundRect(x, y, S, S, 8, rgb565_be(46, 66, 98));
        int cx = x + S / 2, cy = y + S / 2;
        gfx.fillCircle(cx, cy, 22, rgb565_be(10, 14, 22));
        gfx.drawCircle(cx, cy, 18, rgb565_be(36, 52, 78));
        gfx.drawCircle(cx, cy, 12, rgb565_be(36, 52, 78));
        gfx.fillCircle(cx, cy, 7, g_state.music.playing ? rgb565_be(46, 232, 165) : rgb565_be(56, 189, 248));
        gfx.fillCircle(cx, cy, 2, rgb565_be(10, 14, 22));
    }
}

void mode_music_render(GfxCanvas &gfx) {
    const int W = gfx.width();
    const int H = gfx.height();
    const bool isL = (W > H);

    gfx.fillVGradient(0, 0, W, H, 8, 11, 20, 14, 16, 30);

    const uint16_t txt_hi = rgb565_be(244, 248, 255);
    const uint16_t txt_dm = rgb565_be(134, 154, 186);
    const uint16_t mint   = rgb565_be(46, 232, 165);
    const uint16_t cyan   = rgb565_be(56, 189, 248);
    const uint16_t amber  = rgb565_be(255, 192, 56);
    const uint16_t pink   = rgb565_be(255, 78, 128);

    // ---- Upper Now-Playing Header (Album Art + CJK Title + Synced Lyric + Progress) ----
    int spec_y = isL ? 114 : 158;
    if (isL) {
        draw_cover(gfx, 10, 10);

        int tx = 84;
        int tw = W - tx - 8;

        // Status pill
        gfx.fillCircle(tx + 4, 14, 3, g_state.music.playing ? mint : amber);
        gfx.drawText(tx + 12, 11, g_state.music.playing ? "NOW PLAYING" : "PAUSED / IDLE",
                     g_state.music.playing ? mint : txt_dm, 1);

        // Song title (CJK bitmap preferred, ASCII fallback)
        if (g_state.music.has_title_bmp) {
            draw_mono_bitmap(gfx, tx, 24, tw, g_state.music.title_bmp, txt_hi);
        } else {
            gfx.drawText(tx, 26, g_state.music.title_ascii, txt_hi, 1);
            gfx.drawText(tx, 39, g_state.music.artist_ascii, txt_dm, 1);
        }

        // Synced Lyric Line
        if (g_state.music.has_lyric_bmp) {
            draw_mono_bitmap(gfx, tx, 45, tw, g_state.music.lyric_bmp, cyan);
        } else if (g_state.music.has_title_bmp) {
            gfx.drawText(tx, 48, g_state.music.artist_ascii, cyan, 1);
        }

        // Timeline progress bar
        int py = 68;
        gfx.fillRoundRect(tx, py, tw, 5, 2, rgb565_be(26, 36, 56));
        if (g_state.music.dur_sec > 0) {
            float ratio = constrain((float)g_state.music.pos_sec / (float)g_state.music.dur_sec, 0.0f, 1.0f);
            int pw = (int)(tw * ratio);
            if (pw >= 4) gfx.fillRoundRect(tx, py, pw, 5, 2, mint);
        }

        // Compact playback control strip
        int cy = 84;
        const char *btns[3] = {"<< PREV", g_state.music.playing ? "|| PAUSE" : "> PLAY", "NEXT >>"};
        for (int i = 0; i < 3; ++i) {
            int bx = 10 + i * ((W - 20) / 3);
            int bw = (W - 20) / 3 - 4;
            bool fl = (s_btn_flash_t > 0.0f && s_btn_flash_idx == i);
            gfx.fillRoundRect(bx, cy, bw, 20, 5, fl ? rgb565_be(30, 70, 96) : rgb565_be(18, 26, 42));
            gfx.drawRoundRect(bx, cy, bw, 20, 5, fl ? cyan : rgb565_be(40, 56, 84));
            gfx.drawTextCentered(bx + bw / 2, cy + 7, btns[i], fl ? txt_hi : txt_dm, 1);
        }
    } else {
        // Portrait layout
        gfx.drawTextCentered(W / 2, 8, g_state.music.playing ? "NOW PLAYING" : "AUDIO SPECTRUM",
                             g_state.music.playing ? mint : txt_dm, 1);
        draw_cover(gfx, (W - MusicData::COVER_SZ) / 2, 22);

        if (g_state.music.has_title_bmp) {
            draw_mono_bitmap(gfx, 8, 94, W - 16, g_state.music.title_bmp, txt_hi);
        } else {
            gfx.drawTextCentered(W / 2, 96, g_state.music.title_ascii, txt_hi, 1);
        }
        if (g_state.music.has_lyric_bmp) {
            draw_mono_bitmap(gfx, 8, 114, W - 16, g_state.music.lyric_bmp, cyan);
        } else {
            gfx.drawTextCentered(W / 2, 116, g_state.music.artist_ascii, txt_dm, 1);
        }

        int cy = 134;
        const char *btns[3] = {"<<", g_state.music.playing ? "||" : ">", ">>"};
        for (int i = 0; i < 3; ++i) {
            int bx = 10 + i * ((W - 20) / 3);
            int bw = (W - 20) / 3 - 4;
            bool fl = (s_btn_flash_t > 0.0f && s_btn_flash_idx == i);
            gfx.fillRoundRect(bx, cy, bw, 18, 5, fl ? rgb565_be(30, 70, 96) : rgb565_be(18, 26, 42));
            gfx.drawRoundRect(bx, cy, bw, 18, 5, fl ? cyan : rgb565_be(40, 56, 84));
            gfx.drawTextCentered(bx + bw / 2, cy + 6, btns[i], txt_hi, 1);
        }
    }

    // ---- 20-Band Glowing FFT Spectrum Analyzer with Floating Peak-Hold Caps ----
    int sx = 8;
    int sw = W - 16;
    int sh = H - spec_y - 16;
    if (sh > 24) {
        gfx.fillRoundRect(sx, spec_y, sw, sh, 8, rgb565_be(10, 14, 24));
        gfx.drawRoundRect(sx, spec_y, sw, sh, 8, rgb565_be(32, 46, 70));

        int inner_x = sx + 6;
        int inner_w = sw - 12;
        int inner_h = sh - 10;
        int base_y = spec_y + sh - 5;
        int slot_w = inner_w / MusicData::BANDS;
        int bar_w = max(3, slot_w - 3);

        for (int i = 0; i < MusicData::BANDS; ++i) {
            int bx = inner_x + i * slot_w + 1;
            int bh = (int)lroundf((s_bars[i] / 100.0f) * inner_h);
            int ph = (int)lroundf((s_peaks[i] / 100.0f) * inner_h);

            // Segmented luminous gradient bar (emerald -> cyan -> amber -> coral)
            for (int dy = 0; dy < bh; dy += 3) {
                float pct = (float)dy * 100.0f / (float)inner_h;
                uint16_t c = (pct > 78.0f) ? pink
                           : ((pct > 54.0f) ? amber
                           : ((pct > 28.0f) ? cyan : mint));
                gfx.fillRect(bx, base_y - dy - 2, bar_w, 2, c);
            }
            // Floating white peak cap
            if (ph > 2) {
                gfx.fillRect(bx, base_y - ph - 2, bar_w, 2, txt_hi);
            }
        }
    }
}
