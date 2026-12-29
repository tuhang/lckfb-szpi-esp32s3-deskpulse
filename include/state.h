#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "board_szp.h"

enum class AppMode : uint8_t {
    AIDA64    = 0, // PC Monitor (Style A: btop++ / Style D: Retro CRT)
    LIQUID    = 1, // Gravity Glowing Liquid Tank (AI Quota / Tokens / Battery)
    DND       = 2, // Independent Traffic Light / DND Signal
    HOURGLASS = 3, // Independent Gravity Pixel Sand Hourglass (cable-safe flip/shake)
    CAMERA    = 4, // Retro CCD Camera (orientation-matched viewfinder & JPEG)
    COUNT     = 5
};

enum class MonitorStyle : uint8_t {
    BTOP = 0, // Style A: btop++ thermal gradient + 12-core bars + bidirectional net
    CRT  = 1  // Style D: Retro phosphor green CRT oscilloscope
};

enum class DndState : uint8_t {
    GREEN  = 0,
    YELLOW = 1,
    RED    = 2
};

struct Aida64Data {
    bool connected = false;
    uint32_t last_rx_ms = 0;

    float cpu_util = 0.0f;    // %
    float cpu_temp = 0.0f;    // C
    float cpu_clock = 0.0f;   // MHz
    float cpu_power = 0.0f;   // W

    float gpu_util = 0.0f;    // %
    float gpu_temp = 0.0f;    // C
    float gpu_vram = 0.0f;    // %
    float gpu_power = 0.0f;   // W

    float ram_util = 0.0f;    // %
    float ram_used_gb = 0.0f; // GB
    float ram_total_gb = 32.0f;

    float ssd_util = 0.0f;    // C: drive used %
    float ssd_temp = 0.0f;    // C
    float ssd_read = 0.0f;    // MB/s
    float ssd_write = 0.0f;   // MB/s

    int fan_rpm = 0;
    float net_down_kbs = 0.0f; // KB/s (for crisp responsiveness even at low traffic)
    float net_up_kbs = 0.0f;   // KB/s
    int battery_pct = 100;
    bool ac_online = true;

    char source[16] = "WAIT";

    static constexpr int MAX_CORES = 12;
    uint8_t core_util[MAX_CORES] = {0};
    int core_count = 0;

    static constexpr int HIST_LEN = 64;
    uint8_t cpu_hist[HIST_LEN] = {0};
    uint8_t gpu_hist[HIST_LEN] = {0};
    float net_d_hist[HIST_LEN] = {0}; // KB/s
    float net_u_hist[HIST_LEN] = {0}; // KB/s
    int hist_head = 0;
};

struct QuotaData {
    float ai_quota_pct = 76.0f;
    float token_pct = 34.0f;
    int tokens_k = 148;
    char model_name[16] = "CODEX";
    char reset_in[16] = "3h 15m";
};

struct DndData {
    DndState state = DndState::GREEN;
    char label[20] = "AVAILABLE";
    char sublabel[24] = "OPEN TO CHAT";
    bool muted_face_down = false;
};

struct DisplayConfig {
    bool auto_rotate = true;
    bool rot_invert = false;
    uint8_t brightness = 88;
    bool show_cores = true;
    bool show_net = true;
    bool show_ssd = true;
    char custom_title[18] = "";
};

struct AppState {
    AppMode mode = AppMode::AIDA64;
    MonitorStyle mon_style = MonitorStyle::BTOP;
    ScreenRot rot = ScreenRot::ROT_90; // Default landscape (cable out side)
    DisplayConfig cfg;
    Aida64Data aida;
    QuotaData quota;
    DndData dnd;
    bool sd_ok = false;
    uint32_t photo_count = 0;
};

extern AppState g_state;

// Mode 0: AIDA64 Monitor (Style A btop++ & Style D CRT)
void mode_aida64_on_tap(int x, int y);
void mode_aida64_update(float dt);
void mode_aida64_render(class GfxCanvas &gfx);

// Mode 1: Gravity Glowing Liquid
void mode_liquid_init();
void mode_liquid_on_tap(int x, int y);
void mode_liquid_on_rot_change();
void mode_liquid_update(float dt, const ImuData &imu);
void mode_liquid_render(class GfxCanvas &gfx);

// Mode 2: Independent Traffic Light / DND
void mode_dnd_on_tap(int x, int y);
void mode_dnd_update(float dt);
void mode_dnd_render(class GfxCanvas &gfx);

// Mode 3: Independent Gravity Hourglass
void mode_hg_init();
void mode_hg_on_tap(int x, int y);
void mode_hg_on_rot_change(ScreenRot prev_rot, ScreenRot new_rot);
void mode_hg_update(float dt, const ImuData &imu);
void mode_hg_render(class GfxCanvas &gfx);

// Mode 4: Orientation-Matched Retro CCD Camera
void mode_camera_enter();
void mode_camera_exit();
void mode_camera_trigger_shutter();
void mode_camera_update(float dt);
void mode_camera_render(class GfxCanvas &gfx);
