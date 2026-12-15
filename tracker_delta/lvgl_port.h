#ifndef LVGL_PORT_H
#define LVGL_PORT_H

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ECAM palette (0xRRGGBB) */
#define ECAM_GREEN    0x00E060
#define ECAM_CYAN     0x00C8FF
#define ECAM_WHITE    0xFFFFFF
#define ECAM_AMBER    0xFFA000
#define ECAM_RED      0xFF2828
#define ECAM_MAGENTA  0xFF50FF
#define ECAM_GREY     0x707070

enum { PAGE_SRV, PAGE_TFC, PAGE_WX, PAGE_SYS, PAGE_CAB, PAGE_VIS, PAGE_COUNT };
enum { VIEW_MAIN, VIEW_ALT, VIEW_COUNT };

#define GRID_CELLS 8   /* 4 columns x 2 rows */
#define LIST_ROWS  4
#define LIST_COLS  5
#define TREND_POINTS 60   /* requests per minute, last hour */
#define SOUND_TREND  60   /* 10 s averages, last 10 minutes */
#define SPEC_BARS    32   /* visualizer spectrum bands */
#define WAVE_BARS    80   /* visualizer level history */
#define SYS_CORES    32   /* max CPU threads drawn on SYS alt view */
#define SYS_FANS     4

void lvgl_port_init(void);
void lvgl_switch_to_dashboard(void);

/* Thread-safe setters, callable from the Arduino loop task */
void lvgl_set_cell(int page, int view, int idx, const char *val, uint32_t rgb);
typedef struct {
    const char *callsign, *airline, *category, *type_name, *reg, *route;
    const char *phase, *squawk, *alt, *vs, *gs, *dist;
    uint32_t    callsign_rgb, phase_rgb, squawk_rgb, vs_rgb, dist_rgb;
} lvgl_flight_t;

void lvgl_set_flight(const lvgl_flight_t *f);
void lvgl_set_trend(const uint16_t vals[TREND_POINTS]);   /* oldest first */
/* Jump to a page and hold it for hold_ms before rotation resumes (ignored when pinned) */
void lvgl_auto_call(int page, uint32_t hold_ms);

/* Sound pages. Levels are dB SPL; spectrum and wave values are 0..1.
   These try the LVGL lock briefly and skip the frame if it is busy. */
void lvgl_set_sound(float db, float peak_db, float avg_db);
void lvgl_set_sound_trend(const float vals[SOUND_TREND]);
void lvgl_set_spectrum(const float bars[SPEC_BARS], const float peaks[SPEC_BARS]);
void lvgl_set_wave(const float env[WAVE_BARS]);
int  lvgl_current_view(void);
/* Time to rotate and send the last frame, and the worst since the previous call */
void lvgl_flush_stats(uint32_t *last_us, uint32_t *max_us);

/* PC stats from the companion app. A negative value means not available. */
typedef struct {
    float cpu, cpu_temp, cpu_ghz;
    float gpu, gpu_temp, gpu_watts, vram_used_gb, vram_total_gb;
    float ram, ram_used_gb, ram_total_gb;
    float disk, net_down_mbps, net_up_mbps;
    float uptime_h;
    int   cores;
    float core[SYS_CORES];
    int   fans;
    char  fan_name[SYS_FANS][10];
    int   fan_rpm[SYS_FANS];
    float fan_duty[SYS_FANS];   /* % or negative */
} lvgl_sys_t;
void lvgl_set_sys(const lvgl_sys_t *s);
void lvgl_set_list_row(int row, const char *cols[LIST_COLS], uint32_t rgb);
void lvgl_set_memo(const char *text, uint32_t rgb);

void lvgl_show_page(int page);
void lvgl_toggle_pin(void);
int  lvgl_current_page(void);
bool lvgl_is_pinned(void);
void lvgl_last_touch(int *x, int *y, uint32_t *age_ms);

#ifdef __cplusplus
}
#endif

#endif
