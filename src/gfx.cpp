#include "gfx.h"

#include <Arduino.h>
#include <math.h>
#include <string.h>
#include "esp_heap_caps.h"

static const uint8_t FONT5X7[][5] = {
    {0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x00,0x07,0x00,0x07,0x00},
    {0x14,0x7F,0x14,0x7F,0x14},{0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},
    {0x36,0x49,0x55,0x22,0x50},{0x00,0x05,0x03,0x00,0x00},{0x00,0x1C,0x22,0x41,0x00},
    {0x00,0x41,0x22,0x1C,0x00},{0x14,0x08,0x3E,0x08,0x14},{0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},
    {0x20,0x10,0x08,0x04,0x02},{0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},
    {0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},{0x18,0x14,0x12,0x7F,0x10},
    {0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},
    {0x00,0x56,0x36,0x00,0x00},{0x08,0x14,0x22,0x41,0x00},{0x14,0x14,0x14,0x14,0x14},
    {0x00,0x41,0x22,0x14,0x08},{0x02,0x01,0x51,0x09,0x06},{0x32,0x49,0x79,0x41,0x3E},
    {0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},
    {0x3E,0x41,0x49,0x49,0x7A},{0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},
    {0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},{0x7F,0x40,0x40,0x40,0x40},
    {0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31},{0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},
    {0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},{0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43},{0x00,0x7F,0x41,0x41,0x00},
    {0x02,0x04,0x08,0x10,0x20},{0x00,0x41,0x41,0x7F,0x00},{0x04,0x02,0x01,0x02,0x04},
    {0x40,0x40,0x40,0x40,0x40},{0x00,0x01,0x02,0x04,0x00},{0x20,0x54,0x54,0x54,0x78},
    {0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},{0x38,0x44,0x44,0x48,0x7F},
    {0x38,0x54,0x54,0x54,0x18},{0x08,0x7E,0x09,0x01,0x02},{0x0C,0x52,0x52,0x52,0x3E},
    {0x7F,0x08,0x04,0x04,0x78},{0x00,0x44,0x7D,0x40,0x00},{0x20,0x40,0x44,0x3D,0x00},
    {0x7F,0x10,0x28,0x44,0x00},{0x00,0x41,0x7F,0x40,0x00},{0x7C,0x04,0x18,0x04,0x78},
    {0x7C,0x08,0x04,0x04,0x78},{0x38,0x44,0x44,0x44,0x38},{0x7C,0x14,0x14,0x14,0x08},
    {0x08,0x14,0x14,0x18,0x7C},{0x7C,0x08,0x04,0x04,0x08},{0x48,0x54,0x54,0x54,0x20},
    {0x04,0x3F,0x44,0x40,0x20},{0x3C,0x40,0x40,0x20,0x7C},{0x1C,0x20,0x40,0x20,0x1C},
    {0x3C,0x40,0x30,0x40,0x3C},{0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},
    {0x44,0x64,0x54,0x4C,0x44},{0x00,0x08,0x36,0x41,0x00},{0x00,0x00,0x7F,0x00,0x00},
    {0x00,0x41,0x36,0x08,0x00},{0x10,0x08,0x08,0x10,0x08},
};

uint16_t blend565_be(uint16_t bg_be, uint16_t fg_be, uint8_t alpha) {
    if (alpha == 0) return bg_be;
    if (alpha == 255) return fg_be;
    uint16_t bg = swap16(bg_be);
    uint16_t fg = swap16(fg_be);
    uint16_t inv = 255 - alpha;

    uint16_t br = (bg >> 11) & 0x1F, bg_c = (bg >> 5) & 0x3F, bb = bg & 0x1F;
    uint16_t fr = (fg >> 11) & 0x1F, fg_c = (fg >> 5) & 0x3F, fb = fg & 0x1F;

    uint16_t r = (br * inv + fr * alpha) >> 8;
    uint16_t g = (bg_c * inv + fg_c * alpha) >> 8;
    uint16_t b = (bb * inv + fb * alpha) >> 8;
    return swap16((r << 11) | (g << 5) | b);
}

bool GfxCanvas::init() {
    fb_ = (uint16_t *)heap_caps_malloc(LCD_MAX_PIXELS * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!fb_) fb_ = (uint16_t *)malloc(LCD_MAX_PIXELS * sizeof(uint16_t));
    w_ = bsp_lcd_width();
    h_ = bsp_lcd_height();
    if (fb_) clear(0);
    return fb_ != nullptr;
}

void GfxCanvas::clear(uint16_t color_be) {
    if (!fb_) return;
    if (color_be == 0) {
        memset(fb_, 0, w_ * h_ * sizeof(uint16_t));
        return;
    }
    uint32_t c32 = ((uint32_t)color_be << 16) | color_be;
    uint32_t *p = (uint32_t *)fb_;
    int n = (w_ * h_) / 2;
    for (int i = 0; i < n; ++i) p[i] = c32;
}

void GfxCanvas::fillVGradient(int x, int y, int w, int h,
                              uint8_t r0, uint8_t g0, uint8_t b0,
                              uint8_t r1, uint8_t g1, uint8_t b1) {
    if (w <= 0 || h <= 0) return;
    for (int dy = 0; dy < h; ++dy) {
        int yy = y + dy;
        if (yy < 0 || yy >= h_) continue;
        float t = (h > 1) ? (float)dy / (float)(h - 1) : 0.0f;
        drawHLine(x, yy, w, rgb565_be(
            (uint8_t)(r0 + (r1 - r0) * t),
            (uint8_t)(g0 + (g1 - g0) * t),
            (uint8_t)(b0 + (b1 - b0) * t)));
    }
}

void GfxCanvas::drawHLine(int x, int y, int w, uint16_t color_be) {
    if (y < 0 || y >= h_ || w <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int x1 = x + w > w_ ? w_ : x + w;
    if (x0 >= x1) return;
    uint16_t *row = &fb_[y * w_ + x0];
    int len = x1 - x0;
    for (int i = 0; i < len; ++i) row[i] = color_be;
}

void GfxCanvas::drawVLine(int x, int y, int h, uint16_t color_be) {
    if (x < 0 || x >= w_ || h <= 0) return;
    int y0 = y < 0 ? 0 : y;
    int y1 = y + h > h_ ? h_ : y + h;
    for (int yy = y0; yy < y1; ++yy) fb_[yy * w_ + x] = color_be;
}

void GfxCanvas::drawLine(int x0, int y0, int x1, int y1, uint16_t color_be) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    while (true) {
        setPixel(x0, y0, color_be);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void GfxCanvas::fillRect(int x, int y, int w, int h, uint16_t color_be) {
    if (w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > w_ ? w_ : x + w;
    int y1 = y + h > h_ ? h_ : y + h;
    if (x0 >= x1 || y0 >= y1) return;
    for (int yy = y0; yy < y1; ++yy) {
        uint16_t *row = &fb_[yy * w_ + x0];
        for (int xx = 0; xx < (x1 - x0); ++xx) row[xx] = color_be;
    }
}

void GfxCanvas::drawRect(int x, int y, int w, int h, uint16_t color_be) {
    drawHLine(x, y, w, color_be);
    drawHLine(x, y + h - 1, w, color_be);
    drawVLine(x, y, h, color_be);
    drawVLine(x + w - 1, y, h, color_be);
}

void GfxCanvas::fillRoundRect(int x, int y, int w, int h, int r, uint16_t color_be) {
    if (w <= 0 || h <= 0) return;
    if (r < 0) r = 0;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    fillRect(x, y + r, w, h - 2 * r, color_be);
    for (int dy = 0; dy < r; ++dy) {
        int dy_c = r - dy;
        int dx = (int)sqrtf((float)(r * r - dy_c * dy_c));
        int lx = x + r - dx;
        int lw = w - 2 * (r - dx);
        drawHLine(lx, y + dy, lw, color_be);
        drawHLine(lx, y + h - 1 - dy, lw, color_be);
    }
}

void GfxCanvas::drawRoundRect(int x, int y, int w, int h, int r, uint16_t color_be) {
    if (w <= 2 || h <= 2) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    drawHLine(x + r, y, w - 2 * r, color_be);
    drawHLine(x + r, y + h - 1, w - 2 * r, color_be);
    drawVLine(x, y + r, h - 2 * r, color_be);
    drawVLine(x + w - 1, y + r, h - 2 * r, color_be);

    int cx0 = x + r, cx1 = x + w - 1 - r;
    int cy0 = y + r, cy1 = y + h - 1 - r;
    int px = r, py = 0, err = 1 - r;
    while (px >= py) {
        setPixel(cx0 - px, cy0 - py, color_be);
        setPixel(cx0 - py, cy0 - px, color_be);
        setPixel(cx1 + px, cy0 - py, color_be);
        setPixel(cx1 + py, cy0 - px, color_be);
        setPixel(cx0 - px, cy1 + py, color_be);
        setPixel(cx0 - py, cy1 + px, color_be);
        setPixel(cx1 + px, cy1 + py, color_be);
        setPixel(cx1 + py, cy1 + px, color_be);
        py++;
        if (err < 0) err += 2 * py + 1;
        else { px--; err += 2 * (py - px + 1); }
    }
}

void GfxCanvas::fillCircle(int cx, int cy, int r, uint16_t color_be) {
    if (r <= 0) return;
    int r2 = r * r;
    for (int dy = -r; dy <= r; ++dy) {
        int yy = cy + dy;
        if (yy < 0 || yy >= h_) continue;
        int dx = (int)sqrtf((float)(r2 - dy * dy));
        drawHLine(cx - dx, yy, 2 * dx + 1, color_be);
    }
}

void GfxCanvas::drawCircle(int cx, int cy, int r, uint16_t color_be) {
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
        setPixel(cx + x, cy + y, color_be);
        setPixel(cx + y, cy + x, color_be);
        setPixel(cx - y, cy + x, color_be);
        setPixel(cx - x, cy + y, color_be);
        setPixel(cx - x, cy - y, color_be);
        setPixel(cx - y, cy - x, color_be);
        setPixel(cx + y, cy - x, color_be);
        setPixel(cx + x, cy - y, color_be);
        y++;
        if (err < 0) err += 2 * y + 1;
        else { x--; err += 2 * (y - x + 1); }
    }
}

void GfxCanvas::fillCircleGlow(int cx, int cy, int r_inner, int r_outer, uint16_t color_be, uint8_t max_alpha) {
    if (r_outer <= 0) return;
    int ro2 = r_outer * r_outer;
    int ri2 = r_inner * r_inner;
    float span = (float)(r_outer - r_inner);
    if (span < 1.0f) span = 1.0f;

    int y0 = cy - r_outer < 0 ? 0 : cy - r_outer;
    int y1 = cy + r_outer >= h_ ? h_ - 1 : cy + r_outer;
    int x0 = cx - r_outer < 0 ? 0 : cx - r_outer;
    int x1 = cx + r_outer >= w_ ? w_ - 1 : cx + r_outer;

    for (int y = y0; y <= y1; ++y) {
        int dy = y - cy;
        int dy2 = dy * dy;
        for (int x = x0; x <= x1; ++x) {
            int dx = x - cx;
            int d2 = dx * dx + dy2;
            if (d2 > ro2) continue;
            if (d2 <= ri2) {
                blendPixel(x, y, color_be, max_alpha);
            } else {
                float d = sqrtf((float)d2);
                float t = 1.0f - (d - r_inner) / span;
                uint8_t a = (uint8_t)(t * t * max_alpha);
                if (a > 2) blendPixel(x, y, color_be, a);
            }
        }
    }
}

void GfxCanvas::drawArc(int cx, int cy, int r, int thickness, float start_deg, float end_deg, uint16_t color_be) {
    if (end_deg <= start_deg) return;
    for (float deg = start_deg; deg <= end_deg; deg += 1.6f) {
        float rad = deg * 0.0174532925f;
        float cs = cosf(rad), sn = sinf(rad);
        for (int t = 0; t < thickness; ++t) {
            float rr = (float)(r - t);
            setPixel(cx + (int)lroundf(cs * rr), cy + (int)lroundf(sn * rr), color_be);
        }
    }
}

void GfxCanvas::drawChar(int x, int y, char c, uint16_t color_be, int scale) {
    if (c < 0x20 || c > 0x7E) c = '?';
    const uint8_t *glyph = FONT5X7[c - 0x20];
    for (int col = 0; col < 5; ++col) {
        uint8_t bits = glyph[col];
        for (int row = 0; row < 7; ++row) {
            if (bits & (1 << row)) {
                if (scale == 1) setPixel(x + col, y + row, color_be);
                else fillRect(x + col * scale, y + row * scale, scale, scale, color_be);
            }
        }
    }
}

int GfxCanvas::textWidth(const char *str, int scale) const {
    if (!str || !*str) return 0;
    return (int)strlen(str) * 6 * scale - scale;
}

void GfxCanvas::drawText(int x, int y, const char *str, uint16_t color_be, int scale) {
    if (!str) return;
    int cx = x;
    while (*str) {
        drawChar(cx, y, *str++, color_be, scale);
        cx += 6 * scale;
    }
}

void GfxCanvas::drawTextCentered(int cx, int y, const char *str, uint16_t color_be, int scale) {
    drawText(cx - textWidth(str, scale) / 2, y, str, color_be, scale);
}

void GfxCanvas::drawTextRight(int rx, int y, const char *str, uint16_t color_be, int scale) {
    drawText(rx - textWidth(str, scale), y, str, color_be, scale);
}
