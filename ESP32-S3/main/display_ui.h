/**
 * @file display_ui.h
 * @brief ADR-045: LVGL 4-view button-switchable UI for CSI node stats.
 *
 * Views: Dashboard | Vitals | Presence | System
 * Button (GPIO 0 BOOT) cycles through views.
 */

#ifndef DISPLAY_UI_H
#define DISPLAY_UI_H

#include "lvgl.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Create all LVGL views on the given parent. */
void display_ui_create(lv_obj_t *parent);

/** Update the currently visible view with latest data. */
void display_ui_update(void);

/** Switch to the next view (called by button press). */
void display_ui_next_view(void);

/** Get the current view index (0-3). */
uint8_t display_ui_get_view(void);

/** Check BOOT button and switch view on press. Call from display task loop. */
void display_ui_check_button(void);

#ifdef __cplusplus
}
#endif

#endif /* DISPLAY_UI_H */
