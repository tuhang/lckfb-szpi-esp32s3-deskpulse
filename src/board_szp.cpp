#include "board_szp.h"

#include <math.h>
#include <string.h>
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "driver/ledc.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"
#include "SD_MMC.h"

static i2c_master_bus_handle_t s_i2c_bus = nullptr;
static i2c_master_dev_handle_t s_pca_dev = nullptr;
static i2c_master_dev_handle_t s_imu_dev = nullptr;
static i2c_master_dev_handle_t s_tp_dev  = nullptr;

static uint8_t s_pca_out = 0x05; // DVP_PWDN=1, PA_EN=0, LCD_CS=1
static esp_lcd_panel_handle_t s_panel = nullptr;
static esp_lcd_panel_io_handle_t s_panel_io = nullptr;
static ScreenRot s_rot = ScreenRot::ROT_90;

static bool s_imu_ok = false;
static bool s_tp_ok  = false;
static bool s_sd_ok  = false;
static bool s_cam_running = false;

static esp_err_t i2c_write_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val) {
    uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(dev, buf, 2, 50);
}

static esp_err_t i2c_read_regs(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *out, size_t len) {
    return i2c_master_transmit_receive(dev, &reg, 1, out, len, 50);
}

static void pca_set_bit(uint8_t mask, bool high) {
    if (!s_pca_dev) return;
    if (high) s_pca_out |= mask;
    else      s_pca_out &= ~mask;
    i2c_write_reg(s_pca_dev, 0x01, s_pca_out);
}

static bool init_i2c_and_devices() {
    i2c_master_bus_config_t bus_cfg = {};
    bus_cfg.i2c_port = I2C_NUM_0;
    bus_cfg.sda_io_num = (gpio_num_t)PIN_I2C_SDA;
    bus_cfg.scl_io_num = (gpio_num_t)PIN_I2C_SCL;
    bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    bus_cfg.glitch_ignore_cnt = 7;
    bus_cfg.flags.enable_internal_pullup = true;

    if (i2c_new_master_bus(&bus_cfg, &s_i2c_bus) != ESP_OK) return false;

    auto add_dev = [&](uint8_t addr, i2c_master_dev_handle_t *out) -> bool {
        i2c_device_config_t dcfg = {};
        dcfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        dcfg.device_address = addr;
        dcfg.scl_speed_hz = 100000;
        return i2c_master_bus_add_device(s_i2c_bus, &dcfg, out) == ESP_OK;
    };

    if (!add_dev(I2C_ADDR_PCA9557, &s_pca_dev)) return false;
    add_dev(I2C_ADDR_QMI8658, &s_imu_dev);
    add_dev(I2C_ADDR_FT6336,  &s_tp_dev);

    // PCA9557: IO0=LCD_CS(1), IO1=PA_EN(0), IO2=DVP_PWDN(1)
    s_pca_out = 0x05;
    i2c_write_reg(s_pca_dev, 0x01, s_pca_out);
    i2c_write_reg(s_pca_dev, 0x03, 0xF8);

    // QMI8658 6-axis IMU
    if (s_imu_dev) {
        uint8_t who = 0;
        for (int i = 0; i < 5; ++i) {
            if (i2c_read_regs(s_imu_dev, 0x00, &who, 1) == ESP_OK && who == 0x05) {
                s_imu_ok = true;
                break;
            }
            delay(20);
        }
        if (s_imu_ok) {
            i2c_write_reg(s_imu_dev, 0x60, 0xB0);
            delay(15);
            i2c_write_reg(s_imu_dev, 0x02, 0x40); // auto-inc
            i2c_write_reg(s_imu_dev, 0x03, 0x95); // ACC 4g 250Hz
            i2c_write_reg(s_imu_dev, 0x04, 0xD5); // GYR 512dps 250Hz
            i2c_write_reg(s_imu_dev, 0x08, 0x03); // Enable ACC+GYR
        }
    }

    if (s_tp_dev) {
        uint8_t id = 0;
        if (i2c_read_regs(s_tp_dev, 0xA8, &id, 1) == ESP_OK) s_tp_ok = true;
    }

    return true;
}

static bool init_lcd() {
    ledc_timer_config_t tcfg = {};
    tcfg.speed_mode = LEDC_LOW_SPEED_MODE;
    tcfg.duty_resolution = LEDC_TIMER_10_BIT;
    tcfg.timer_num = LEDC_TIMER_0;
    tcfg.freq_hz = 5000;
    tcfg.clk_cfg = LEDC_AUTO_CLK;
    ledc_timer_config(&tcfg);

    ledc_channel_config_t ccfg = {};
    ccfg.gpio_num = (gpio_num_t)PIN_LCD_BLK;
    ccfg.speed_mode = LEDC_LOW_SPEED_MODE;
    ccfg.channel = LEDC_CHANNEL_0;
    ccfg.timer_sel = LEDC_TIMER_0;
    ccfg.duty = 0;
    ccfg.hpoint = 0;
    ccfg.flags.output_invert = 1; // Active-low backlight
    ledc_channel_config(&ccfg);

    spi_bus_config_t buscfg = {};
    buscfg.sclk_io_num = (gpio_num_t)PIN_LCD_SCLK;
    buscfg.mosi_io_num = (gpio_num_t)PIN_LCD_MOSI;
    buscfg.miso_io_num = GPIO_NUM_NC;
    buscfg.quadwp_io_num = GPIO_NUM_NC;
    buscfg.quadhd_io_num = GPIO_NUM_NC;
    buscfg.max_transfer_sz = LCD_MAX_PIXELS * sizeof(uint16_t);
    if (spi_bus_initialize(SPI3_HOST, &buscfg, SPI_DMA_CH_AUTO) != ESP_OK) return false;

    esp_lcd_panel_io_spi_config_t io_cfg = {};
    io_cfg.dc_gpio_num = (gpio_num_t)PIN_LCD_DC;
    io_cfg.cs_gpio_num = GPIO_NUM_NC;
    io_cfg.pclk_hz = 60 * 1000 * 1000;
    io_cfg.lcd_cmd_bits = 8;
    io_cfg.lcd_param_bits = 8;
    io_cfg.spi_mode = 2;
    io_cfg.trans_queue_depth = 10;
    if (esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI3_HOST, &io_cfg, &s_panel_io) != ESP_OK) return false;

    esp_lcd_panel_dev_config_t pcfg = {};
    pcfg.reset_gpio_num = GPIO_NUM_NC;
    pcfg.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    pcfg.bits_per_pixel = 16;
    if (esp_lcd_new_panel_st7789(s_panel_io, &pcfg, &s_panel) != ESP_OK) return false;

    esp_lcd_panel_reset(s_panel);
    pca_set_bit(PCA_BIT_LCD_CS, false);
    esp_lcd_panel_init(s_panel);
    esp_lcd_panel_invert_color(s_panel, true);
    bsp_lcd_set_rotation(ScreenRot::ROT_90); // Default landscape
    esp_lcd_panel_disp_on_off(s_panel, true);
    bsp_lcd_set_brightness(88);
    return true;
}

void bsp_lcd_set_rotation(ScreenRot rot) {
    s_rot = rot;
    if (!s_panel) return;
    switch (rot) {
        case ScreenRot::ROT_0: // Portrait 240x320
            esp_lcd_panel_swap_xy(s_panel, false);
            esp_lcd_panel_mirror(s_panel, false, false);
            break;
        case ScreenRot::ROT_90: // Official LCKFB Landscape 320x240
            esp_lcd_panel_swap_xy(s_panel, true);
            esp_lcd_panel_mirror(s_panel, true, false);
            break;
        case ScreenRot::ROT_180: // Portrait 240x320 inverted
            esp_lcd_panel_swap_xy(s_panel, false);
            esp_lcd_panel_mirror(s_panel, true, true);
            break;
        case ScreenRot::ROT_270: // Opposite Landscape 320x240
            esp_lcd_panel_swap_xy(s_panel, true);
            esp_lcd_panel_mirror(s_panel, false, true);
            break;
    }
}

ScreenRot bsp_lcd_get_rotation() { return s_rot; }
bool bsp_lcd_is_landscape() { return s_rot == ScreenRot::ROT_90 || s_rot == ScreenRot::ROT_270; }
int bsp_lcd_width()  { return bsp_lcd_is_landscape() ? LCD_NATIVE_H : LCD_NATIVE_W; }
int bsp_lcd_height() { return bsp_lcd_is_landscape() ? LCD_NATIVE_W : LCD_NATIVE_H; }

void bsp_lcd_set_brightness(int percent) {
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    uint32_t duty = (uint32_t)((1023 * percent) / 100);
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

void bsp_lcd_flush(const uint16_t *fb_be565) {
    if (!s_panel || !fb_be565) return;
    esp_lcd_panel_draw_bitmap(s_panel, 0, 0, bsp_lcd_width(), bsp_lcd_height(), fb_be565);
}

// ---- QMI8658 IMU & Orientation Math ----
bool bsp_imu_read(ImuData &out) {
    out.ok = s_imu_ok;
    if (!s_imu_ok || !s_imu_dev) return false;

    uint8_t status = 0;
    if (i2c_read_regs(s_imu_dev, 0x2E, &status, 1) != ESP_OK) return false;
    if (!(status & 0x03)) return true;

    int16_t raw[6] = {0};
    if (i2c_read_regs(s_imu_dev, 0x35, (uint8_t *)raw, 12) != ESP_OK) return false;

    out.ax = raw[0] / 8192.0f;
    out.ay = raw[1] / 8192.0f;
    out.az = raw[2] / 8192.0f;
    out.gx = raw[3] / 64.0f;
    out.gy = raw[4] / 64.0f;
    out.gz = raw[5] / 64.0f;

    float mag = sqrtf(out.ax * out.ax + out.ay * out.ay + out.az * out.az);
    out.shake = fabsf(mag - 1.0f);
    return true;
}

// Verified against live LCKFB SZPI ESP32-S3 hardware measurements:
// - Flat face-up:  ax~0, ay~0, az~+1.0  (+Z points OUT of screen)
// - Natural ROT_90 landscape: ax~+1.0   (+X points UP in ROT_90, +Y points LEFT by right-hand rule)
// Project gravity onto screen-space axes: sgx = +right, sgy = +down
void bsp_imu_screen_gravity(const ImuData &imu, ScreenRot rot, float &sgx, float &sgy) {
    switch (rot) {
        case ScreenRot::ROT_0:   // +Y=UP, +X=RIGHT
            sgx = -imu.ax; sgy =  imu.ay; break;
        case ScreenRot::ROT_90:  // +X=UP, +Y=LEFT
            sgx =  imu.ay; sgy =  imu.ax; break;
        case ScreenRot::ROT_180: // -Y=UP, -X=RIGHT
            sgx =  imu.ax; sgy = -imu.ay; break;
        case ScreenRot::ROT_270: // -X=UP, -Y=LEFT
            sgx = -imu.ay; sgy = -imu.ax; break;
    }
}

ScreenRot bsp_imu_detect_rot(const ImuData &imu, ScreenRot current, float tilt_threshold) {
    if (!imu.ok) return current;
    // Ignore when flat face-up or face-down
    if (fabsf(imu.az) > 0.80f) return current;

    float ax = imu.ax;
    float ay = imu.ay;
    float abs_x = fabsf(ax);
    float abs_y = fabsf(ay);

    // Require clear dominance along one axis to avoid jitter
    if (abs_x > tilt_threshold && abs_x > abs_y * 1.30f) {
        return (ax > 0.0f) ? ScreenRot::ROT_90 : ScreenRot::ROT_270;
    }
    if (abs_y > tilt_threshold && abs_y > abs_x * 1.30f) {
        return (ay > 0.0f) ? ScreenRot::ROT_0 : ScreenRot::ROT_180;
    }
    return current;
}

// ---- FT6336 Touch with 4-Way Rotation Remapping ----
TouchPoint bsp_touch_read() {
    TouchPoint pt;
    if (!s_tp_ok || !s_tp_dev) return pt;

    uint8_t buf[5] = {0};
    if (i2c_read_regs(s_tp_dev, 0x02, buf, 5) != ESP_OK) return pt;

    uint8_t count = buf[0] & 0x0F;
    if (count > 0 && count <= 2) {
        int16_t rx = ((buf[1] & 0x0F) << 8) | buf[2]; // 0..239
        int16_t ry = ((buf[3] & 0x0F) << 8) | buf[4]; // 0..319
        if (rx < 0 || rx >= LCD_NATIVE_W || ry < 0 || ry >= LCD_NATIVE_H) return pt;

        int16_t tx = rx, ty = ry;
        switch (s_rot) {
            case ScreenRot::ROT_0:
                tx = rx;
                ty = ry;
                break;
            case ScreenRot::ROT_90: // Matches official LCKFB esp_lcd_touch (swap_xy=1, mirror_x=1)
                tx = ry;
                ty = (LCD_NATIVE_W - 1) - rx;
                break;
            case ScreenRot::ROT_180:
                tx = (LCD_NATIVE_W - 1) - rx;
                ty = (LCD_NATIVE_H - 1) - ry;
                break;
            case ScreenRot::ROT_270:
                tx = (LCD_NATIVE_H - 1) - ry;
                ty = rx;
                break;
        }
        pt.pressed = true;
        pt.x = tx;
        pt.y = ty;
    }
    return pt;
}

TouchEvent bsp_touch_poll() {
    static bool was_down = false;
    static int16_t sx = 0, sy = 0;
    static int16_t lx = 0, ly = 0;
    static uint32_t down_ms = 0;

    TouchEvent ev;
    TouchPoint pt = bsp_touch_read();
    uint32_t now = millis();

    if (pt.pressed) {
        if (!was_down) {
            was_down = true;
            sx = lx = pt.x;
            sy = ly = pt.y;
            down_ms = now;
        } else {
            lx = pt.x;
            ly = pt.y;
        }
    } else if (was_down) {
        was_down = false;
        int16_t dx = lx - sx;
        int16_t dy = ly - sy;
        uint32_t dur = now - down_ms;
        ev.x = lx;
        ev.y = ly;

        if (abs(dx) > 42 && abs(dx) > abs(dy) * 1.3f) {
            ev.gesture = (dx < 0) ? Gesture::SWIPE_LEFT : Gesture::SWIPE_RIGHT;
        } else if (abs(dy) > 48 && abs(dy) > abs(dx) * 1.3f) {
            ev.gesture = (dy < 0) ? Gesture::SWIPE_UP : Gesture::SWIPE_DOWN;
        } else if (dur < 650) {
            ev.gesture = Gesture::TAP;
        }
    }
    return ev;
}

// ---- Camera GC0308 (on-demand) ----
bool bsp_camera_start() {
    if (s_cam_running) return true;

    pca_set_bit(PCA_BIT_DVP_PWDN, false);
    delay(25);

    camera_config_t cfg = {};
    cfg.ledc_channel = LEDC_CHANNEL_1;
    cfg.ledc_timer   = LEDC_TIMER_1;
    cfg.pin_d0       = PIN_CAM_D0;
    cfg.pin_d1       = PIN_CAM_D1;
    cfg.pin_d2       = PIN_CAM_D2;
    cfg.pin_d3       = PIN_CAM_D3;
    cfg.pin_d4       = PIN_CAM_D4;
    cfg.pin_d5       = PIN_CAM_D5;
    cfg.pin_d6       = PIN_CAM_D6;
    cfg.pin_d7       = PIN_CAM_D7;
    cfg.pin_xclk     = PIN_CAM_XCLK;
    cfg.pin_pclk     = PIN_CAM_PCLK;
    cfg.pin_vsync    = PIN_CAM_VSYNC;
    cfg.pin_href     = PIN_CAM_HREF;
    cfg.pin_sccb_sda = -1;
    cfg.pin_sccb_scl = PIN_CAM_SIOC;
    cfg.sccb_i2c_port = 0;
    cfg.pin_pwdn     = -1;
    cfg.pin_reset    = -1;
    cfg.xclk_freq_hz = 20000000;
    cfg.pixel_format = PIXFORMAT_RGB565;
    cfg.frame_size   = FRAMESIZE_QVGA; // Native 320x240 aligned with ROT_90
    cfg.jpeg_quality = 12;
    cfg.fb_count     = 2;
    cfg.fb_location  = CAMERA_FB_IN_PSRAM;
    cfg.grab_mode    = CAMERA_GRAB_LATEST;

    esp_err_t err = esp_camera_init(&cfg);
    if (err != ESP_OK) {
        pca_set_bit(PCA_BIT_DVP_PWDN, true);
        Serial.printf("{\"event\":\"cam_err\",\"code\":%d}\n", (int)err);
        return false;
    }

    sensor_t *s = esp_camera_sensor_get();
    if (s && s->id.PID == GC0308_PID) {
        s->set_hmirror(s, 1);
    }
    s_cam_running = true;
    return true;
}

void bsp_camera_stop() {
    if (!s_cam_running) return;
    esp_camera_deinit();
    pca_set_bit(PCA_BIT_DVP_PWDN, true);
    s_cam_running = false;
}

bool bsp_camera_is_running() { return s_cam_running; }

camera_fb_t *bsp_camera_grab() {
    if (!s_cam_running) return nullptr;
    return esp_camera_fb_get();
}

void bsp_camera_release(camera_fb_t *fb) {
    if (fb) esp_camera_fb_return(fb);
}

// ---- Optional TF Card ----
static void init_sd() {
    SD_MMC.setPins(PIN_SD_CLK, PIN_SD_CMD, PIN_SD_D0);
    if (SD_MMC.begin("/sdcard", true, false, 20000)) {
        if (SD_MMC.cardType() != CARD_NONE) {
            s_sd_ok = true;
            if (!SD_MMC.exists("/photos")) SD_MMC.mkdir("/photos");
        }
    }
}

bool bsp_sd_available() { return s_sd_ok; }

bool bsp_sd_save_jpeg(const uint8_t *jpg_buf, size_t jpg_len, char *out_path, size_t out_path_sz) {
    if (!s_sd_ok || !jpg_buf || jpg_len == 0) return false;
    static uint32_t seq = 1;
    char path[48];
    for (int tries = 0; tries < 200; ++tries) {
        snprintf(path, sizeof(path), "/photos/IMG_%04lu.jpg", (unsigned long)seq++);
        if (!SD_MMC.exists(path)) break;
    }
    File f = SD_MMC.open(path, FILE_WRITE);
    if (!f) return false;
    size_t written = f.write(jpg_buf, jpg_len);
    f.close();
    if (out_path && out_path_sz > 0) {
        strncpy(out_path, path, out_path_sz - 1);
        out_path[out_path_sz - 1] = '\0';
    }
    return written == jpg_len;
}

bool bsp_init() {
    pinMode(PIN_BOOT_BTN, INPUT_PULLUP);
    if (!init_i2c_and_devices()) return false;
    if (!init_lcd()) return false;
    init_sd();
    return true;
}
