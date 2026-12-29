#pragma once

#include <Arduino.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "esp_camera.h"

// ============================================================================
// 立创·实战派 ESP32-S3 (V1.0) Hardware Pinout & Dynamic 4-Way Rotation BSP
// ============================================================================

constexpr int LCD_NATIVE_W = 240;
constexpr int LCD_NATIVE_H = 320;
constexpr int LCD_MAX_PIXELS = LCD_NATIVE_W * LCD_NATIVE_H;

enum class ScreenRot : uint8_t {
    ROT_0   = 0, // Portrait  240x320 (native upright)
    ROT_90  = 1, // Landscape 320x240 (official LCKFB landscape, cable on side)
    ROT_180 = 2, // Portrait  240x320 (upside down)
    ROT_270 = 3  // Landscape 320x240 (opposite landscape, cable on other side)
};

// Shared I2C Bus (PCA9557, QMI8658, FT6336, GC0308 SCCB)
constexpr int PIN_I2C_SDA = 1;
constexpr int PIN_I2C_SCL = 2;

constexpr uint8_t I2C_ADDR_PCA9557 = 0x19;
constexpr uint8_t I2C_ADDR_QMI8658 = 0x6A;
constexpr uint8_t I2C_ADDR_FT6336  = 0x38;

constexpr uint8_t PCA_BIT_LCD_CS   = (1 << 0);
constexpr uint8_t PCA_BIT_PA_EN    = (1 << 1);
constexpr uint8_t PCA_BIT_DVP_PWDN = (1 << 2);

// ST7789 2.0" IPS LCD (SPI3)
constexpr int PIN_LCD_MOSI = 40;
constexpr int PIN_LCD_SCLK = 41;
constexpr int PIN_LCD_DC   = 39;
constexpr int PIN_LCD_BLK  = 42; // Active-low PWM backlight

// GC0308 DVP Camera
constexpr int PIN_CAM_XCLK  = 5;
constexpr int PIN_CAM_SIOD  = 1;
constexpr int PIN_CAM_SIOC  = 2;
constexpr int PIN_CAM_D7    = 9;
constexpr int PIN_CAM_D6    = 4;
constexpr int PIN_CAM_D5    = 6;
constexpr int PIN_CAM_D4    = 15;
constexpr int PIN_CAM_D3    = 17;
constexpr int PIN_CAM_D2    = 8;
constexpr int PIN_CAM_D1    = 18;
constexpr int PIN_CAM_D0    = 16;
constexpr int PIN_CAM_VSYNC = 3;
constexpr int PIN_CAM_HREF  = 46;
constexpr int PIN_CAM_PCLK  = 7;

// TF Card (1-bit SDMMC)
constexpr int PIN_SD_CLK = 47;
constexpr int PIN_SD_CMD = 48;
constexpr int PIN_SD_D0  = 21;

// Onboard BOOT button (active-low)
constexpr int PIN_BOOT_BTN = 0;

struct ImuData {
    float ax = 0.0f;    // g (PCB raw X)
    float ay = 0.0f;    // g (PCB raw Y)
    float az = 1.0f;    // g (PCB raw Z)
    float gx = 0.0f;    // dps
    float gy = 0.0f;    // dps
    float gz = 0.0f;    // dps
    float shake = 0.0f; // dynamic accel magnitude | |a| - 1 |
    bool ok = false;
};

struct TouchPoint {
    bool pressed = false;
    int16_t x = 0;
    int16_t y = 0;
};

enum class Gesture {
    NONE = 0,
    TAP,
    SWIPE_LEFT,
    SWIPE_RIGHT,
    SWIPE_UP,
    SWIPE_DOWN
};

struct TouchEvent {
    Gesture gesture = Gesture::NONE;
    int16_t x = 0;
    int16_t y = 0;
};

bool bsp_init();
void bsp_lcd_set_brightness(int percent);
void bsp_lcd_set_rotation(ScreenRot rot);
ScreenRot bsp_lcd_get_rotation();
int bsp_lcd_width();
int bsp_lcd_height();
bool bsp_lcd_is_landscape();
void bsp_lcd_flush(const uint16_t *fb_be565);

bool bsp_imu_read(ImuData &out);
// Project PCB gravity onto current screen axes: sgx = +right, sgy = +down
void bsp_imu_screen_gravity(const ImuData &imu, ScreenRot rot, float &sgx, float &sgy);
// Suggest upright ScreenRot from gravity (returns current rot if board is flat on table)
ScreenRot bsp_imu_detect_rot(const ImuData &imu, ScreenRot current, float tilt_threshold = 0.52f);

TouchPoint bsp_touch_read();
TouchEvent bsp_touch_poll();

bool bsp_camera_start();
void bsp_camera_stop();
bool bsp_camera_is_running();
camera_fb_t *bsp_camera_grab();
void bsp_camera_release(camera_fb_t *fb);

bool bsp_sd_available();
bool bsp_sd_save_jpeg(const uint8_t *jpg_buf, size_t jpg_len, char *out_path, size_t out_path_sz);
