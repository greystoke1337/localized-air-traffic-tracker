#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl_port.h"
#include "lvgl.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_timer.h"
#include "user_config.h"
#include "driver/spi_master.h"
#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_io.h"
#include "src/axs15231b/esp_lcd_axs15231b.h"
#include "i2c_bsp.h"
#include "config.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

static const char *TAG = "lvgl_port";
static SemaphoreHandle_t lvgl_mux = NULL;

/* ── Boot status string — written by .ino WiFi code, read by LVGL timer ───── */
extern char boot_status[64];

static lv_obj_t *g_boot_scr        = NULL;
static lv_obj_t *g_dash_scr        = NULL;
static lv_obj_t *g_boot_status_lbl = NULL;

static uint16_t *trans_buf_1 = NULL;
static uint16_t *trans_buf_2 = NULL;
#if (Rotated == USER_DISP_ROT_90)
#define CHUNK_BYTES (LVGL_DMA_BUFF_LEN / 2)   /* two half-size buffers = same RAM as one */
#else
#define CHUNK_BYTES LVGL_DMA_BUFF_LEN         /* the unrotated path copies whole DMA-length chunks */
#endif
static SemaphoreHandle_t flush_done_semaphore;   /* used by the unrotated flush path only */
static volatile uint32_t s_flush_us_last = 0, s_flush_us_max = 0;

#define LCD_BIT_PER_PIXEL 16
#define BYTES_PER_PIXEL (LV_COLOR_FORMAT_GET_SIZE(LV_COLOR_FORMAT_RGB565))
#define BUFF_SIZE (EXAMPLE_LCD_H_RES * EXAMPLE_LCD_V_RES * BYTES_PER_PIXEL)

static const axs15231b_lcd_init_cmd_t lcd_init_cmds[] =
{
    {0x11, (uint8_t []){0x00}, 0, 100},
    {0x29, (uint8_t []){0x00}, 0, 100},
};

static bool example_notify_lvgl_flush_ready(esp_lcd_panel_io_handle_t panel_io,
                                             esp_lcd_panel_io_event_data_t *edata,
                                             void *user_ctx)
{
    BaseType_t TaskWoken;
    xSemaphoreGiveFromISR(flush_done_semaphore, &TaskWoken);
    return false;
}

static void example_increase_lvgl_tick(void *arg)
{
    lv_tick_inc(LVGL_TICK_PERIOD_MS);
}

static void example_lvgl_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *color_p)
{
    esp_lcd_panel_handle_t panel_handle = (esp_lcd_panel_handle_t)lv_display_get_user_data(disp);
#if (Rotated != USER_DISP_ROT_90)
    lv_draw_sw_rgb565_swap(color_p, lv_area_get_width(area) * lv_area_get_height(area));
#endif
#if (Rotated == USER_DISP_ROT_90)
    /* Full-frame render (640x172, landscape) -> panel rows (172 px wide, 640 tall).
       Rotate 270, byte-swap and copy in one pass straight into two DMA chunk
       buffers, so filling one chunk overlaps the QSPI send of the other.
       No semaphore wait: esp_lcd's SPI tx_color first waits for the previous
       colour transfer, so once draw_bitmap(k) returns chunk k-1 has gone out
       and its buffer (reused for chunk k+1) is free.
       Mapping matches lv_draw_sw_rotate(270): panel row r = source column r,
       panel column 171 - y = source row y. */
    (void)area;
    int64_t t0 = esp_timer_get_time();
    const uint16_t *src = (const uint16_t *)color_p;
    const int src_w  = EXAMPLE_LCD_V_RES;            /* 640 */
    const int src_h  = EXAMPLE_LCD_H_RES;            /* 172 */
    const int rows   = CHUNK_BYTES / (src_h * 2);   /* panel rows per chunk */
    const int chunks = src_w / rows;
    uint16_t *bufs[2] = { trans_buf_1, trans_buf_2 };
    for (int k = 0; k < chunks; k++) {
        uint16_t *dst = bufs[k & 1];
        int r0 = k * rows;
        for (int y = 0; y < src_h; y++) {
            const uint16_t *s_row = src + y * src_w + r0;
            uint16_t *d = dst + (src_h - 1 - y);
            for (int r = 0; r < rows; r++) {
                uint16_t v = s_row[r];
                *d = (uint16_t)((v >> 8) | (v << 8));
                d += src_h;
            }
        }
        esp_lcd_panel_draw_bitmap(panel_handle, 0, r0, src_h, r0 + rows, dst);
    }
    uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
    s_flush_us_last = us;
    if (us > s_flush_us_max) s_flush_us_max = us;
    lv_disp_flush_ready(disp);
#else
    const int flush_coun = (LVGL_SPIRAM_BUFF_LEN / LVGL_DMA_BUFF_LEN);
    const int offgap     = (EXAMPLE_LCD_V_RES / flush_coun);
    const int dmalen     = (LVGL_DMA_BUFF_LEN / 2);
    int offsetx1 = 0, offsety1 = 0;
    int offsetx2 = EXAMPLE_LCD_H_RES, offsety2 = offgap;
    uint16_t *map = (uint16_t *)color_p;
    xSemaphoreGive(flush_done_semaphore);
    for (int i = 0; i < flush_coun; i++) {
        xSemaphoreTake(flush_done_semaphore, portMAX_DELAY);
        memcpy(trans_buf_1, map, LVGL_DMA_BUFF_LEN);
        esp_lcd_panel_draw_bitmap(panel_handle, offsetx1, offsety1, offsetx2, offsety2, trans_buf_1);
        offsety1 += offgap;
        offsety2 += offgap;
        map += dmalen;
    }
    xSemaphoreTake(flush_done_semaphore, portMAX_DELAY);
    lv_disp_flush_ready(disp);
#endif
}

static void TouchInputReadCallback(lv_indev_t *indev, lv_indev_data_t *indevData)
{
    uint8_t read_touchpad_cmd[11] = {0xb5, 0xab, 0xa5, 0x5a, 0x0, 0x0, 0x0, 0x0e, 0x0, 0x0, 0x0};
    uint8_t buff[32] = {0};
    ESP_ERROR_CHECK_WITHOUT_ABORT(i2c_master_write_read_dev(disp_touch_dev_handle, read_touchpad_cmd, 11, buff, 32));
    uint16_t pointX = (((uint16_t)buff[2] & 0x0f) << 8) | (uint16_t)buff[3];
    uint16_t pointY = (((uint16_t)buff[4] & 0x0f) << 8) | (uint16_t)buff[5];
    if (buff[1] > 0 && buff[1] < 5) {
        if (pointX > EXAMPLE_LCD_V_RES) pointX = EXAMPLE_LCD_V_RES;
        if (pointY > EXAMPLE_LCD_H_RES) pointY = EXAMPLE_LCD_H_RES;
        indevData->state   = LV_INDEV_STATE_PRESSED;
        indevData->point.x = pointY;
        indevData->point.y = (EXAMPLE_LCD_V_RES - pointX);
    } else {
        indevData->state = LV_INDEV_STATE_RELEASED;
    }
}

static bool example_lvgl_lock(int timeout_ms)
{
    const TickType_t timeout_ticks = (timeout_ms == -1) ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    return xSemaphoreTake(lvgl_mux, timeout_ticks) == pdTRUE;
}

static void example_lvgl_unlock(void)
{
    assert(lvgl_mux && "bsp_display_start must be called first");
    xSemaphoreGive(lvgl_mux);
}

void example_lvgl_port_task(void *arg)
{
    uint32_t task_delay_ms = LVGL_TASK_MAX_DELAY_MS;
    for (;;) {
        if (example_lvgl_lock(-1)) {
            task_delay_ms = lv_timer_handler();
            example_lvgl_unlock();
        }
        if (task_delay_ms > LVGL_TASK_MAX_DELAY_MS)      task_delay_ms = LVGL_TASK_MAX_DELAY_MS;
        else if (task_delay_ms < LVGL_TASK_MIN_DELAY_MS) task_delay_ms = LVGL_TASK_MIN_DELAY_MS;
        vTaskDelay(pdMS_TO_TICKS(task_delay_ms));
    }
}

/* ── Boot status timer — polls boot_status[] every 200 ms ──────────────────── */
static void boot_status_timer_cb(lv_timer_t *t)
{
    (void)t;
    if (g_boot_status_lbl)
        lv_label_set_text(g_boot_status_lbl, boot_status);
}

/* ── Animation helper: animate lv_obj opacity ───────────────────────────────  */
static void anim_opa_cb(void *obj, int32_t v)
{
    lv_obj_set_style_opa((lv_obj_t *)obj, (lv_opa_t)v, 0);
}

/* ── Animation helper: animate lv_obj width ─────────────────────────────────  */
static void anim_width_cb(void *obj, int32_t v)
{
    lv_obj_set_width((lv_obj_t *)obj, v);
}

/* ── Boot screen ─────────────────────────────────────────────────────────────  */
static void create_boot_screen(void)
{
    g_boot_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(g_boot_scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(g_boot_scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(g_boot_scr, LV_OBJ_FLAG_SCROLLABLE);

    /* ── Phase 1: horizontal cyan scan bar sweeps left → right (0–400 ms) ── */
    lv_obj_t *scan_bar = lv_obj_create(g_boot_scr);
    lv_obj_set_pos(scan_bar, 0, 85);
    lv_obj_set_size(scan_bar, 0, 2);
    lv_obj_set_style_bg_color(scan_bar, lv_color_make(0, 200, 255), 0);
    lv_obj_set_style_bg_opa(scan_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(scan_bar, 0, 0);
    lv_obj_set_style_radius(scan_bar, 0, 0);
    lv_obj_set_style_pad_all(scan_bar, 0, 0);

    lv_anim_t a_scan;
    lv_anim_init(&a_scan);
    lv_anim_set_var(&a_scan, scan_bar);
    lv_anim_set_exec_cb(&a_scan, anim_width_cb);
    lv_anim_set_values(&a_scan, 0, 640);
    lv_anim_set_duration(&a_scan, 400);
    lv_anim_set_path_cb(&a_scan, lv_anim_path_ease_out);
    lv_anim_start(&a_scan);

    /* Fade scan bar out after it completes (start_delay = 420ms) */
    lv_anim_t a_scan_fade;
    lv_anim_init(&a_scan_fade);
    lv_anim_set_var(&a_scan_fade, scan_bar);
    lv_anim_set_exec_cb(&a_scan_fade, anim_opa_cb);
    lv_anim_set_values(&a_scan_fade, LV_OPA_COVER, LV_OPA_TRANSP);
    lv_anim_set_duration(&a_scan_fade, 150);
    lv_anim_set_delay(&a_scan_fade, 420);
    lv_anim_start(&a_scan_fade);

    /* ── Phase 2: "OVERHEAD" fades in (delay 400 ms) ────────────────────── */
    lv_obj_t *lbl_oh = lv_label_create(g_boot_scr);
    lv_label_set_text(lbl_oh, "OVERHEAD");
    lv_obj_set_style_text_font(lbl_oh, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(lbl_oh, lv_color_make(253, 160, 0), 0);
    lv_obj_set_style_opa(lbl_oh, LV_OPA_TRANSP, 0);
    lv_obj_align(lbl_oh, LV_ALIGN_CENTER, 0, -28);

    lv_anim_t a_oh;
    lv_anim_init(&a_oh);
    lv_anim_set_var(&a_oh, lbl_oh);
    lv_anim_set_exec_cb(&a_oh, anim_opa_cb);
    lv_anim_set_values(&a_oh, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_duration(&a_oh, 300);
    lv_anim_set_delay(&a_oh, 400);
    lv_anim_start(&a_oh);

    /* "TRACKER" fades in (delay 520 ms) */
    lv_obj_t *lbl_tr = lv_label_create(g_boot_scr);
    lv_label_set_text(lbl_tr, "TRACKER");
    lv_obj_set_style_text_font(lbl_tr, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(lbl_tr, lv_color_make(0, 200, 255), 0);
    lv_obj_set_style_opa(lbl_tr, LV_OPA_TRANSP, 0);
    lv_obj_align(lbl_tr, LV_ALIGN_CENTER, 0, 0);

    lv_anim_t a_tr;
    lv_anim_init(&a_tr);
    lv_anim_set_var(&a_tr, lbl_tr);
    lv_anim_set_exec_cb(&a_tr, anim_opa_cb);
    lv_anim_set_values(&a_tr, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_duration(&a_tr, 300);
    lv_anim_set_delay(&a_tr, 520);
    lv_anim_start(&a_tr);

    /* "DELTA" subtitle fades in (delay 660 ms) */
    lv_obj_t *lbl_delta = lv_label_create(g_boot_scr);
    lv_label_set_text(lbl_delta, "DELTA");
    lv_obj_set_style_text_font(lbl_delta, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_delta, lv_color_make(100, 180, 255), 0);
    lv_obj_set_style_opa(lbl_delta, LV_OPA_TRANSP, 0);
    lv_obj_align(lbl_delta, LV_ALIGN_CENTER, 0, 22);

    lv_anim_t a_delta;
    lv_anim_init(&a_delta);
    lv_anim_set_var(&a_delta, lbl_delta);
    lv_anim_set_exec_cb(&a_delta, anim_opa_cb);
    lv_anim_set_values(&a_delta, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_duration(&a_delta, 250);
    lv_anim_set_delay(&a_delta, 660);
    lv_anim_start(&a_delta);

    /* ── Phase 3: spinner (left side) ───────────────────────────────────── */
    lv_obj_t *spinner = lv_spinner_create(g_boot_scr);
    lv_obj_set_size(spinner, 40, 40);
    lv_obj_align(spinner, LV_ALIGN_LEFT_MID, 16, 0);
    lv_obj_set_style_arc_color(spinner, lv_color_make(0, 200, 255), LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(spinner, lv_color_make(20, 40, 80), LV_PART_MAIN);
    lv_obj_set_style_arc_width(spinner, 3, LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(spinner, 3, LV_PART_MAIN);
    lv_obj_set_style_opa(spinner, LV_OPA_TRANSP, 0);

    lv_anim_t a_sp;
    lv_anim_init(&a_sp);
    lv_anim_set_var(&a_sp, spinner);
    lv_anim_set_exec_cb(&a_sp, anim_opa_cb);
    lv_anim_set_values(&a_sp, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_duration(&a_sp, 200);
    lv_anim_set_delay(&a_sp, 700);
    lv_anim_start(&a_sp);

    /* ── Status label (bottom centre) ───────────────────────────────────── */
    g_boot_status_lbl = lv_label_create(g_boot_scr);
    lv_label_set_text(g_boot_status_lbl, boot_status);
    lv_obj_set_style_text_font(g_boot_status_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_boot_status_lbl, lv_color_make(180, 220, 255), 0);
    lv_obj_set_style_opa(g_boot_status_lbl, LV_OPA_TRANSP, 0);
    lv_obj_align(g_boot_status_lbl, LV_ALIGN_BOTTOM_MID, 0, -6);

    lv_anim_t a_st;
    lv_anim_init(&a_st);
    lv_anim_set_var(&a_st, g_boot_status_lbl);
    lv_anim_set_exec_cb(&a_st, anim_opa_cb);
    lv_anim_set_values(&a_st, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_duration(&a_st, 200);
    lv_anim_set_delay(&a_st, 700);
    lv_anim_start(&a_st);

    /* Timer polls boot_status[] every 200 ms */
    lv_timer_create(boot_status_timer_cb, 200, NULL);

    lv_scr_load(g_boot_scr);
}

/* ── ECAM dashboard: header, paged body, footer tabs ─────────────────────────  */
#define SCR_W          640
#define SCR_H          172
#define HDR_H          20
#define FTR_H          22
#define BODY_H         (SCR_H - HDR_H - FTR_H)
#define CELL_W         (SCR_W / 4)
#define CELL_H         (BODY_H / 2)
#define TAB_W          84
#define SYS_STALE_MS   5000
#define ROTATE_MS      15000
#define TOUCH_IDLE_MS  60000
#define SWIPE_PX       60
#define TAP_PX         20
#define PIN_PRESS_MS   800
#define SLIDE_MS       250

static const char *PAGE_CODE[PAGE_COUNT] = { "SRV", "TFC", "WX", "SYS", "CAB", "VIS" };
static const char *PAGE_NAME[PAGE_COUNT] = { "SERVER", "TRAFFIC", "WEATHER", "PC SYSTEMS", "ROOM SOUND", "VISUALIZER" };
static const char *VIEW_NAME[PAGE_COUNT][VIEW_COUNT] = {
    { "", "TREND" }, { "", "CLOSEST" }, { "", "DETAIL" }, { "", "CPU THREADS" },
    { "", "LAST 10 MIN" }, { "", "LEVEL" },
};

/* NULL label = no cell. TFC alt view is the closest-aircraft list instead of a grid. */
static const char *CELL_LABELS[PAGE_COUNT][VIEW_COUNT][GRID_CELLS] = {
    [PAGE_SRV] = {
        { "STATUS", "UPTIME", "REQ / MIN", "CACHE HIT", "ERRORS 1H", "RESPONSE", "MEMORY", "CPU" },
        { NULL },   /* request trend, see build_trend() */
    },
    [PAGE_TFC] = {
        { NULL },   /* flight card, see build_flight() */
        { NULL },   /* closest list, see build_list() */
    },
    [PAGE_WX] = {
        { "TEMP", "FEELS LIKE", "CONDITIONS", "WIND KM/H", "HUMIDITY", "UV", "SUNRISE", "SUNSET" },
        { "VISIBILITY", "RAIN", "WIND DIR", "UPDATED" },
    },
    [PAGE_SYS] = {
        { "CPU LOAD", "GPU LOAD", "RAM", "NET DOWN", "CPU TEMP", "GPU TEMP", "VRAM", "NET UP" },
        { NULL },   /* per-thread bars, see build_sys_alt() */
    },
};

static const char *LIST_HDR[LIST_COLS] = { "CALLSIGN", "TYPE", "ALT FT", "DIST", "PHASE" };
static const int   LIST_X[LIST_COLS]   = { 10, 150, 260, 390, 500 };

static lv_obj_t *g_view[PAGE_COUNT][VIEW_COUNT];
static lv_obj_t *g_cell_val[PAGE_COUNT][VIEW_COUNT][GRID_CELLS];
static lv_obj_t *g_list[LIST_ROWS][LIST_COLS];

enum { FL_CALL, FL_AIRLINE, FL_CAT, FL_TYPE, FL_REG, FL_ROUTE,
       FL_PHASE, FL_SQK, FL_ALT, FL_VS, FL_GS, FL_DIST, FL_COUNT };
static lv_obj_t *g_fl[FL_COUNT];

#define TREND_X      10
#define TREND_BASE   (BODY_H - 6)
#define TREND_MAX_H  96
#define TREND_BAR_W  6
/* Bar graphs are drawn by one object each (LV_EVENT_DRAW_MAIN), not one
   object per bar: hundreds of boxes exhaust LVGL's fixed 64 KB pool. */
#define BG_MAX 80
static lv_obj_t *mk_box(lv_obj_t *parent, int x, int y, int w, int h, uint32_t rgb);
typedef struct {
    uint16_t n, bar_w, step;
    bool     centered;           /* bars grow both ways from the middle */
    bool     caps;               /* peak marker per bar */
    int16_t  h[BG_MAX];          /* bar height, px */
    int16_t  cap[BG_MAX];        /* peak marker height, px */
    uint32_t color[BG_MAX];
} bargraph_t;

static void bargraph_draw_cb(lv_event_t *e)
{
    lv_obj_t *obj = (lv_obj_t *)lv_event_get_target(e);
    bargraph_t *g = (bargraph_t *)lv_event_get_user_data(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t c;
    lv_obj_get_coords(obj, &c);
    int mid = c.y1 + lv_area_get_height(&c) / 2;

    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_COVER;
    for (int i = 0; i < g->n; i++) {
        lv_area_t a;
        a.x1 = c.x1 + i * g->step;
        a.x2 = a.x1 + g->bar_w - 1;
        int h = g->h[i] < 1 ? 1 : g->h[i];
        if (g->centered) { a.y1 = mid - h / 2; a.y2 = a.y1 + h - 1; }
        else             { a.y2 = c.y2;        a.y1 = c.y2 - h + 1; }
        d.bg_color = lv_color_hex(g->color[i]);
        lv_draw_rect(layer, &d, &a);
        if (g->caps && g->cap[i] > 0) {
            a.y2 = c.y2 - g->cap[i];
            a.y1 = a.y2 - 1;
            d.bg_color = lv_color_hex(ECAM_MAGENTA);
            lv_draw_rect(layer, &d, &a);
        }
    }
}

static lv_obj_t *mk_bargraph(lv_obj_t *parent, bargraph_t *g, int x, int y, int w, int h,
                             int n, int bar_w, int step, bool centered, bool caps, uint32_t color)
{
    g->n = n > BG_MAX ? BG_MAX : n;
    g->bar_w = bar_w;
    g->step = step;
    g->centered = centered;
    g->caps = caps;
    for (int i = 0; i < g->n; i++) { g->h[i] = 1; g->cap[i] = 0; g->color[i] = color; }
    lv_obj_t *o = mk_box(parent, x, y, w, h, 0x000000);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_add_event_cb(o, bargraph_draw_cb, LV_EVENT_DRAW_MAIN, g);
    return o;
}

static bargraph_t g_srv_bg, g_snd_bg, g_spec_bg, g_wave_bg, g_sys_bg;
static lv_obj_t  *g_sys_graph = NULL;
static lv_obj_t  *g_sys_fill[3];          /* CPU, GPU, RAM load bars */
static lv_obj_t  *g_sys_nodata[VIEW_COUNT];
static lv_obj_t  *g_sys_cores_lbl = NULL;
static lv_obj_t  *g_fan_row[SYS_FANS], *g_fan_name[SYS_FANS], *g_fan_val[SYS_FANS], *g_fan_fill[SYS_FANS];
static uint32_t   g_sys_last_ms = 0;
static bool       g_sys_seen    = false;
static lv_obj_t  *g_srv_graph = NULL, *g_snd_graph = NULL, *g_spec_graph = NULL, *g_wave_graph = NULL;
static lv_obj_t *g_trend_peak = NULL;
static uint32_t  g_hold_until_ms = 0;
static bool      g_holding       = false;
static lv_obj_t *g_title  = NULL;
static lv_obj_t *g_memo   = NULL;
static lv_obj_t *g_clock  = NULL;
static lv_obj_t *g_mode   = NULL;
static lv_obj_t *g_tab[PAGE_COUNT];
static lv_obj_t *g_tab_lbl[PAGE_COUNT];

static int      g_page           = PAGE_SRV;
static int      g_view_idx       = VIEW_MAIN;
static bool     g_pinned         = false;
static bool     g_touched        = false;
static uint32_t g_last_touch_ms  = 0;
static uint32_t g_last_switch_ms = 0;
static lv_point_t g_press_pt;
static lv_point_t g_touch_pt;
static uint32_t g_press_ms       = 0;

static lv_obj_t *mk_box(lv_obj_t *parent, int x, int y, int w, int h, uint32_t rgb)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(rgb), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static lv_obj_t *mk_label(lv_obj_t *parent, const char *txt, const lv_font_t *font,
                          uint32_t rgb, int x, int y)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(rgb), 0);
    lv_obj_set_pos(l, x, y);
    return l;
}

static void build_grid(lv_obj_t *view, int page, int vi)
{
    for (int i = 0; i < GRID_CELLS; i++) {
        const char *lbl = CELL_LABELS[page][vi][i];
        if (!lbl) continue;
        int x = (i % 4) * CELL_W;
        int y = (i / 4) * CELL_H;
        mk_label(view, lbl, &lv_font_montserrat_12, ECAM_CYAN, x + 10, y + 8);
        lv_obj_t *val = mk_label(view, "--", &lv_font_montserrat_20, ECAM_GREEN, x + 10, y + 28);
        lv_obj_set_width(val, CELL_W - 14);
        g_cell_val[page][vi][i] = val;
    }
    for (int c = 1; c < 4; c++)
        mk_box(view, c * CELL_W, 6, 1, BODY_H - 12, 0x303030);
    mk_box(view, 6, CELL_H, SCR_W - 12, 1, 0x303030);
}

static void build_list(lv_obj_t *view)
{
    for (int c = 0; c < LIST_COLS; c++)
        mk_label(view, LIST_HDR[c], &lv_font_montserrat_12, ECAM_CYAN, LIST_X[c], 4);
    mk_box(view, 6, 20, SCR_W - 12, 1, 0x303030);
    for (int r = 0; r < LIST_ROWS; r++)
        for (int c = 0; c < LIST_COLS; c++)
            g_list[r][c] = mk_label(view, r == 0 && c == 0 ? "--" : "",
                                    &lv_font_montserrat_20, ECAM_GREEN, LIST_X[c], 24 + r * 26);
}

static void build_flight(lv_obj_t *view)
{
    const lv_font_t *f12 = &lv_font_montserrat_12;
    const lv_font_t *f20 = &lv_font_montserrat_20;

    g_fl[FL_CALL]    = mk_label(view, "--", f20, ECAM_GREEN, 10, 2);
    g_fl[FL_AIRLINE] = mk_label(view, "",   f12, ECAM_WHITE, 10, 26);
    g_fl[FL_CAT]     = mk_label(view, "TYPE", f12, ECAM_CYAN, 220, 4);
    g_fl[FL_TYPE]    = mk_label(view, "--", f20, ECAM_GREEN, 220, 18);
    mk_label(view, "REG", f12, ECAM_CYAN, 450, 4);
    g_fl[FL_REG]     = mk_label(view, "--", f20, ECAM_GREEN, 450, 18);
    mk_box(view, 6, 44, SCR_W - 12, 1, 0x303030);

    mk_label(view, "ROUTE", f12, ECAM_CYAN, 10, 48);
    g_fl[FL_ROUTE]   = mk_label(view, "--", f20, ECAM_GREEN, 10, 62);
    lv_obj_set_width(g_fl[FL_ROUTE], SCR_W - 20);
    mk_box(view, 6, 86, SCR_W - 12, 1, 0x303030);

    static const char *dash_lbl[4] = { "PHASE", "ALT FT", "GS KT", "DIST" };
    static const int   dash_val[4] = { FL_PHASE, FL_ALT, FL_GS, FL_DIST };
    for (int c = 0; c < 4; c++) {
        int x = c * CELL_W;
        if (c > 0) mk_box(view, x, 90, 1, BODY_H - 94, 0x303030);
        mk_label(view, dash_lbl[c], f12, ECAM_CYAN, x + 10, 90);
        g_fl[dash_val[c]] = mk_label(view, "--", f20, ECAM_GREEN, x + 10, 104);
    }
    g_fl[FL_SQK] = mk_label(view, "", f12, ECAM_GREEN, 0 * CELL_W + 70, 90);
    g_fl[FL_VS]  = mk_label(view, "", f12, ECAM_GREEN, 1 * CELL_W + 70, 90);
}

static void build_trend(lv_obj_t *view)
{
    const lv_font_t *f12 = &lv_font_montserrat_12;
    mk_label(view, "REQUESTS / MIN  LAST HOUR", f12, ECAM_CYAN, TREND_X, 4);
    g_trend_peak = mk_label(view, "PEAK --", f12, ECAM_WHITE, 330, 4);
    mk_box(view, TREND_X, TREND_BASE, TREND_POINTS * (TREND_BAR_W + 1), 1, 0x404040);
    g_srv_graph = mk_bargraph(view, &g_srv_bg, TREND_X, TREND_BASE - TREND_MAX_H, TREND_POINTS * (TREND_BAR_W + 1),
                              TREND_MAX_H, TREND_POINTS, TREND_BAR_W, TREND_BAR_W + 1, false, false, ECAM_GREEN);
    g_srv_bg.color[TREND_POINTS - 1] = ECAM_CYAN;

    static const char *side_lbl[4] = { "VISITORS", "NEW ROUTES", "ROUTES", "CLIENTS" };
    mk_box(view, 448, 6, 1, BODY_H - 12, 0x303030);
    for (int r = 0; r < 4; r++) {
        int y = 4 + r * 32;
        mk_label(view, side_lbl[r], f12, ECAM_CYAN, 458, y + 6);
        lv_obj_t *val = mk_label(view, "--", &lv_font_montserrat_20, ECAM_GREEN, 0, y);
        lv_obj_set_width(val, 90);
        lv_obj_set_style_text_align(val, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_pos(val, SCR_W - 100, y);
        g_cell_val[PAGE_SRV][VIEW_ALT][r] = val;
    }
}

/* ── SYS page (PC stats from the companion app) ─────────────────────────── */
#define SYS_BAR_W   (CELL_W - 20)
#define SYS_GRAPH_W 230
#define FAN_X       258
#define FAN_W       180

static void build_sys_bars(lv_obj_t *view)
{
    for (int i = 0; i < 3; i++) {
        int x = i * CELL_W + 10;
        mk_box(view, x, 54, SYS_BAR_W, 5, 0x303030);
        g_sys_fill[i] = mk_box(view, x, 54, 1, 5, ECAM_GREEN);
    }
}

static void build_sys_alt(lv_obj_t *view)
{
    const lv_font_t *f12 = &lv_font_montserrat_12;
    g_sys_cores_lbl = mk_label(view, "CPU THREADS", f12, ECAM_CYAN, TREND_X, 4);
    mk_box(view, TREND_X, TREND_BASE, SYS_GRAPH_W, 1, 0x404040);
    g_sys_graph = mk_bargraph(view, &g_sys_bg, TREND_X, TREND_BASE - TREND_MAX_H, SYS_GRAPH_W, TREND_MAX_H,
                              SYS_CORES, 10, 13, false, false, ECAM_GREEN);
    g_sys_bg.n = 0;

    mk_box(view, 248, 6, 1, BODY_H - 12, 0x303030);
    for (int r = 0; r < SYS_FANS; r++) {
        lv_obj_t *row = mk_box(view, FAN_X, 4 + r * 32, FAN_W, 28, 0x000000);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
        g_fan_name[r] = mk_label(row, "", f12, ECAM_CYAN, 0, 1);
        g_fan_val[r]  = mk_label(row, "", f12, ECAM_GREEN, 0, 1);
        lv_obj_set_width(g_fan_val[r], FAN_W - 70);
        lv_obj_set_style_text_align(g_fan_val[r], LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_x(g_fan_val[r], 70);
        mk_box(row, 0, 19, FAN_W, 5, 0x303030);
        g_fan_fill[r] = mk_box(row, 0, 19, 1, 5, ECAM_GREEN);
        lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
        g_fan_row[r] = row;
    }

    static const char *side_lbl[4] = { "CPU CLOCK", "GPU POWER", "DISK C:", "PC UPTIME" };
    mk_box(view, 448, 6, 1, BODY_H - 12, 0x303030);
    for (int r = 0; r < 4; r++) {
        int y = 4 + r * 32;
        mk_label(view, side_lbl[r], f12, ECAM_CYAN, 458, y + 6);
        lv_obj_t *val = mk_label(view, "--", &lv_font_montserrat_20, ECAM_GREEN, 0, y);
        lv_obj_set_width(val, 100);
        lv_obj_set_style_text_align(val, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_pos(val, SCR_W - 110, y);
        g_cell_val[PAGE_SYS][VIEW_ALT][r] = val;
    }
}

/* Drawn last so it covers the view until the PC app sends data */
static lv_obj_t *build_sys_nodata(lv_obj_t *view)
{
    lv_obj_t *o = mk_box(view, 0, 0, SCR_W, BODY_H, 0x000000);
    lv_obj_t *l = mk_label(o, "NO DATA", &lv_font_montserrat_20, ECAM_AMBER, 0, 0);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, -12);
    l = mk_label(o, "START DELTA SYS ON THE PC", &lv_font_montserrat_12, ECAM_CYAN, 0, 0);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, 14);
    return o;
}

static bool sys_stale(void)
{
    return !g_sys_seen || lv_tick_elaps(g_sys_last_ms) > SYS_STALE_MS;
}

/* ── Sound pages ─────────────────────────────────────────────────────────── */
#define DB_MIN        30.0f
#define DB_MAX       100.0f
#define METER_X      250
#define METER_W      370
#define METER_Y       40
#define METER_H       22
#define DB_CAUTION    70.0f
#define DB_WARNING    85.0f

static lv_obj_t *g_db_val = NULL, *g_db_fill = NULL, *g_db_peak = NULL;
static lv_obj_t *g_db_stats = NULL;

static uint32_t db_color(float db)
{
    if (db >= DB_WARNING) return ECAM_RED;
    if (db >= DB_CAUTION) return ECAM_AMBER;
    return ECAM_GREEN;
}

static int db_to_x(float db)
{
    if (db < DB_MIN) db = DB_MIN;
    if (db > DB_MAX) db = DB_MAX;
    return (int)((db - DB_MIN) / (DB_MAX - DB_MIN) * METER_W);
}

static void build_sound(lv_obj_t *view)
{
    const lv_font_t *f12 = &lv_font_montserrat_12;
    mk_label(view, "SOUND LEVEL", f12, ECAM_CYAN, 10, 8);
    /* Boxed ECAM readout. No transform scaling: it would need a layer buffer from LVGL's small pool. */
    lv_obj_t *box = mk_box(view, 10, 34, 110, 44, 0x000000);
    lv_obj_set_style_border_width(box, 1, 0);
    lv_obj_set_style_border_color(box, lv_color_hex(0x606060), 0);
    g_db_val = mk_label(box, "--", &lv_font_montserrat_20, ECAM_GREEN, 0, 0);
    lv_obj_align(g_db_val, LV_ALIGN_LEFT_MID, 12, 0);
    mk_label(box, "dB", f12, ECAM_CYAN, 76, 16);

    /* Horizontal meter with ECAM caution / warning bands */
    lv_obj_t *frame = mk_box(view, METER_X - 1, METER_Y - 1, METER_W + 2, METER_H + 2, 0x000000);
    lv_obj_set_style_border_width(frame, 1, 0);
    lv_obj_set_style_border_color(frame, lv_color_hex(0x606060), 0);
    mk_box(view, METER_X + db_to_x(DB_CAUTION), METER_Y + METER_H + 3,
           db_to_x(DB_WARNING) - db_to_x(DB_CAUTION), 3, ECAM_AMBER);
    mk_box(view, METER_X + db_to_x(DB_WARNING), METER_Y + METER_H + 3,
           METER_W - db_to_x(DB_WARNING), 3, ECAM_RED);
    g_db_fill = mk_box(view, METER_X, METER_Y, 1, METER_H, ECAM_GREEN);
    g_db_peak = mk_box(view, METER_X, METER_Y - 4, 3, METER_H + 8, ECAM_MAGENTA);
    for (int d = 40; d <= 100; d += 20) {
        char buf[8];
        snprintf(buf, sizeof(buf), "%d", d);
        int x = METER_X + db_to_x((float)d);
        mk_box(view, x, METER_Y + METER_H + 8, 1, 5, 0x909090);
        mk_label(view, buf, f12, ECAM_WHITE, x - 8, METER_Y + METER_H + 14);
    }
    g_db_stats = mk_label(view, "PEAK --   AVG 1 MIN --", f12, ECAM_GREEN, METER_X, 104);
}

static void build_sound_trend(lv_obj_t *view)
{
    mk_label(view, "SOUND LEVEL dB  10 S AVERAGES", &lv_font_montserrat_12, ECAM_CYAN, 10, 4);
    for (int d = 40; d <= 100; d += 20) {
        char buf[8];
        snprintf(buf, sizeof(buf), "%d", d);
        int y = TREND_BASE - (int)((d - DB_MIN) / (DB_MAX - DB_MIN) * TREND_MAX_H);
        mk_box(view, 40, y, SOUND_TREND * 9, 1, 0x282828);
        mk_label(view, buf, &lv_font_montserrat_12, ECAM_WHITE, 10, y - 7);
    }
    g_snd_graph = mk_bargraph(view, &g_snd_bg, 40, TREND_BASE - TREND_MAX_H, SOUND_TREND * 9, TREND_MAX_H,
                              SOUND_TREND, 8, 9, false, false, 0x303030);
}

static void build_spectrum(lv_obj_t *view)
{
    const int w = SCR_W / SPEC_BARS;
    g_spec_graph = mk_bargraph(view, &g_spec_bg, 2, 4, SCR_W - 4, BODY_H - 6,
                               SPEC_BARS, w - 4, w, false, true, ECAM_GREEN);
}

static void build_wave(lv_obj_t *view)
{
    const int w = SCR_W / WAVE_BARS;
    mk_box(view, 0, BODY_H / 2, SCR_W, 1, 0x303030);
    g_wave_graph = mk_bargraph(view, &g_wave_bg, 1, 4, SCR_W - 2, BODY_H - 8,
                               WAVE_BARS, w - 2, w, true, false, ECAM_CYAN);
}

static void refresh_chrome(void)
{
    char title[48];
    if (g_view_idx == VIEW_ALT)
        snprintf(title, sizeof(title), "%s  %s / %s", PAGE_CODE[g_page], PAGE_NAME[g_page],
                 VIEW_NAME[g_page][VIEW_ALT]);
    else if (g_page == PAGE_WX)
        snprintf(title, sizeof(title), "%s  %s - %s", PAGE_CODE[g_page], PAGE_NAME[g_page], LOCATION_NAME);
    else
        snprintf(title, sizeof(title), "%s  %s", PAGE_CODE[g_page], PAGE_NAME[g_page]);
    lv_label_set_text(g_title, title);

    for (int p = 0; p < PAGE_COUNT; p++) {
        if (!g_tab[p]) continue;
        bool on = (p == g_page);
        lv_obj_set_style_border_width(g_tab[p], on ? 1 : 0, 0);
        lv_obj_set_style_text_color(g_tab_lbl[p], lv_color_hex(on ? ECAM_WHITE : ECAM_CYAN), 0);
    }

    lv_label_set_text(g_mode, g_pinned ? "PIN" : "AUTO");
    lv_obj_set_style_text_color(g_mode, lv_color_hex(g_pinned ? ECAM_WHITE : ECAM_GREEN), 0);
    lv_obj_set_style_border_width(g_mode, g_pinned ? 1 : 0, 0);
}

static bool page_enabled(int p)
{
#if !SOUND_PAGES
    if (p == PAGE_CAB || p == PAGE_VIS) return false;
#endif
    return p >= 0 && p < PAGE_COUNT;
}

/* Next enabled page in direction dir (+1 / -1) */
static int step_page(int from, int dir)
{
    int p = from;
    for (int i = 0; i < PAGE_COUNT; i++) {
        p = (p + dir + PAGE_COUNT) % PAGE_COUNT;
        if (page_enabled(p)) return p;
    }
    return from;
}

static void slide_x_cb(void *obj, int32_t v) { lv_obj_set_x((lv_obj_t *)obj, v); }

static void slide_out_done(lv_anim_t *a)
{
    lv_obj_t *o = (lv_obj_t *)a->var;
    lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_x(o, 0);
}

static void slide(lv_obj_t *obj, int32_t from, int32_t to, lv_anim_completed_cb_t done)
{
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_exec_cb(&a, slide_x_cb);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, SLIDE_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    if (done) lv_anim_set_completed_cb(&a, done);
    lv_anim_start(&a);
}

/* Caller must hold the LVGL lock. dir: +1 slides the new page in from the
   right, -1 from the left, 0 switches instantly. */
static void show_page_dir(int page, int view, int dir)
{
    if (!page_enabled(page)) return;
    if (view < 0 || view >= VIEW_COUNT || !g_view[page][view]) view = VIEW_MAIN;
    lv_obj_t *old_v = g_view[g_page][g_view_idx];
    lv_obj_t *new_v = g_view[page][view];
    bool animate = dir != 0 && old_v && old_v != new_v && !lv_obj_has_flag(old_v, LV_OBJ_FLAG_HIDDEN);

    lv_anim_delete(NULL, slide_x_cb);   /* a new swipe cuts short the last slide */
    for (int p = 0; p < PAGE_COUNT; p++)
        for (int v = 0; v < VIEW_COUNT; v++) {
            lv_obj_t *o = g_view[p][v];
            if (!o) continue;
            lv_obj_set_x(o, 0);
            if (o != new_v && !(animate && o == old_v)) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
        }
    lv_obj_clear_flag(new_v, LV_OBJ_FLAG_HIDDEN);
    if (animate) {
        slide(new_v, dir * SCR_W, 0, NULL);
        slide(old_v, 0, -dir * SCR_W, slide_out_done);
    }
    g_page           = page;
    g_view_idx       = view;
    g_last_switch_ms = lv_tick_get();
    refresh_chrome();
}

/* Instant switch; only swipes slide (body_event_cb calls show_page_dir) */
static void show_page_locked(int page, int view)
{
    show_page_dir(page, view, 0);
}

static void note_touch(void)
{
    g_touched       = true;
    g_last_touch_ms = lv_tick_get();
}

static void body_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    lv_point_t p = g_press_pt;
    if (indev) lv_indev_get_point(indev, &p);
    g_touch_pt = p;

    if (code == LV_EVENT_PRESSED) {
        note_touch();
        g_press_pt = p;
        g_press_ms = lv_tick_get();
        return;
    }
    if (code != LV_EVENT_RELEASED && code != LV_EVENT_PRESS_LOST) return;

    note_touch();
    int dx = p.x - g_press_pt.x;
    int dy = p.y - g_press_pt.y;
    uint32_t held = lv_tick_elaps(g_press_ms);

    if (dx <= -SWIPE_PX)      show_page_dir(step_page(g_page, 1), VIEW_MAIN, 1);
    else if (dx >= SWIPE_PX)  show_page_dir(step_page(g_page, -1), VIEW_MAIN, -1);
    else if (LV_ABS(dx) < TAP_PX && LV_ABS(dy) < TAP_PX) {
        if (held >= PIN_PRESS_MS) {
            g_pinned = !g_pinned;
            refresh_chrome();
        } else {
            show_page_locked(g_page, g_view_idx == VIEW_MAIN ? VIEW_ALT : VIEW_MAIN);
        }
    }
}

static void tab_event_cb(lv_event_t *e)
{
    note_touch();
    int page = (int)(intptr_t)lv_event_get_user_data(e);
    show_page_locked(page, VIEW_MAIN);
}

static void ui_timer_cb(lv_timer_t *t)
{
    (void)t;
    time_t now_t = time(NULL);
    struct tm tm_now;
    localtime_r(&now_t, &tm_now);
    char clk[8];
    if (tm_now.tm_year + 1900 >= 2024)
        snprintf(clk, sizeof(clk), "%02d:%02d", tm_now.tm_hour, tm_now.tm_min);
    else
        strcpy(clk, "--:--");
    lv_label_set_text(g_clock, clk);

    bool stale = sys_stale();
    for (int v = 0; v < VIEW_COUNT; v++) {
        if (!g_sys_nodata[v]) continue;
        if (stale) lv_obj_clear_flag(g_sys_nodata[v], LV_OBJ_FLAG_HIDDEN);
        else       lv_obj_add_flag(g_sys_nodata[v], LV_OBJ_FLAG_HIDDEN);
    }

    if (g_pinned) return;
    if (g_touched && lv_tick_elaps(g_last_touch_ms) < TOUCH_IDLE_MS) return;
    if (g_holding) {
        if ((int32_t)(lv_tick_get() - g_hold_until_ms) < 0) return;
        g_holding = false;
    }
    if (lv_tick_elaps(g_last_switch_ms) >= ROTATE_MS) {
        int next = step_page(g_page, 1);
        if (next == PAGE_SYS && stale) next = step_page(next, 1);
        show_page_dir(next, VIEW_MAIN, 0);
    }
}

static void build_dashboard(lv_obj_t *scr)
{
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* Header: page title, memo, clock */
    g_title = mk_label(scr, "", &lv_font_montserrat_12, ECAM_WHITE, 8, 3);
    g_memo  = mk_label(scr, "", &lv_font_montserrat_12, ECAM_AMBER, 0, 3);
    lv_obj_align(g_memo, LV_ALIGN_TOP_MID, 0, 3);
    g_clock = mk_label(scr, "--:--", &lv_font_montserrat_12, ECAM_GREEN, 0, 3);
    lv_obj_align(g_clock, LV_ALIGN_TOP_RIGHT, -8, 3);
    mk_box(scr, 0, HDR_H - 1, SCR_W, 1, 0x404040);

    /* Body: touch surface holding every page view */
    lv_obj_t *body = mk_box(scr, 0, HDR_H, SCR_W, BODY_H, 0x000000);
    lv_obj_add_flag(body, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(body, body_event_cb, LV_EVENT_ALL, NULL);

    for (int p = 0; p < PAGE_COUNT; p++) {
        for (int v = 0; v < VIEW_COUNT; v++) {
            bool is_list   = (p == PAGE_TFC && v == VIEW_ALT);
            bool is_flight = (p == PAGE_TFC && v == VIEW_MAIN);
            bool is_trend  = (p == PAGE_SRV && v == VIEW_ALT);
            bool is_sound  = (p == PAGE_CAB || p == PAGE_VIS);
            bool is_sys    = (p == PAGE_SYS);
            if (!page_enabled(p)) { g_view[p][v] = NULL; continue; }
            if (!is_list && !is_flight && !is_trend && !is_sound && !is_sys && !CELL_LABELS[p][v][0]) {
                g_view[p][v] = NULL;
                continue;
            }
            lv_obj_t *view = mk_box(body, 0, 0, SCR_W, BODY_H, 0x000000);
            lv_obj_set_style_bg_opa(view, LV_OPA_TRANSP, 0);
            if (is_list)        build_list(view);
            else if (is_flight) build_flight(view);
            else if (is_trend)  build_trend(view);
            else if (p == PAGE_CAB) { if (v == VIEW_MAIN) build_sound(view); else build_sound_trend(view); }
            else if (p == PAGE_VIS) { if (v == VIEW_MAIN) build_spectrum(view); else build_wave(view); }
            else if (p == PAGE_SYS && v == VIEW_ALT) build_sys_alt(view);
            else         build_grid(view, p, v);
            if (p == PAGE_SYS) {
                if (v == VIEW_MAIN) build_sys_bars(view);
                g_sys_nodata[v] = build_sys_nodata(view);
            }
            g_view[p][v] = view;
        }
    }

    /* Footer: page tabs + rotation mode */
    int fy = SCR_H - FTR_H;
    mk_box(scr, 0, fy, SCR_W, 1, 0x404040);
    int slot = 0;
    for (int p = 0; p < PAGE_COUNT; p++) {
        if (!page_enabled(p)) { g_tab[p] = NULL; continue; }
        lv_obj_t *tab = mk_box(scr, 6 + slot++ * (TAB_W + 6), fy + 3, TAB_W, FTR_H - 5, 0x000000);
        lv_obj_set_style_border_color(tab, lv_color_hex(ECAM_WHITE), 0);
        lv_obj_add_flag(tab, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(tab, tab_event_cb, LV_EVENT_CLICKED, (void *)(intptr_t)p);
        lv_obj_t *lbl = lv_label_create(tab);
        lv_label_set_text(lbl, PAGE_CODE[p]);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_12, 0);
        lv_obj_center(lbl);
        g_tab[p]     = tab;
        g_tab_lbl[p] = lbl;
    }
    g_mode = mk_label(scr, "AUTO", &lv_font_montserrat_12, ECAM_GREEN, 0, 0);
    lv_obj_set_style_border_color(g_mode, lv_color_hex(ECAM_WHITE), 0);
    lv_obj_set_style_pad_hor(g_mode, 4, 0);
    lv_obj_align(g_mode, LV_ALIGN_BOTTOM_RIGHT, -8, -4);

    show_page_locked(PAGE_SRV, VIEW_MAIN);
}

/* ── Called from .ino after WiFi is ready — switches to dashboard screen ────── */
void lvgl_switch_to_dashboard(void)
{
    if (!example_lvgl_lock(2000)) return;
    g_dash_scr = lv_obj_create(NULL);
    build_dashboard(g_dash_scr);
    lv_timer_create(ui_timer_cb, 1000, NULL);
    lv_scr_load_anim(g_dash_scr, LV_SCR_LOAD_ANIM_FADE_IN, 300, 0, false);
    example_lvgl_unlock();
}

void lvgl_set_cell(int page, int view, int idx, const char *val, uint32_t rgb)
{
    if (page < 0 || page >= PAGE_COUNT || view < 0 || view >= VIEW_COUNT) return;
    if (idx < 0 || idx >= GRID_CELLS || !val) return;
    lv_obj_t *lbl = g_cell_val[page][view][idx];
    if (!lbl) return;
    if (!example_lvgl_lock(500)) return;
    lv_label_set_text(lbl, val);
    lv_obj_set_style_text_color(lbl, lv_color_hex(rgb), 0);
    /* Text too wide for one line at 20 px drops to 12 px instead of wrapping into the divider */
    lv_point_t sz;
    lv_text_get_size(&sz, val, &lv_font_montserrat_20, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    int32_t w = lv_obj_get_style_width(lbl, LV_PART_MAIN);
    bool small = w > 0 && sz.x > w;
    lv_obj_set_style_text_font(lbl, small ? &lv_font_montserrat_12 : &lv_font_montserrat_20, 0);
    lv_obj_set_style_pad_top(lbl, small ? 4 : 0, 0);
    example_lvgl_unlock();
}

void lvgl_set_flight(const lvgl_flight_t *f)
{
    if (!f || !g_fl[FL_CALL]) return;
    if (!example_lvgl_lock(500)) return;
    const char *txt[FL_COUNT] = {
        f->callsign, f->airline, f->category, f->type_name, f->reg, f->route,
        f->phase, f->squawk, f->alt, f->vs, f->gs, f->dist,
    };
    for (int i = 0; i < FL_COUNT; i++)
        lv_label_set_text(g_fl[i], txt[i] ? txt[i] : "");
    lv_obj_set_style_text_color(g_fl[FL_CALL],  lv_color_hex(f->callsign_rgb), 0);
    lv_obj_set_style_text_color(g_fl[FL_PHASE], lv_color_hex(f->phase_rgb), 0);
    lv_obj_set_style_text_color(g_fl[FL_SQK],   lv_color_hex(f->squawk_rgb), 0);
    lv_obj_set_style_text_color(g_fl[FL_VS],    lv_color_hex(f->vs_rgb), 0);
    lv_obj_set_style_text_color(g_fl[FL_DIST],  lv_color_hex(f->dist_rgb), 0);
    example_lvgl_unlock();
}

void lvgl_set_trend(const uint16_t vals[TREND_POINTS])
{
    if (!vals || !g_trend_peak) return;
    uint16_t peak = 0;
    for (int i = 0; i < TREND_POINTS; i++) if (vals[i] > peak) peak = vals[i];
    if (!example_lvgl_lock(500)) return;
    for (int i = 0; i < TREND_POINTS; i++)
        g_srv_bg.h[i] = peak ? (vals[i] * TREND_MAX_H + peak - 1) / peak : 1;
    lv_obj_invalidate(g_srv_graph);
    char buf[20];
    snprintf(buf, sizeof(buf), "PEAK %u", peak);
    lv_label_set_text(g_trend_peak, buf);
    example_lvgl_unlock();
}

void lvgl_set_sound(float db, float peak_db, float avg_db)
{
    if (!g_db_val) return;
    if (!example_lvgl_lock(5)) return;
    char buf[40];
    snprintf(buf, sizeof(buf), "%.0f", db);
    lv_label_set_text(g_db_val, buf);
    lv_obj_set_style_text_color(g_db_val, lv_color_hex(db_color(db)), 0);
    int w = db_to_x(db);
    lv_obj_set_width(g_db_fill, w < 1 ? 1 : w);
    lv_obj_set_style_bg_color(g_db_fill, lv_color_hex(db_color(db)), 0);
    lv_obj_set_x(g_db_peak, METER_X + db_to_x(peak_db) - 1);
    snprintf(buf, sizeof(buf), "PEAK %.0f   AVG 1 MIN %.0f", peak_db, avg_db);
    lv_label_set_text(g_db_stats, buf);
    example_lvgl_unlock();
}

void lvgl_set_sound_trend(const float vals[SOUND_TREND])
{
    if (!vals || !g_snd_graph) return;
    if (!example_lvgl_lock(50)) return;
    for (int i = 0; i < SOUND_TREND; i++) {
        float v = vals[i];
        int h = v <= DB_MIN ? 1 : (int)((v - DB_MIN) / (DB_MAX - DB_MIN) * TREND_MAX_H);
        g_snd_bg.h[i] = h > TREND_MAX_H ? TREND_MAX_H : h;
        g_snd_bg.color[i] = v > 0 ? db_color(v) : 0x303030;
    }
    lv_obj_invalidate(g_snd_graph);
    example_lvgl_unlock();
}

void lvgl_set_spectrum(const float bars[SPEC_BARS], const float peaks[SPEC_BARS])
{
    if (!bars || !peaks || !g_spec_graph) return;
    if (!example_lvgl_lock(5)) return;
    const int max_h = BODY_H - 10;
    for (int i = 0; i < SPEC_BARS; i++) {
        float v  = bars[i]  < 0 ? 0 : (bars[i]  > 1 ? 1 : bars[i]);
        float pk = peaks[i] < 0 ? 0 : (peaks[i] > 1 ? 1 : peaks[i]);
        g_spec_bg.h[i]     = (int16_t)(v * max_h);
        g_spec_bg.cap[i]   = (int16_t)(pk * max_h) + 2;
        g_spec_bg.color[i] = v > 0.85f ? ECAM_RED : v > 0.65f ? ECAM_AMBER : ECAM_GREEN;
    }
    lv_obj_invalidate(g_spec_graph);
    example_lvgl_unlock();
}

void lvgl_set_wave(const float env[WAVE_BARS])
{
    if (!env || !g_wave_graph) return;
    if (!example_lvgl_lock(5)) return;
    const int max_h = BODY_H - 10;
    for (int i = 0; i < WAVE_BARS; i++) {
        float v = env[i] < 0 ? 0 : (env[i] > 1 ? 1 : env[i]);
        g_wave_bg.h[i] = (int16_t)(v * max_h);
    }
    lv_obj_invalidate(g_wave_graph);
    example_lvgl_unlock();
}

int lvgl_current_view(void) { return g_view_idx; }

void lvgl_flush_stats(uint32_t *last_us, uint32_t *max_us)
{
    *last_us = s_flush_us_last;
    *max_us  = s_flush_us_max;
    s_flush_us_max = 0;
}

static uint32_t level_color(float v, float caution, float warning)
{
    return v >= warning ? ECAM_RED : v >= caution ? ECAM_AMBER : ECAM_GREEN;
}

static void sys_text(lv_obj_t *lbl, float v, const char *fmt, uint32_t rgb)
{
    if (!lbl) return;
    char buf[24];
    if (v < 0) { lv_label_set_text(lbl, "--"); rgb = ECAM_GREY; }
    else       { snprintf(buf, sizeof(buf), fmt, v); lv_label_set_text(lbl, buf); }
    lv_obj_set_style_text_color(lbl, lv_color_hex(rgb), 0);
}

static void sys_bar(lv_obj_t *fill, float pct, uint32_t rgb)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int w = (int)(pct * SYS_BAR_W / 100);
    lv_obj_set_width(fill, w < 1 ? 1 : w);
    lv_obj_set_style_bg_color(fill, lv_color_hex(rgb), 0);
}

void lvgl_set_sys(const lvgl_sys_t *s)
{
    if (!s || !g_sys_graph) return;
    if (!example_lvgl_lock(200)) return;
    lv_obj_t **m = g_cell_val[PAGE_SYS][VIEW_MAIN];
    lv_obj_t **a = g_cell_val[PAGE_SYS][VIEW_ALT];
    char buf[32];

    uint32_t c_cpu = level_color(s->cpu, 85, 95);
    uint32_t c_gpu = level_color(s->gpu, 85, 95);
    uint32_t c_ram = level_color(s->ram, 85, 95);
    sys_text(m[0], s->cpu, "%.0f %%", c_cpu);
    sys_text(m[1], s->gpu, "%.0f %%", c_gpu);
    sys_text(m[2], s->ram, "%.0f %%", c_ram);
    sys_bar(g_sys_fill[0], s->cpu, c_cpu);
    sys_bar(g_sys_fill[1], s->gpu, c_gpu);
    sys_bar(g_sys_fill[2], s->ram, c_ram);
    if (s->ram >= 0 && s->ram_used_gb >= 0 && s->ram_total_gb > 0) {
        snprintf(buf, sizeof(buf), "%.1f/%.0f GB", s->ram_used_gb, s->ram_total_gb);
        lv_label_set_text(m[2], buf);
    }
    sys_text(m[3], s->net_down_mbps, s->net_down_mbps < 100 ? "%.1f Mb/s" : "%.0f Mb/s", ECAM_GREEN);
    sys_text(m[4], s->cpu_temp, "%.0f \xC2\xB0" "C", level_color(s->cpu_temp, 85, 95));
    sys_text(m[5], s->gpu_temp, "%.0f \xC2\xB0" "C", level_color(s->gpu_temp, 80, 90));
    if (s->vram_used_gb >= 0 && s->vram_total_gb > 0) {
        snprintf(buf, sizeof(buf), "%.1f/%.0f GB", s->vram_used_gb, s->vram_total_gb);
        lv_label_set_text(m[6], buf);
        lv_obj_set_style_text_color(m[6], lv_color_hex(
            level_color(s->vram_used_gb * 100 / s->vram_total_gb, 90, 98)), 0);
    } else {
        sys_text(m[6], -1, "", 0);
    }
    sys_text(m[7], s->net_up_mbps, s->net_up_mbps < 100 ? "%.1f Mb/s" : "%.0f Mb/s", ECAM_GREEN);

    sys_text(a[0], s->cpu_ghz, "%.2f GHz", ECAM_GREEN);
    sys_text(a[1], s->gpu_watts, "%.0f W", ECAM_GREEN);
    sys_text(a[2], s->disk, "%.0f %%", level_color(s->disk, 90, 97));
    if (s->uptime_h >= 48) sys_text(a[3], s->uptime_h / 24, "%.0f d", ECAM_GREEN);
    else                   sys_text(a[3], s->uptime_h, "%.1f h", ECAM_GREEN);

    int n = s->cores < 0 ? 0 : (s->cores > SYS_CORES ? SYS_CORES : s->cores);
    g_sys_bg.n = n;
    if (n > 0) {
        int step = SYS_GRAPH_W / n;
        g_sys_bg.step  = step > 16 ? 16 : step;
        g_sys_bg.bar_w = g_sys_bg.step > 3 ? g_sys_bg.step - 2 : 1;
    }
    for (int i = 0; i < n; i++) {
        float v = s->core[i] < 0 ? 0 : (s->core[i] > 100 ? 100 : s->core[i]);
        g_sys_bg.h[i] = (int16_t)(v * TREND_MAX_H / 100);
        g_sys_bg.color[i] = level_color(v, 85, 95);
    }
    snprintf(buf, sizeof(buf), "CPU THREADS (%d)", n);
    lv_label_set_text(g_sys_cores_lbl, buf);
    lv_obj_invalidate(g_sys_graph);

    for (int r = 0; r < SYS_FANS; r++) {
        if (r >= s->fans) { lv_obj_add_flag(g_fan_row[r], LV_OBJ_FLAG_HIDDEN); continue; }
        lv_obj_clear_flag(g_fan_row[r], LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(g_fan_name[r], s->fan_name[r]);
        float duty = s->fan_duty[r];
        if (s->fan_rpm[r] <= 0)  snprintf(buf, sizeof(buf), "STOPPED");
        else if (duty >= 0)      snprintf(buf, sizeof(buf), "%d RPM  %.0f%%", s->fan_rpm[r], duty);
        else                     snprintf(buf, sizeof(buf), "%d RPM", s->fan_rpm[r]);
        lv_label_set_text(g_fan_val[r], buf);
        lv_obj_set_style_text_color(g_fan_val[r], lv_color_hex(s->fan_rpm[r] > 0 ? ECAM_GREEN : ECAM_WHITE), 0);
        int w = duty > 0 ? (int)((duty > 100 ? 100 : duty) * FAN_W / 100) : 1;
        lv_obj_set_width(g_fan_fill[r], w < 1 ? 1 : w);
    }

    g_sys_last_ms = lv_tick_get();
    g_sys_seen    = true;
    for (int v = 0; v < VIEW_COUNT; v++)
        if (g_sys_nodata[v]) lv_obj_add_flag(g_sys_nodata[v], LV_OBJ_FLAG_HIDDEN);
    example_lvgl_unlock();
}

void lvgl_auto_call(int page, uint32_t hold_ms)
{
    if (!g_title || g_pinned) return;
    if (!example_lvgl_lock(500)) return;
    show_page_locked(page, VIEW_MAIN);
    g_holding       = true;
    g_hold_until_ms = lv_tick_get() + hold_ms;
    example_lvgl_unlock();
}

void lvgl_set_list_row(int row, const char *cols[LIST_COLS], uint32_t rgb)
{
    if (row < 0 || row >= LIST_ROWS || !g_list[row][0]) return;
    if (!example_lvgl_lock(500)) return;
    for (int c = 0; c < LIST_COLS; c++) {
        lv_label_set_text(g_list[row][c], cols && cols[c] ? cols[c] : "");
        lv_obj_set_style_text_color(g_list[row][c], lv_color_hex(rgb), 0);
    }
    example_lvgl_unlock();
}

void lvgl_set_memo(const char *text, uint32_t rgb)
{
    if (!g_memo) return;
    if (!example_lvgl_lock(500)) return;
    lv_label_set_text(g_memo, text ? text : "");
    lv_obj_set_style_text_color(g_memo, lv_color_hex(rgb), 0);
    lv_obj_align(g_memo, LV_ALIGN_TOP_MID, 0, 3);
    example_lvgl_unlock();
}

void lvgl_show_page(int page)
{
    if (!g_title) return;
    if (!example_lvgl_lock(500)) return;
    show_page_locked(page, VIEW_MAIN);
    example_lvgl_unlock();
}

void lvgl_toggle_pin(void)
{
    if (!g_title) return;
    if (!example_lvgl_lock(500)) return;
    g_pinned = !g_pinned;
    refresh_chrome();
    example_lvgl_unlock();
}

int  lvgl_current_page(void) { return g_page; }
bool lvgl_is_pinned(void)    { return g_pinned; }

void lvgl_last_touch(int *x, int *y, uint32_t *age_ms)
{
    if (x) *x = g_touch_pt.x;
    if (y) *y = g_touch_pt.y;
    if (age_ms) *age_ms = g_touched ? lv_tick_elaps(g_last_touch_ms) : UINT32_MAX;
}


/* ── Hardware + LVGL init. Spawns LVGL task and shows boot screen. ───────────  */
void lvgl_port_init(void)
{
    flush_done_semaphore = xSemaphoreCreateBinary();
    assert(flush_done_semaphore);
    ESP_LOGI(TAG, "Initialize LCD RESET GPIO");

    gpio_config_t gpio_conf = {};
    gpio_conf.intr_type     = GPIO_INTR_DISABLE;
    gpio_conf.mode          = GPIO_MODE_OUTPUT;
    gpio_conf.pin_bit_mask  = ((uint64_t)0X01 << EXAMPLE_PIN_NUM_LCD_RST);
    gpio_conf.pull_down_en  = GPIO_PULLDOWN_DISABLE;
    gpio_conf.pull_up_en    = GPIO_PULLUP_ENABLE;
    ESP_ERROR_CHECK_WITHOUT_ABORT(gpio_config(&gpio_conf));

    ESP_LOGI(TAG, "Initialize QSPI bus");
    spi_bus_config_t buscfg = {};
    buscfg.data0_io_num     = EXAMPLE_PIN_NUM_LCD_DATA0;
    buscfg.data1_io_num     = EXAMPLE_PIN_NUM_LCD_DATA1;
    buscfg.sclk_io_num      = EXAMPLE_PIN_NUM_LCD_PCLK;
    buscfg.data2_io_num     = EXAMPLE_PIN_NUM_LCD_DATA2;
    buscfg.data3_io_num     = EXAMPLE_PIN_NUM_LCD_DATA3;
    buscfg.max_transfer_sz  = LVGL_DMA_BUFF_LEN;
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &buscfg, SPI_DMA_CH_AUTO));

    ESP_LOGI(TAG, "Install panel IO");
    esp_lcd_panel_io_handle_t panel_io = NULL;
    esp_lcd_panel_handle_t    panel    = NULL;

    esp_lcd_panel_io_spi_config_t io_config = {};
    io_config.cs_gpio_num          = EXAMPLE_PIN_NUM_LCD_CS;
    io_config.dc_gpio_num          = -1;
    io_config.spi_mode             = 3;
    io_config.pclk_hz              = 40 * 1000 * 1000;
    io_config.trans_queue_depth    = 10;
    io_config.on_color_trans_done  = example_notify_lvgl_flush_ready;
    io_config.lcd_cmd_bits         = 32;
    io_config.lcd_param_bits       = 8;
    io_config.flags.quad_mode      = true;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(LCD_HOST, &io_config, &panel_io));

    axs15231b_vendor_config_t vendor_config = {};
    vendor_config.flags.use_qspi_interface = 1;
    vendor_config.init_cmds      = lcd_init_cmds;
    vendor_config.init_cmds_size = sizeof(lcd_init_cmds) / sizeof(lcd_init_cmds[0]);

    esp_lcd_panel_dev_config_t panel_config = {};
    panel_config.reset_gpio_num  = -1;
    panel_config.rgb_ele_order   = LCD_RGB_ELEMENT_ORDER_RGB;
    panel_config.bits_per_pixel  = LCD_BIT_PER_PIXEL;
    panel_config.vendor_config   = &vendor_config;

    ESP_LOGI(TAG, "Install panel driver");
    ESP_ERROR_CHECK(esp_lcd_new_panel_axs15231b(panel_io, &panel_config, &panel));

    ESP_ERROR_CHECK(gpio_set_level(EXAMPLE_PIN_NUM_LCD_RST, 1));
    vTaskDelay(pdMS_TO_TICKS(30));
    ESP_ERROR_CHECK(gpio_set_level(EXAMPLE_PIN_NUM_LCD_RST, 0));
    vTaskDelay(pdMS_TO_TICKS(250));
    ESP_ERROR_CHECK(gpio_set_level(EXAMPLE_PIN_NUM_LCD_RST, 1));
    vTaskDelay(pdMS_TO_TICKS(30));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));

    lv_init();

    lv_display_t *disp = lv_display_create(EXAMPLE_LCD_H_RES, EXAMPLE_LCD_V_RES);
    lv_display_set_flush_cb(disp, example_lvgl_flush_cb);

    uint8_t *buffer_1 = (uint8_t *)heap_caps_malloc(BUFF_SIZE, MALLOC_CAP_SPIRAM);
    uint8_t *buffer_2 = (uint8_t *)heap_caps_malloc(BUFF_SIZE, MALLOC_CAP_SPIRAM);
    assert(buffer_1);
    assert(buffer_2);
    trans_buf_1 = (uint16_t *)heap_caps_malloc(CHUNK_BYTES, MALLOC_CAP_DMA);
    trans_buf_2 = (uint16_t *)heap_caps_malloc(CHUNK_BYTES, MALLOC_CAP_DMA);
    assert(trans_buf_1 && trans_buf_2);
    lv_display_set_buffers(disp, buffer_1, buffer_2, BUFF_SIZE, LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_user_data(disp, panel);
#if (Rotated == USER_DISP_ROT_90)
    lv_display_set_rotation(disp, LV_DISPLAY_ROTATION_270);
#endif

    lv_indev_t *touch_indev = lv_indev_create();
    lv_indev_set_type(touch_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(touch_indev, TouchInputReadCallback);

    ESP_LOGI(TAG, "Install LVGL tick timer");
    esp_timer_create_args_t lvgl_tick_timer_args = {};
    lvgl_tick_timer_args.callback = &example_increase_lvgl_tick;
    lvgl_tick_timer_args.name     = "lvgl_tick";
    esp_timer_handle_t lvgl_tick_timer = NULL;
    ESP_ERROR_CHECK(esp_timer_create(&lvgl_tick_timer_args, &lvgl_tick_timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(lvgl_tick_timer, LVGL_TICK_PERIOD_MS * 1000));

    lvgl_mux = xSemaphoreCreateMutex();
    assert(lvgl_mux);
    xTaskCreatePinnedToCore(example_lvgl_port_task, "LVGL", LVGL_TASK_STACK_SIZE, NULL, LVGL_TASK_PRIORITY, NULL, 0);

    if (example_lvgl_lock(-1)) {
        create_boot_screen();
        example_lvgl_unlock();
    }
}
