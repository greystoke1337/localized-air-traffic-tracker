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

enum { PAGE_SRV, PAGE_TFC, PAGE_WX, PAGE_COUNT };
enum { VIEW_MAIN, VIEW_ALT, VIEW_COUNT };

#define GRID_CELLS 8   /* 4 columns x 2 rows */
#define LIST_ROWS  4
#define LIST_COLS  5
#define TREND_POINTS 60   /* requests per minute, last hour */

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
