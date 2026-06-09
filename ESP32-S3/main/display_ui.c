/**
 * @file display_ui.c
 * @brief ADR-045: LVGL 4-view button-switchable UI — Dashboard | Vitals | Presence | System.
 *
 * 320x240 ILI9341 TFT LCD. Dark theme (#0a0a0f bg) with cyan (#00d4ff) accent.
 * Button (GPIO 0 BOOT) cycles through views.
 * Reads from adaptive_controller_feature_state() for realtime sensor data.
 */

#include "display_ui.h"
#include "nvs_config.h"
#include "csi_collector.h"
#include "adaptive_controller.h"
#include "sdkconfig.h"

extern nvs_config_t g_nvs_config;

#if CONFIG_DISPLAY_ENABLE

#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "edge_processing.h"

static const char *TAG = "disp_ui";

#define DISP_H_RES  320
#define DISP_V_RES  240

/* ---- Theme colors ---- */
#define COLOR_BG        lv_color_make(0x0A, 0x0A, 0x0F)
#define COLOR_CYAN      lv_color_make(0x00, 0xD4, 0xFF)
#define COLOR_AMBER     lv_color_make(0xFF, 0xB0, 0x00)
#define COLOR_GREEN     lv_color_make(0x00, 0xFF, 0x80)
#define COLOR_RED       lv_color_make(0xFF, 0x40, 0x40)
#define COLOR_DIM       lv_color_make(0x30, 0x30, 0x40)
#define COLOR_TEXT       lv_color_make(0xCC, 0xCC, 0xDD)
#define COLOR_TEXT_DIM   lv_color_make(0x66, 0x66, 0x77)

#define CHART_POINTS    60
#define NUM_VIEWS       4
#define VIEW_DASHBOARD  0
#define VIEW_VITALS     1
#define VIEW_PRESENCE   2
#define VIEW_SYSTEM     3

/* ---- View state ---- */
static uint8_t s_current_view = VIEW_DASHBOARD;
static lv_obj_t *s_views[NUM_VIEWS] = {NULL};
static lv_obj_t *s_view_indicator = NULL;

/* Dashboard */
static lv_obj_t *s_dash_chart      = NULL;
static lv_chart_series_t *s_csi_series = NULL;

/* Vitals */
static lv_obj_t *s_vital_chart     = NULL;
static lv_chart_series_t *s_breath_series = NULL;
static lv_chart_series_t *s_hr_series     = NULL;
static lv_obj_t *s_vital_bpm_br    = NULL;
static lv_obj_t *s_vital_bpm_hr    = NULL;

/* Presence */
#define GRID_COLS  4
#define GRID_ROWS  4
static lv_obj_t *s_grid_cells[GRID_COLS * GRID_ROWS];
static lv_obj_t *s_presence_label = NULL;

/* System */
static lv_obj_t *s_sys_cpu         = NULL;
static lv_obj_t *s_sys_heap        = NULL;
static lv_obj_t *s_sys_psram       = NULL;
static lv_obj_t *s_sys_rssi        = NULL;
static lv_obj_t *s_sys_uptime      = NULL;
static lv_obj_t *s_sys_fps         = NULL;
static lv_obj_t *s_sys_node        = NULL;

/* ---- Style helpers ---- */
static lv_style_t s_style_bg;
static lv_style_t s_style_label;
static lv_style_t s_style_label_big;
static bool s_styles_inited = false;

static void init_styles(void)
{
    if (s_styles_inited) return;
    s_styles_inited = true;

    lv_style_init(&s_style_bg);
    lv_style_set_bg_color(&s_style_bg, COLOR_BG);
    lv_style_set_bg_opa(&s_style_bg, LV_OPA_COVER);
    lv_style_set_border_width(&s_style_bg, 0);
    lv_style_set_pad_all(&s_style_bg, 4);

    lv_style_init(&s_style_label);
    lv_style_set_text_color(&s_style_label, COLOR_TEXT);
    lv_style_set_text_font(&s_style_label, &lv_font_montserrat_14);

    lv_style_init(&s_style_label_big);
    lv_style_set_text_color(&s_style_label_big, COLOR_CYAN);
    lv_style_set_text_font(&s_style_label_big, &lv_font_montserrat_14);
}

static lv_obj_t *make_label(lv_obj_t *parent, const char *text, const lv_style_t *style)
{
    lv_obj_t *lbl = lv_label_create(parent);
    lv_label_set_text(lbl, text);
    if (style) lv_obj_add_style(lbl, (lv_style_t *)style, 0);
    return lbl;
}

static lv_obj_t *make_view(lv_obj_t *parent)
{
    lv_obj_t *view = lv_obj_create(parent);
    lv_obj_set_size(view, DISP_H_RES, DISP_V_RES);
    lv_obj_set_pos(view, 0, 0);
    lv_obj_add_style(view, &s_style_bg, 0);
    lv_obj_set_style_border_width(view, 0, 0);
    lv_obj_set_style_pad_all(view, 4, 0);
    return view;
}

/* ---- View switching ---- */
static const char *view_names[] = {"Dashboard", "Vitals", "Presence", "System"};

static void show_view(uint8_t idx)
{
    if (idx >= NUM_VIEWS) return;
    s_current_view = idx;
    for (uint8_t i = 0; i < NUM_VIEWS; i++) {
        if (s_views[i]) {
            if (i != idx) {
                lv_obj_add_flag(s_views[i], LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_clear_flag(s_views[i], LV_OBJ_FLAG_HIDDEN);
            }
        }
    }
    if (s_view_indicator) {
        char buf[32];
        snprintf(buf, sizeof(buf), "[%d/%d] %s", idx + 1, NUM_VIEWS, view_names[idx]);
        lv_label_set_text(s_view_indicator, buf);
    }
}

/* ---- View 0: Dashboard ---- */
static lv_obj_t *s_dash_state     = NULL;
static lv_obj_t *s_dash_yield     = NULL;
static lv_obj_t *s_dash_rssi_val  = NULL;
static lv_obj_t *s_dash_motion_val = NULL;
static lv_obj_t *s_dash_pres_val  = NULL;
static lv_obj_t *s_dash_br_val    = NULL;
static lv_obj_t *s_dash_hr_val    = NULL;
static lv_obj_t *s_dash_br_conf   = NULL;
static lv_obj_t *s_dash_hr_conf   = NULL;

static void create_dashboard(lv_obj_t *view)
{
    make_label(view, "RuView Sensor", &s_style_label_big);

    /* Signal chart (left) */
    s_dash_chart = lv_chart_create(view);
    lv_obj_set_size(s_dash_chart, 185, 55);
    lv_obj_align(s_dash_chart, LV_ALIGN_TOP_LEFT, 2, 18);
    lv_chart_set_type(s_dash_chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(s_dash_chart, CHART_POINTS);
    lv_chart_set_range(s_dash_chart, LV_CHART_AXIS_PRIMARY_Y, 0, 100);
    lv_obj_set_style_bg_color(s_dash_chart, COLOR_BG, 0);
    lv_obj_set_style_border_color(s_dash_chart, COLOR_DIM, 0);
    lv_obj_set_style_line_width(s_dash_chart, 0, LV_PART_TICKS);
    s_csi_series = lv_chart_add_series(s_dash_chart, COLOR_CYAN, LV_CHART_AXIS_PRIMARY_Y);

    /* Right side: state + yield */
    lv_obj_t *rpanel = lv_obj_create(view);
    lv_obj_set_size(rpanel, 120, 55);
    lv_obj_align(rpanel, LV_ALIGN_TOP_RIGHT, -2, 18);
    lv_obj_set_style_bg_color(rpanel, lv_color_make(0x12, 0x12, 0x1A), 0);
    lv_obj_set_style_border_width(rpanel, 1, 0);
    lv_obj_set_style_border_color(rpanel, COLOR_DIM, 0);
    lv_obj_set_style_pad_all(rpanel, 4, 0);
    lv_obj_set_flex_flow(rpanel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(rpanel, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    s_dash_state = make_label(rpanel, "State: --", &s_style_label);
    s_dash_yield = make_label(rpanel, "CSI: -- pps", &s_style_label);

    /* Big numbers: Breathing + Heart Rate */
    lv_obj_t *vitals = lv_obj_create(view);
    lv_obj_set_size(vitals, 308, 60);
    lv_obj_align(vitals, LV_ALIGN_TOP_LEFT, 2, 78);
    lv_obj_set_style_bg_color(vitals, lv_color_make(0x10, 0x10, 0x18), 0);
    lv_obj_set_style_border_width(vitals, 1, 0);
    lv_obj_set_style_border_color(vitals, COLOR_CYAN, 0);
    lv_obj_set_style_radius(vitals, 6, 0);
    lv_obj_set_style_pad_all(vitals, 4, 0);

    /* Left: Breathing */
    lv_obj_t *br_col = lv_obj_create(vitals);
    lv_obj_set_size(br_col, 148, 50);
    lv_obj_set_pos(br_col, 2, 2);
    lv_obj_set_style_bg_opa(br_col, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(br_col, 0, 0);
    lv_obj_set_style_pad_all(br_col, 0, 0);

    lv_obj_t *br_title = make_label(br_col, "BREATH", &s_style_label);
    lv_obj_set_style_text_color(br_title, COLOR_TEXT_DIM, 0);
    s_dash_br_val = make_label(br_col, "--", &s_style_label_big);
    lv_obj_set_style_text_font(s_dash_br_val, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_dash_br_val, COLOR_CYAN, 0);
    s_dash_br_conf = make_label(br_col, "conf: --", &s_style_label);

    /* Right: Heart Rate */
    lv_obj_t *hr_col = lv_obj_create(vitals);
    lv_obj_set_size(hr_col, 148, 50);
    lv_obj_set_pos(hr_col, 156, 2);
    lv_obj_set_style_bg_opa(hr_col, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(hr_col, 0, 0);
    lv_obj_set_style_pad_all(hr_col, 0, 0);

    make_label(hr_col, "HEART", &s_style_label);
    lv_obj_set_style_text_color(lv_obj_get_child(hr_col, 0), COLOR_TEXT_DIM, 0);
    s_dash_hr_val = make_label(hr_col, "--", &s_style_label_big);
    lv_obj_set_style_text_font(s_dash_hr_val, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_dash_hr_val, COLOR_AMBER, 0);
    s_dash_hr_conf = make_label(hr_col, "conf: --", &s_style_label);

    /* Bottom row: RSSI + Motion + Presence */
    lv_obj_t *bottom = lv_obj_create(view);
    lv_obj_set_size(bottom, 308, 30);
    lv_obj_align(bottom, LV_ALIGN_TOP_LEFT, 2, 144);
    lv_obj_set_style_bg_color(bottom, lv_color_make(0x12, 0x12, 0x1A), 0);
    lv_obj_set_style_border_width(bottom, 1, 0);
    lv_obj_set_style_border_color(bottom, COLOR_DIM, 0);
    lv_obj_set_style_radius(bottom, 4, 0);
    lv_obj_set_style_pad_all(bottom, 4, 0);
    lv_obj_set_flex_flow(bottom, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bottom, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    s_dash_rssi_val = make_label(bottom, "RSSI: --", &s_style_label);
    s_dash_motion_val = make_label(bottom, "Mot: --", &s_style_label);
    s_dash_pres_val = make_label(bottom, "Pres: --", &s_style_label);
}

/* ---- View 1: Vitals ---- */
static void create_vitals(lv_obj_t *view)
{
    make_label(view, "Vital Signs", &s_style_label);

    s_vital_chart = lv_chart_create(view);
    lv_obj_set_size(s_vital_chart, 310, 140);
    lv_obj_align(s_vital_chart, LV_ALIGN_TOP_LEFT, 2, 18);
    lv_chart_set_type(s_vital_chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(s_vital_chart, CHART_POINTS);
    lv_chart_set_range(s_vital_chart, LV_CHART_AXIS_PRIMARY_Y, 0, 120);
    lv_obj_set_style_bg_color(s_vital_chart, COLOR_BG, 0);
    lv_obj_set_style_border_color(s_vital_chart, COLOR_DIM, 0);
    lv_obj_set_style_line_width(s_vital_chart, 0, LV_PART_TICKS);

    s_breath_series = lv_chart_add_series(s_vital_chart, COLOR_CYAN, LV_CHART_AXIS_PRIMARY_Y);
    s_hr_series = lv_chart_add_series(s_vital_chart, COLOR_AMBER, LV_CHART_AXIS_PRIMARY_Y);

    s_vital_bpm_br = make_label(view, "BR: -- BPM", &s_style_label);
    lv_obj_align(s_vital_bpm_br, LV_ALIGN_BOTTOM_LEFT, 4, -4);
    lv_obj_set_style_text_color(s_vital_bpm_br, COLOR_CYAN, 0);

    s_vital_bpm_hr = make_label(view, "HR: -- BPM", &s_style_label);
    lv_obj_align(s_vital_bpm_hr, LV_ALIGN_BOTTOM_RIGHT, -4, -4);
    lv_obj_set_style_text_color(s_vital_bpm_hr, COLOR_AMBER, 0);
}

/* ---- View 2: Presence Grid ---- */
static void create_presence(lv_obj_t *view)
{
    make_label(view, "Occupancy Map", &s_style_label);

    int cell_w = 38;
    int cell_h = 35;
    int x_off  = (320 - GRID_COLS * (cell_w + 4)) / 2;
    int y_off  = 20;

    for (int r = 0; r < GRID_ROWS; r++) {
        for (int c = 0; c < GRID_COLS; c++) {
            lv_obj_t *cell = lv_obj_create(view);
            lv_obj_set_size(cell, cell_w, cell_h);
            lv_obj_set_pos(cell, x_off + c * (cell_w + 4), y_off + r * (cell_h + 4));
            lv_obj_set_style_bg_color(cell, COLOR_DIM, 0);
            lv_obj_set_style_bg_opa(cell, LV_OPA_COVER, 0);
            lv_obj_set_style_border_color(cell, COLOR_DIM, 0);
            lv_obj_set_style_border_width(cell, 1, 0);
            lv_obj_set_style_radius(cell, 4, 0);
            s_grid_cells[r * GRID_COLS + c] = cell;
        }
    }

    s_presence_label = make_label(view, "Persons: 0", &s_style_label);
    lv_obj_align(s_presence_label, LV_ALIGN_BOTTOM_MID, 0, -4);
}

/* ---- View 3: System ---- */
static void create_system(lv_obj_t *view)
{
    make_label(view, "System Info", &s_style_label);

    lv_obj_t *panel = lv_obj_create(view);
    lv_obj_set_size(panel, 310, 200);
    lv_obj_align(panel, LV_ALIGN_TOP_LEFT, 2, 18);
    lv_obj_set_style_bg_color(panel, lv_color_make(0x12, 0x12, 0x1A), 0);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_border_color(panel, COLOR_DIM, 0);
    lv_obj_set_style_pad_all(panel, 6, 0);
    lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(panel, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    s_sys_node   = make_label(panel, "Node: --",        &s_style_label);
    s_sys_cpu    = make_label(panel, "CPU: --%",         &s_style_label);
    s_sys_heap   = make_label(panel, "Heap: -- KB",     &s_style_label);
    s_sys_psram  = make_label(panel, "PSRAM: -- KB",    &s_style_label);
    s_sys_rssi   = make_label(panel, "RSSI: --",        &s_style_label);
    s_sys_uptime = make_label(panel, "Up: --",          &s_style_label);
    s_sys_fps    = make_label(panel, "FPS: --",          &s_style_label);
}

/* ---- Public API ---- */

void display_ui_create(lv_obj_t *parent)
{
    init_styles();

    /* View indicator at top */
    s_view_indicator = lv_label_create(parent);
    lv_obj_set_style_text_color(s_view_indicator, COLOR_CYAN, 0);
    lv_obj_set_style_text_font(s_view_indicator, &lv_font_montserrat_14, 0);
    lv_obj_set_style_bg_color(s_view_indicator, lv_color_make(0x12, 0x12, 0x1A), 0);
    lv_obj_set_style_bg_opa(s_view_indicator, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(s_view_indicator, 2, 0);
    lv_obj_align(s_view_indicator, LV_ALIGN_TOP_MID, 0, 0);

    /* Create 4 views as plain objects */
    s_views[VIEW_DASHBOARD] = make_view(parent);
    s_views[VIEW_VITALS]    = make_view(parent);
    s_views[VIEW_PRESENCE]  = make_view(parent);
    s_views[VIEW_SYSTEM]    = make_view(parent);

    create_dashboard(s_views[VIEW_DASHBOARD]);
    create_vitals(s_views[VIEW_VITALS]);
    create_presence(s_views[VIEW_PRESENCE]);
    create_system(s_views[VIEW_SYSTEM]);

    show_view(VIEW_DASHBOARD);
    ESP_LOGI(TAG, "UI created: 4 views, button to switch");
}

void display_ui_next_view(void)
{
    uint8_t next = (s_current_view + 1) % NUM_VIEWS;
    show_view(next);
}

uint8_t display_ui_get_view(void)
{
    return s_current_view;
}

/* ---- FPS tracking ---- */
static uint32_t s_frame_count = 0;
static uint32_t s_last_fps_time = 0;
static uint32_t s_current_fps = 0;

/* ---- Button debounce ---- */
static bool s_btn_last = false;
static TickType_t s_btn_last_change = 0;
#define BTN_DEBOUNCE_MS  200

void display_ui_check_button(void)
{
    bool pressed = (gpio_get_level(0) == 0);  /* BOOT button: active low */
    TickType_t now = xTaskGetTickCount();
    if (pressed && !s_btn_last && (now - s_btn_last_change) > pdMS_TO_TICKS(BTN_DEBOUNCE_MS)) {
        display_ui_next_view();
        s_btn_last_change = now;
    }
    s_btn_last = pressed;
}

void display_ui_update(void)
{
    /* FPS counter */
    s_frame_count++;
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    if (now_ms - s_last_fps_time >= 1000) {
        s_current_fps = s_frame_count;
        s_frame_count = 0;
        s_last_fps_time = now_ms;
    }

    /* ---- Read all data sources into local snapshots ---- */
    rv_feature_state_t fs;
    bool has_fs = adaptive_controller_feature_state(&fs);

    edge_vitals_pkt_t vitals;
    bool has_vitals = edge_get_vitals(&vitals);

    adapt_observation_t obs;
    bool has_obs = adaptive_controller_observation(&obs);

    /* Merge: prefer feature_state values, fall back to vitals for breathing/HR
     * when feature_state is stale (all zeros) but vitals has real data. */
    float br_bpm  = 0.0f;
    float hr_bpm  = 0.0f;
    float br_conf = 0.0f;
    float hr_conf = 0.0f;
    float motion  = 0.0f;
    float pres    = 0.0f;
    int   rssi    = -127;

    if (has_fs) {
        br_bpm  = fs.respiration_bpm;
        hr_bpm  = fs.heartbeat_bpm;
        br_conf = fs.respiration_conf;
        hr_conf = fs.heartbeat_conf;
        motion  = fs.motion_score;
        pres    = fs.presence_score;
    }
    /* Override breathing/HR from vitals if feature_state has zeros
     * but vitals packet has real data (fixes warmup race). */
    if (has_vitals) {
        float v_br = (float)vitals.breathing_rate / 100.0f;
        float v_hr = (float)vitals.heartrate / 10000.0f;
        if (br_bpm <= 0.0f && v_br > 0.0f) br_bpm = v_br;
        if (hr_bpm <= 0.0f && v_hr > 0.0f) hr_bpm = v_hr;
        if (motion <= 0.0f && vitals.motion_energy > 0.0f) motion = vitals.motion_energy;
        if (pres <= 0.0f && vitals.presence_score > 0.0f) pres = vitals.presence_score;
    }
    if (has_obs) {
        rssi = obs.rssi_median_dbm;
    } else if (has_vitals) {
        rssi = vitals.rssi;
    }

    char buf[48];

    /* ---- Dashboard update ---- */
    if (s_current_view == VIEW_DASHBOARD) {
        if (s_dash_chart) {
            int val = (int)(motion * 100.0f);
            if (val > 100) val = 100;
            if (val < 0) val = 0;
            lv_chart_set_next_value(s_dash_chart, s_csi_series, val);
        }
        if (s_dash_state) {
            const char *st_name = "BOOT";
            if (has_fs) {
                switch (fs.mode) {
                    case 5: st_name = "IDLE"; break;
                    case 6: st_name = "ACTIVE"; break;
                    case 7: st_name = "ALERT"; break;
                    case 8: st_name = "DEGRADED"; break;
                    default: st_name = "INIT"; break;
                }
            }
            snprintf(buf, sizeof(buf), "State: %s", st_name);
            lv_label_set_text(s_dash_state, buf);
        }
        if (s_dash_yield) {
            if (has_obs)
                snprintf(buf, sizeof(buf), "CSI: %u pps", obs.pkt_yield_per_sec);
            else
                snprintf(buf, sizeof(buf), "CSI: -- pps");
            lv_label_set_text(s_dash_yield, buf);
        }
        if (s_dash_br_val) {
            if (br_bpm > 0.0f) snprintf(buf, sizeof(buf), "%.0f", (double)br_bpm);
            else snprintf(buf, sizeof(buf), "--");
            lv_label_set_text(s_dash_br_val, buf);
        }
        if (s_dash_br_conf) {
            snprintf(buf, sizeof(buf), "conf: %d%%", (int)(br_conf * 100.0f));
            lv_label_set_text(s_dash_br_conf, buf);
        }
        if (s_dash_hr_val) {
            if (hr_bpm > 0.0f) snprintf(buf, sizeof(buf), "%.0f", (double)hr_bpm);
            else snprintf(buf, sizeof(buf), "--");
            lv_label_set_text(s_dash_hr_val, buf);
        }
        if (s_dash_hr_conf) {
            snprintf(buf, sizeof(buf), "conf: %d%%", (int)(hr_conf * 100.0f));
            lv_label_set_text(s_dash_hr_conf, buf);
        }
        if (s_dash_rssi_val) {
            if (rssi > -127) snprintf(buf, sizeof(buf), "RSSI: %d", rssi);
            else snprintf(buf, sizeof(buf), "RSSI: --");
            lv_label_set_text(s_dash_rssi_val, buf);
        }
        if (s_dash_motion_val) {
            snprintf(buf, sizeof(buf), "Mot: %.2f", (double)motion);
            lv_label_set_text(s_dash_motion_val, buf);
        }
        if (s_dash_pres_val) {
            snprintf(buf, sizeof(buf), "Pres: %.2f", (double)pres);
            lv_label_set_text(s_dash_pres_val, buf);
        }
    }

    /* ---- Vitals chart update ---- */
    if (s_current_view == VIEW_VITALS && s_vital_chart) {
        int br = (int)br_bpm;
        int hr = (int)hr_bpm;
        if (br > 120) br = 120;
        if (br < 0) br = 0;
        if (hr > 120) hr = 120;
        if (hr < 0) hr = 0;
        lv_chart_set_next_value(s_vital_chart, s_breath_series, br);
        lv_chart_set_next_value(s_vital_chart, s_hr_series, hr);
        if (s_vital_bpm_br) {
            snprintf(buf, sizeof(buf), "Breathing: %d BPM", br);
            lv_label_set_text(s_vital_bpm_br, buf);
        }
        if (s_vital_bpm_hr) {
            snprintf(buf, sizeof(buf), "Heart Rate: %d BPM", hr);
            lv_label_set_text(s_vital_bpm_hr, buf);
        }
    }

    /* ---- Presence grid update ---- */
    if (s_current_view == VIEW_PRESENCE) {
        float energy = motion;
        if (energy > 1.0f) energy = 1.0f;
        if (energy < 0.0f) energy = 0.0f;
        uint8_t active_cells = (uint8_t)(energy * (GRID_COLS * GRID_ROWS));
        if (active_cells > GRID_COLS * GRID_ROWS) active_cells = GRID_COLS * GRID_ROWS;
        for (int i = 0; i < GRID_COLS * GRID_ROWS; i++) {
            if (i < active_cells) {
                if (energy > 0.7f) lv_obj_set_style_bg_color(s_grid_cells[i], COLOR_RED, 0);
                else if (energy > 0.3f) lv_obj_set_style_bg_color(s_grid_cells[i], COLOR_AMBER, 0);
                else lv_obj_set_style_bg_color(s_grid_cells[i], COLOR_GREEN, 0);
            } else {
                lv_obj_set_style_bg_color(s_grid_cells[i], COLOR_DIM, 0);
            }
        }
        if (s_presence_label) {
            snprintf(buf, sizeof(buf), "Presence: %s (score: %.2f)",
                     pres >= 0.5f ? "YES" : "NO", (double)pres);
            lv_label_set_text(s_presence_label, buf);
        }
    }

    /* ---- System info update ---- */
    if (s_current_view == VIEW_SYSTEM) {
        snprintf(buf, sizeof(buf), "Node: %u", (unsigned)csi_collector_get_node_id());
        lv_label_set_text(s_sys_node, buf);
        snprintf(buf, sizeof(buf), "Heap: %lu KB free",
                 (unsigned long)(esp_get_free_heap_size() / 1024));
        lv_label_set_text(s_sys_heap, buf);
#if CONFIG_SPIRAM
        snprintf(buf, sizeof(buf), "PSRAM: %lu KB free",
                 (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
#else
        snprintf(buf, sizeof(buf), "PSRAM: N/A");
#endif
        lv_label_set_text(s_sys_psram, buf);
        if (rssi > -127) {
            snprintf(buf, sizeof(buf), "WiFi RSSI: %d dBm", rssi);
            lv_label_set_text(s_sys_rssi, buf);
        }
        uint32_t uptime_s = (uint32_t)(esp_timer_get_time() / 1000000);
        uint32_t h = uptime_s / 3600;
        uint32_t m = (uptime_s % 3600) / 60;
        uint32_t s = uptime_s % 60;
        snprintf(buf, sizeof(buf), "Up: %luh %02lum %02lus",
                 (unsigned long)h, (unsigned long)m, (unsigned long)s);
        lv_label_set_text(s_sys_uptime, buf);
        snprintf(buf, sizeof(buf), "FPS: %lu", (unsigned long)s_current_fps);
        lv_label_set_text(s_sys_fps, buf);
    }
}

#endif /* CONFIG_DISPLAY_ENABLE */
