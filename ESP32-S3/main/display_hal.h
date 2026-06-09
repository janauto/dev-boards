/**
 * @file display_hal.h
 * @brief ADR-045: ILI9341 SPI TFT LCD HAL (ATK-DNESP32S3).
 *
 * Hardware abstraction for ATK-DNESP32S3 with 2.4" ILI9341 TFT LCD (320x240).
 * XL9555 I/O expander controls LCD power/reset/backlight.
 * Probes hardware at boot; returns ESP_ERR_NOT_FOUND if absent.
 */

#ifndef DISPLAY_HAL_H
#define DISPLAY_HAL_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Probe and initialize the ILI9341 SPI TFT panel.
 *
 * Configures I2C bus (for XL9555), SPI bus, sends ILI9341 init sequence,
 * and draws a test pattern to confirm it works.
 * Returns ESP_ERR_NOT_FOUND if the panel does not respond.
 *
 * @return ESP_OK on success, ESP_ERR_NOT_FOUND if no display detected.
 */
esp_err_t display_hal_init_panel(void);

/**
 * Draw a rectangle of pixels to the TFT LCD.
 * Sends CASET + RASET + RAMWR via SPI.
 *
 * @param x_start  Left column (inclusive).
 * @param y_start  Top row (inclusive).
 * @param x_end    Right column (exclusive).
 * @param y_end    Bottom row (exclusive).
 * @param color_data  RGB565 pixel data, (x_end-x_start)*(y_end-y_start) pixels.
 */
void display_hal_draw(int x_start, int y_start, int x_end, int y_end,
                      const void *color_data);

/**
 * Probe and initialize touch controller (if present).
 *
 * @return ESP_OK on success, ESP_ERR_NOT_FOUND if no touch IC detected.
 */
esp_err_t display_hal_init_touch(void);

/**
 * Read touch point (non-blocking).
 *
 * @param[out] x  Touch X coordinate.
 * @param[out] y  Touch Y coordinate.
 * @return true if touch is active, false if released.
 */
bool display_hal_touch_read(uint16_t *x, uint16_t *y);

/**
 * Set display backlight on/off via XL9555 I/O expander.
 *
 * @param percent  Brightness 0-100 (>0 = on, 0 = off).
 */
void display_hal_set_brightness(uint8_t percent);

/**
 * Run one cycle of the display test pattern.
 * Call repeatedly; each call advances to the next config.
 * Tests MADCTL + byte-swap combinations.
 */
void display_hal_test_pattern(void);

#ifdef __cplusplus
}
#endif

#endif /* DISPLAY_HAL_H */
