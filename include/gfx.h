#pragma once

#include <stdint.h>
#include <stddef.h>
#include "board_szp.h"

// ============================================================================
// Dynamic 240x320 / 320x240 RGB565 (Big-Endian) PSRAM Framebuffer Renderer
// ============================================================================

inline constexpr uint16_t rgb565_be(uint8_t r, uint8_t g, uint8_t b) {
    uint16_t c = ((uint16_t)(r & 0xF8) << 8) | ((uint16_t)(g & 0xFC) << 3) | (b >> 3);
    return (uint16_t)((c >> 8) | (c << 8));
}

inline uint16_t swap16(uint16_t c) {
    return (uint16_t)((c >> 8) | (c << 8));
}

uint16_t blend565_be(uint16_t bg_be, uint16_t fg_be, uint8_t alpha);

class GfxCanvas {
public:
    bool init();
    void setSize(int w, int h) { w_ = w; h_ = h; }
    int width() const { return w_; }
    int height() const { return h_; }
    uint16_t *buffer() { return fb_; }

    void clear(uint16_t color_be);
    void fillVGradient(int x, int y, int w, int h,
                       uint8_t r0, uint8_t g0, uint8_t b0,
                       uint8_t r1, uint8_t g1, uint8_t b1);

    inline void setPixel(int x, int y, uint16_t color_be) {
        if ((unsigned)x < (unsigned)w_ && (unsigned)y < (unsigned)h_) {
            fb_[y * w_ + x] = color_be;
        }
    }
    inline void blendPixel(int x, int y, uint16_t color_be, uint8_t alpha) {
        if ((unsigned)x < (unsigned)w_ && (unsigned)y < (unsigned)h_) {
            int idx = y * w_ + x;
            fb_[idx] = blend565_be(fb_[idx], color_be, alpha);
        }
    }

    void drawHLine(int x, int y, int w, uint16_t color_be);
    void drawVLine(int x, int y, int h, uint16_t color_be);
    void drawLine(int x0, int y0, int x1, int y1, uint16_t color_be);
    void fillRect(int x, int y, int w, int h, uint16_t color_be);
    void drawRect(int x, int y, int w, int h, uint16_t color_be);
    void fillRoundRect(int x, int y, int w, int h, int r, uint16_t color_be);
    void drawRoundRect(int x, int y, int w, int h, int r, uint16_t color_be);
    void fillCircle(int cx, int cy, int r, uint16_t color_be);
    void drawCircle(int cx, int cy, int r, uint16_t color_be);
    void fillCircleGlow(int cx, int cy, int r_inner, int r_outer, uint16_t color_be, uint8_t max_alpha = 180);
    void drawArc(int cx, int cy, int r, int thickness, float start_deg, float end_deg, uint16_t color_be);

    void drawChar(int x, int y, char c, uint16_t color_be, int scale = 1);
    void drawText(int x, int y, const char *str, uint16_t color_be, int scale = 1);
    void drawTextCentered(int cx, int y, const char *str, uint16_t color_be, int scale = 1);
    void drawTextRight(int rx, int y, const char *str, uint16_t color_be, int scale = 1);
    int textWidth(const char *str, int scale = 1) const;

private:
    uint16_t *fb_ = nullptr;
    int w_ = LCD_NATIVE_H;
    int h_ = LCD_NATIVE_W;
};
