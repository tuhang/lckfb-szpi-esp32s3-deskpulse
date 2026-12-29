#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "board_szp.h"

enum class AppMode : uint8_t {
    AIDA64    = 0, // PC Monitor (Style A: btop++ / Style D: Retro CRT)
    ORCA      = 1, // Dedicated Large-Font Orca Agent Live Dashboard
    LIQUID    = 2, // Gravity Glowing Liquid Tank (AI Quota / Tokens / Battery)
    DND       = 3, // Traffic Light / DND (with Orca Agent Auto-Link)
    HOURGLASS = 4, // Independent Gravity Pixel Sand Hourglass
    MUSIC     = 5, // System Audio FFT Spectrum + Now Playing (Cover + Lyrics + Prev/Play/Next)
    FLOW      = 6, // Focus Flow KPM Tachometer + Sit Eye-Care Alert
    CAMERA    = 7, // Orientation-Matched Retro CCD Camera (placed last so BOOT short-press always cycles)
    COUNT     = 8
};

enum class MonitorStyle : uint8_t {
    BTOP = 0,
    CRT  = 1
};

enum class DndState : uint8_t {
    GREEN  = 0,
    YELLOW = 1,
    RED    = 2
};

struct DisplayConfig {
    bool auto_rotate = true;
    bool rot_invert = false;
    uint8_t brightness = 88;
    bool show_cores = true;
    bool show_net = true;
    bool show_ssd = true;
    bool orca_auto_dnd = true;
    char custom_title[18] = "";
};

struct Aida64Data {
    bool connected = false;
    uint32_t last_rx_ms = 0;

    float cpu_util = 0.0f;
    float cpu_temp = 0.0f;
    float cpu_clock = 0.0f;
    float cpu_power = 0.0f;

    float gpu_util = 0.0f;
    float gpu_temp = 0.0f;
    float gpu_vram = 0.0f;
    float gpu_power = 0.0f;

    float ram_util = 0.0f;
    float ram_used_gb = 0.0f;
    float ram_total_gb = 32.0f;

    float ssd_util = 0.0f;
    float ssd_temp = 0.0f;
    float ssd_read = 0.0f;
    float ssd_write = 0.0f;

    int fan_rpm = 0;
    float net_down_kbs = 0.0f;
    float net_up_kbs = 0.0f;
    int battery_pct = 100;
    bool ac_online = true;

    char source[16] = "WAIT";

    static constexpr int MAX_CORES = 12;
    uint8_t core_util[MAX_CORES] = {0};
    int core_count = 0;

    static constexpr int HIST_LEN = 64;
    uint8_t cpu_hist[HIST_LEN] = {0};
    uint8_t gpu_hist[HIST_LEN] = {0};
    float net_d_hist[HIST_LEN] = {0};
    float net_u_hist[HIST_LEN] = {0};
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

struct MusicData {
    static constexpr int BANDS = 20;
    static constexpr int COVER_SZ = 64;
    static constexpr int BMP_W = 224;
    static constexpr int BMP_H = 16;
    static constexpr int BMP_BYTES = (BMP_W / 8) * BMP_H; // 448 bytes

    bool active = false;
    bool playing = false;
    int pos_sec = 0;
    int dur_sec = 0;
    char title_ascii[32] = "NO MEDIA";
    char artist_ascii[28] = "PLAY AUDIO ON PC";

    uint8_t bands[BANDS] = {0};      // raw 0..100 from WASAPI FFT
    uint32_t last_fft_ms = 0;

    bool has_cover = false;
    uint16_t *cover_rgb565 = nullptr; // 64x64 big-endian RGB565 in PSRAM

    bool has_title_bmp = false;
    uint8_t title_bmp[BMP_BYTES] = {0};

    bool has_lyric_bmp = false;
    uint8_t lyric_bmp[BMP_BYTES] = {0};
};

struct FlowOrcaData {
    int kpm = 0;              // Keystrokes per minute (0..300)
    int kpm_peak = 0;
    uint32_t keys_today = 0;  // Count only (never logs keys)
    int sit_min = 0;          // Continuous sitting minutes
    int sit_limit_min = 45;   // Eye-care / stand-up threshold
    bool sit_alert = false;

    bool orca_online = false;
    int orca_running = 0;
    int orca_waiting = 0;
    int orca_done = 0;
    int orca_error = 0;
    int orca_poll_sec = 10;
    char orca_agent[16] = "ORCA";
    char orca_workspace[24] = "ORCA";
    bool has_orca_ws_bmp = false;
    uint8_t orca_ws_bmp[MusicData::BMP_BYTES] = {0};
};

struct AppState {
    AppMode mode = AppMode::AIDA64;
    MonitorStyle mon_style = MonitorStyle::BTOP;
    ScreenRot rot = ScreenRot::ROT_90;
    DisplayConfig cfg;
    Aida64Data aida;
    QuotaData quota;
    DndData dnd;
    MusicData music;
    FlowOrcaData flow;
    bool sd_ok = false;
    uint32_t photo_count = 0;
};

extern AppState g_state;

// Mode 0: AIDA64 Monitor
void mode_aida64_on_tap(int x, int y);
void mode_aida64_update(float dt);
void mode_aida64_render(class GfxCanvas &gfx);

// Mode 1: Dedicated Large-Font Orca Agent Dashboard
void mode_orca_on_tap(int x, int y);
void mode_orca_update(float dt);
void mode_orca_render(class GfxCanvas &gfx);

// Mode 1: Gravity Glowing Liquid
void mode_liquid_init();
void mode_liquid_on_tap(int x, int y);
void mode_liquid_on_rot_change();
void mode_liquid_update(float dt, const ImuData &imu);
void mode_liquid_render(class GfxCanvas &gfx);

// Mode 2: Traffic Light / DND + Orca Auto-Link
void mode_dnd_on_tap(int x, int y);
void mode_dnd_update(float dt);
void mode_dnd_render(class GfxCanvas &gfx);

// Mode 3: Independent Gravity Hourglass
void mode_hg_init();
void mode_hg_on_tap(int x, int y);
void mode_hg_on_rot_change(ScreenRot prev_rot, ScreenRot new_rot);
void mode_hg_update(float dt, const ImuData &imu);
void mode_hg_render(class GfxCanvas &gfx);

// Mode 4: Retro CCD Camera
void mode_camera_enter();
void mode_camera_exit();
void mode_camera_trigger_shutter();
void mode_camera_update(float dt);
void mode_camera_render(class GfxCanvas &gfx);

// Mode 5: System Audio FFT + Now Playing (Cover + Lyrics + Media Controls)
void mode_music_init();
void mode_music_on_tap(int x, int y);
void mode_music_update(float dt);
void mode_music_render(class GfxCanvas &gfx);

// Mode 6: Focus Flow KPM Tachometer + Sit Alert + Orca Pulse
void mode_flow_on_tap(int x, int y);
void mode_flow_update(float dt);
void mode_flow_render(class GfxCanvas &gfx);
