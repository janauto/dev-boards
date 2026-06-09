/**
 * @file display_hal.c
 * @brief ATK-DNESP32S3 + ILI9341 2.4" TFT LCD (320x240, SPI) HAL.
 *
 * Hardware: ALIENTEK ATK-DNESP32S3 with 2.4" TFT LCD (ILI9341, 320x240).
 *   SPI:  MOSI=11, CLK=12, CS=21, DC=40
 *   I2C:  SDA=41, SCL=42 (XL9555 I/O expander at 0x20)
 *   XL9555 pins: LCD_PWR=0x0800, LCD_RST=0x0400, LCD_BL=0x0100
 */

#include "display_hal.h"
#include "sdkconfig.h"

#if CONFIG_DISPLAY_ENABLE

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "driver/i2c.h"
#include "esp_heap_caps.h"

static const char *TAG = "disp_hal";

/* ---- Pin Definitions (ATK-DNESP32S3) ---- */
#define LCD_CS_PIN          21
#define LCD_DC_PIN          40
#define SPI_MOSI_PIN        11
#define SPI_CLK_PIN         12

/* ---- I2C (XL9555 I/O expander) ---- */
#define I2C_SDA             41
#define I2C_SCL             42
#define I2C_MASTER_NUM      I2C_NUM_0
#define I2C_MASTER_FREQ_HZ  400000

/* ---- XL9555 I/O expander ---- */
#define XL9555_ADDR                 0x20
#define XL9555_OUTPUT_PORT0_REG     2
#define XL9555_OUTPUT_PORT1_REG     3
#define XL9555_CONFIG_PORT0_REG     6
#define XL9555_CONFIG_PORT1_REG     7

#define LCD_BL_IO           0x0100  /* bit 8 */
#define SLCD_RST_IO         0x0400  /* bit 10 */
#define SLCD_PWR_IO         0x0800  /* bit 11 */

/* ---- Display dimensions ---- */
#define DISP_H_RES          320
#define DISP_V_RES          240

/* ---- State ---- */
static spi_device_handle_t s_spi_handle = NULL;
static bool s_i2c_initialized = false;
static bool s_xl9555_ok = false;
static uint16_t s_xl9555_output = 0;

/* ---- I2C helpers ---- */

static esp_err_t i2c_write_reg(uint8_t dev_addr, uint8_t reg, const uint8_t *data, size_t len)
{
    i2c_cmd_handle_t cmd = i2c_cmd_link_create();
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (dev_addr << 1) | I2C_MASTER_WRITE, true);
    i2c_master_write_byte(cmd, reg, true);
    if (data && len > 0) {
        i2c_master_write(cmd, data, len, true);
    }
    i2c_master_stop(cmd);
    esp_err_t ret = i2c_master_cmd_begin(I2C_MASTER_NUM, cmd, pdMS_TO_TICKS(100));
    i2c_cmd_link_delete(cmd);
    return ret;
}

static esp_err_t i2c_read_reg(uint8_t dev_addr, uint8_t reg, uint8_t *data, size_t len)
{
    i2c_cmd_handle_t cmd = i2c_cmd_link_create();
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (dev_addr << 1) | I2C_MASTER_WRITE, true);
    i2c_master_write_byte(cmd, reg, true);
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (dev_addr << 1) | I2C_MASTER_READ, true);
    i2c_master_read(cmd, data, len, I2C_MASTER_LAST_NACK);
    i2c_master_stop(cmd);
    esp_err_t ret = i2c_master_cmd_begin(I2C_MASTER_NUM, cmd, pdMS_TO_TICKS(100));
    i2c_cmd_link_delete(cmd);
    return ret;
}

static esp_err_t init_i2c_bus(void)
{
    if (s_i2c_initialized) return ESP_OK;

    i2c_config_t i2c_cfg = {
        .mode             = I2C_MODE_MASTER,
        .sda_io_num       = I2C_SDA,
        .scl_io_num       = I2C_SCL,
        .sda_pullup_en    = GPIO_PULLUP_ENABLE,
        .scl_pullup_en    = GPIO_PULLUP_ENABLE,
        .master.clk_speed = I2C_MASTER_FREQ_HZ,
    };

    esp_err_t ret = i2c_param_config(I2C_MASTER_NUM, &i2c_cfg);
    if (ret != ESP_OK) return ret;

    ret = i2c_driver_install(I2C_MASTER_NUM, I2C_MODE_MASTER, 0, 0, 0);
    if (ret != ESP_OK) return ret;

    s_i2c_initialized = true;
    ESP_LOGI(TAG, "I2C bus init OK (SDA=%d, SCL=%d)", I2C_SDA, I2C_SCL);
    return ESP_OK;
}

/* ---- XL9555 I/O expander ---- */

static esp_err_t xl9555_write_pin(uint16_t pin_mask, int value)
{
    if (value) {
        s_xl9555_output |= pin_mask;
    } else {
        s_xl9555_output &= ~pin_mask;
    }

    /* Write both port bytes */
    uint8_t data[2] = { s_xl9555_output & 0xFF, (s_xl9555_output >> 8) & 0xFF };
    esp_err_t ret = i2c_write_reg(XL9555_ADDR, XL9555_OUTPUT_PORT0_REG, data, 2);
    return ret;
}

static esp_err_t xl9555_init(void)
{
    /* Scan I2C bus */
    ESP_LOGI(TAG, "Scanning I2C bus for XL9555...");
    int found = 0;
    for (uint8_t addr = 0x08; addr < 0x78; addr++) {
        i2c_cmd_handle_t cmd = i2c_cmd_link_create();
        i2c_master_start(cmd);
        i2c_master_write_byte(cmd, (addr << 1) | I2C_MASTER_WRITE, true);
        i2c_master_stop(cmd);
        esp_err_t ret = i2c_master_cmd_begin(I2C_MASTER_NUM, cmd, pdMS_TO_TICKS(50));
        i2c_cmd_link_delete(cmd);
        if (ret == ESP_OK) {
            ESP_LOGI(TAG, "  I2C device at 0x%02X", addr);
            found++;
        }
    }

    /* Try to read current output register */
    uint8_t data[2] = {0};
    esp_err_t ret = i2c_read_reg(XL9555_ADDR, XL9555_OUTPUT_PORT0_REG, data, 2);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "XL9555 not found at 0x%02X: %s", XL9555_ADDR, esp_err_to_name(ret));
        return ret;
    }
    s_xl9555_output = data[0] | (data[1] << 8);
    ESP_LOGI(TAG, "XL9555 found, output=0x%04X", s_xl9555_output);

    /* Configure LCD power/reset/backlight pins as outputs (bits 8,10,11 = port1 bits 0,2,3) */
    uint8_t cfg[2];
    ret = i2c_read_reg(XL9555_ADDR, XL9555_CONFIG_PORT0_REG, cfg, 2);
    if (ret == ESP_OK) {
        cfg[1] &= ~((1 << 0) | (1 << 2) | (1 << 3));  /* Clear bits for LCD_BL, RST, PWR */
        i2c_write_reg(XL9555_ADDR, XL9555_CONFIG_PORT0_REG, cfg, 2);
    }

    s_xl9555_ok = true;
    ESP_LOGI(TAG, "XL9555 init OK");
    return ESP_OK;
}

/* ---- LCD power/reset sequence via XL9555 ---- */

static void lcd_power_reset(void)
{
    if (!s_xl9555_ok) {
        ESP_LOGW(TAG, "XL9555 not available — skipping power/reset");
        return;
    }

    /* Power off + reset */
    xl9555_write_pin(SLCD_PWR_IO, 0);
    xl9555_write_pin(SLCD_RST_IO, 0);
    xl9555_write_pin(LCD_BL_IO, 0);
    vTaskDelay(pdMS_TO_TICKS(50));

    /* Power on */
    xl9555_write_pin(SLCD_PWR_IO, 1);
    vTaskDelay(pdMS_TO_TICKS(50));

    /* Release reset */
    xl9555_write_pin(SLCD_RST_IO, 1);
    vTaskDelay(pdMS_TO_TICKS(50));

    /* Backlight on */
    xl9555_write_pin(LCD_BL_IO, 1);

    ESP_LOGI(TAG, "LCD power/reset via XL9555: PWR=ON, RST=RELEASE, BL=ON");
}

/* ---- SPI LCD write helpers ---- */

static void lcd_write_cmd(uint8_t cmd)
{
    gpio_set_level(LCD_DC_PIN, 0);  /* DC low = command */
    spi_transaction_t t = {
        .length = 8,
        .tx_buffer = &cmd,
    };
    spi_device_polling_transmit(s_spi_handle, &t);
}

static void lcd_write_data(const uint8_t *data, int len)
{
    if (len == 0) return;
    gpio_set_level(LCD_DC_PIN, 1);  /* DC high = data */
    spi_transaction_t t = {
        .length = len * 8,
        .tx_buffer = data,
    };
    spi_device_polling_transmit(s_spi_handle, &t);
}

static void lcd_write_data_byte(uint8_t data)
{
    lcd_write_data(&data, 1);
}

/* ---- ILI9341 init sequence ---- */

typedef struct {
    uint8_t cmd;
    uint8_t data[16];
    uint8_t data_len;
    uint8_t delay_ms;
} ili_init_cmd_t;

static const ili_init_cmd_t ili_init_cmds[] = {
    {0xCF, {0x00, 0xC1, 0x30}, 3, 0},
    {0xED, {0x64, 0x03, 0x12, 0x81}, 4, 0},
    {0xE8, {0x85, 0x00, 0x78}, 3, 0},
    {0xCB, {0x39, 0x2C, 0x00, 0x34, 0x02}, 5, 0},
    {0xF7, {0x20}, 1, 0},
    {0xEA, {0x00, 0x00}, 2, 0},
    {0xC0, {0x10}, 1, 0},          /* Power control 1 */
    {0xC1, {0x00}, 1, 0},          /* Power control 2 */
    {0xC5, {0x30, 0x30}, 2, 0},    /* VCOM control 1 */
    {0xC7, {0xB7}, 1, 0},          /* VCOM control 2 */
    {0x36, {0x28}, 1, 0},          /* Memory access control (landscape) */
    {0x3A, {0x55}, 1, 0},          /* Pixel format: 16bit RGB565 */
    {0xB1, {0x00, 0x1A}, 2, 0},    /* Frame rate control */
    {0xB6, {0x08, 0x82, 0x27}, 3, 0}, /* Display function control */
    {0xF2, {0x00}, 1, 0},          /* 3Gamma function disable */
    {0x26, {0x01}, 1, 0},          /* Gamma curve selected */
    {0xE0, {0x0F, 0x2A, 0x28, 0x08, 0x0E, 0x08, 0x54, 0xA9,
            0x43, 0x0A, 0x0F, 0x00, 0x00, 0x00, 0x00}, 15, 0},  /* Positive gamma */
    {0xE1, {0x00, 0x15, 0x17, 0x07, 0x11, 0x06, 0x2B, 0x56,
            0x3C, 0x05, 0x10, 0x0F, 0x3F, 0x3F, 0x0F}, 15, 0},  /* Negative gamma */
    {0x11, {0}, 0, 120},           /* Sleep out */
    {0x29, {0}, 0, 0},             /* Display on */
    {0x00, {0}, 0xFF, 0},          /* End sentinel */
};

static esp_err_t send_ili_init_sequence(void)
{
    for (int i = 0; ili_init_cmds[i].data_len != 0xFF; i++) {
        const ili_init_cmd_t *cmd = &ili_init_cmds[i];
        lcd_write_cmd(cmd->cmd);
        if (cmd->data_len > 0) {
            lcd_write_data(cmd->data, cmd->data_len);
        }
        if (cmd->delay_ms > 0) {
            vTaskDelay(pdMS_TO_TICKS(cmd->delay_ms));
        }
    }
    return ESP_OK;
}

/* ---- Set drawing window ---- */

static void lcd_set_window(int x_start, int y_start, int x_end, int y_end)
{
    uint8_t caset[4] = {
        (x_start >> 8) & 0xFF, x_start & 0xFF,
        ((x_end - 1) >> 8) & 0xFF, (x_end - 1) & 0xFF,
    };
    lcd_write_cmd(0x2A);
    lcd_write_data(caset, 4);

    uint8_t raset[4] = {
        (y_start >> 8) & 0xFF, y_start & 0xFF,
        ((y_end - 1) >> 8) & 0xFF, (y_end - 1) & 0xFF,
    };
    lcd_write_cmd(0x2B);
    lcd_write_data(raset, 4);

    lcd_write_cmd(0x2C);  /* Memory write */
}

/* ---- Public API ---- */

esp_err_t display_hal_init_panel(void)
{
    ESP_LOGI(TAG, "Initializing ATK-DNESP32S3 TFT LCD (ILI9341 320x240)...");

    /* Step 1: Init I2C bus */
    esp_err_t ret = init_i2c_bus();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "I2C bus init failed");
        return ESP_ERR_NOT_FOUND;
    }

    /* Step 2: Init XL9555 I/O expander */
    ret = xl9555_init();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "XL9555 not found — display power control unavailable");
        /* Continue without XL9555 — display may be powered directly */
    }

    /* Step 3: LCD power/reset sequence */
    lcd_power_reset();

    /* Step 4: Configure DC pin as GPIO output */
    gpio_config_t dc_cfg = {
        .pin_bit_mask = (1ULL << LCD_DC_PIN),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&dc_cfg);
    gpio_set_level(LCD_DC_PIN, 0);

    /* Step 5: Initialize SPI bus */
    spi_bus_config_t bus_cfg = {
        .miso_io_num = -1,
        .mosi_io_num = SPI_MOSI_PIN,
        .sclk_io_num = SPI_CLK_PIN,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = DISP_H_RES * DISP_V_RES * 2,
    };

    ret = spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "SPI bus init failed: %s", esp_err_to_name(ret));
        return ESP_ERR_NOT_FOUND;
    }

    /* Step 6: Add device to SPI bus */
    spi_device_interface_config_t dev_cfg = {
        .clock_speed_hz = 40 * 1000 * 1000,  /* 40 MHz */
        .mode = 0,
        .spics_io_num = LCD_CS_PIN,
        .queue_size = 10,
    };

    ret = spi_bus_add_device(SPI2_HOST, &dev_cfg, &s_spi_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "SPI device add failed: %s", esp_err_to_name(ret));
        spi_bus_free(SPI2_HOST);
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "SPI device added (40MHz, CS=%d, DC=%d)", LCD_CS_PIN, LCD_DC_PIN);

    /* Step 7: Send ILI9341 init sequence */
    ret = send_ili_init_sequence();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "ILI9341 init sequence failed");
        return ESP_ERR_NOT_FOUND;
    }

    /* Step 8: Draw test pattern — cyan bar at top */
    ESP_LOGI(TAG, "Drawing test pattern...");
    uint16_t *line_buf = heap_caps_malloc(DISP_H_RES * 2, MALLOC_CAP_DMA);
    if (line_buf) {
        lcd_set_window(0, 0, DISP_H_RES, DISP_V_RES);
        gpio_set_level(LCD_DC_PIN, 1);  /* Data mode */
        for (int y = 0; y < DISP_V_RES; y++) {
            uint16_t color = (y < 30) ? 0x07FF : 0x0841;  /* Cyan bar, then dark */
            for (int x = 0; x < DISP_H_RES; x++) {
                line_buf[x] = color;
            }
            spi_transaction_t t = {
                .length = DISP_H_RES * 2 * 8,
                .tx_buffer = line_buf,
            };
            spi_device_polling_transmit(s_spi_handle, &t);
        }
        free(line_buf);
        ESP_LOGI(TAG, "Test pattern drawn");
    }

    ESP_LOGI(TAG, "ILI9341 panel init OK (%dx%d)", DISP_H_RES, DISP_V_RES);
    return ESP_OK;
}

/* ---- 5x7 digit font for test pattern ---- */
static const uint8_t font_5x7[][7] = {
    /* 0 */ {0x7C,0xC6,0xCE,0xD6,0xE6,0xC6,0x7C},
    /* 1 */ {0x30,0x70,0x30,0x30,0x30,0x30,0xFC},
    /* 2 */ {0x78,0xCC,0x0C,0x38,0x60,0xCC,0xFC},
    /* 3 */ {0x78,0xCC,0x0C,0x38,0x0C,0xCC,0x78},
    /* 4 */ {0x1C,0x3C,0x6C,0xCC,0xFE,0x0C,0x0C},
    /* 5 */ {0xFC,0xC0,0xF8,0x0C,0x0C,0xCC,0x78},
    /* 6 */ {0x38,0x60,0xC0,0xF8,0xCC,0xCC,0x78},
    /* 7 */ {0xFC,0xCC,0x0C,0x18,0x30,0x30,0x30},
    /* 8 */ {0x78,0xCC,0xCC,0x78,0xCC,0xCC,0x78},
    /* 9 */ {0x78,0xCC,0xCC,0x7C,0x0C,0x18,0x70},
};

/* Draw a single scaled pixel */
static void draw_pixel(uint16_t *buf, int buf_w, int px, int py, int scale, uint16_t color)
{
    for (int sy = 0; sy < scale; sy++) {
        for (int sx = 0; sx < scale; sx++) {
            int x = px + sx;
            int y = py + sy;
            if (x >= 0 && x < buf_w && y >= 0) {
                buf[y * buf_w + x] = color;
            }
        }
    }
}

/* Draw a digit at (ox, oy) with given scale */
static void draw_digit(uint16_t *buf, int buf_w, int ox, int oy, int digit, int scale, uint16_t color)
{
    if (digit < 0 || digit > 9) return;
    const uint8_t *glyph = font_5x7[digit];
    for (int row = 0; row < 7; row++) {
        uint8_t bits = glyph[row];
        for (int col = 0; col < 8; col++) {
            if (bits & (0x80 >> col)) {
                draw_pixel(buf, buf_w, ox + col * scale, oy + row * scale, scale, color);
            }
        }
    }
}

/* Draw a multi-digit number centered at (cx, cy) */
static void draw_number(uint16_t *buf, int buf_w, int cx, int cy, int num, int scale, uint16_t color)
{
    char digits[8];
    int len = 0;
    int tmp = num;
    if (tmp == 0) { digits[len++] = '0'; }
    else {
        while (tmp > 0 && len < 7) { digits[len++] = '0' + (tmp % 10); tmp /= 10; }
    }
    /* Reverse */
    for (int i = 0; i < len / 2; i++) { char t = digits[i]; digits[i] = digits[len-1-i]; digits[len-1-i] = t; }

    int char_w = 8 * scale;
    int total_w = len * char_w;
    int start_x = cx - total_w / 2;
    int start_y = cy - (7 * scale) / 2;
    for (int i = 0; i < len; i++) {
        draw_digit(buf, buf_w, start_x + i * char_w, start_y, digits[i] - '0', scale, color);
    }
}

/*
 * Test pattern: 8 configurations cycling every 3 seconds.
 *
 * Each config tests a different MADCTL + byte-swap combination.
 * Screen shows: color bar at top, large test number in center, config info at bottom.
 *
 * Test 1: MADCTL=0x48, NO swap
 * Test 2: MADCTL=0x28, NO swap    ← CORRECT
 * Test 3: MADCTL=0xE8, NO swap
 * Test 4: MADCTL=0x08, NO swap
 * Test 5: MADCTL=0x48, WITH swap
 * Test 6: MADCTL=0x28, WITH swap
 * Test 7: MADCTL=0xE8, WITH swap
 * Test 8: MADCTL=0x08, WITH swap
 */
void display_hal_test_pattern(void)
{
    static int test_idx = 0;
    static bool first_run = true;

    if (!s_spi_handle) return;

    /* MADCTL values to test: 0x48, 0x28, 0xE8, 0x08 */
    static const uint8_t madctl_vals[] = {0x48, 0x28, 0xE8, 0x08};
    bool do_swap = (test_idx >= 4);
    uint8_t madctl = madctl_vals[test_idx % 4];

    ESP_LOGI(TAG, "TEST #%d: MADCTL=0x%02X swap=%s", test_idx + 1, madctl, do_swap ? "YES" : "NO");

    /* Set MADCTL */
    lcd_write_cmd(0x36);
    lcd_write_data_byte(madctl);
    vTaskDelay(pdMS_TO_TICKS(50));

    /* Colors */
    uint16_t bg_color   = 0x0000;  /* Black background */
    uint16_t bar_color  = 0x07FF;  /* Cyan bar */
    uint16_t text_color = 0xFFFF;  /* White text */
    uint16_t info_color = 0x07E0;  /* Green info text */

    if (do_swap) {
        /* Byte-swap the colors */
        bg_color   = ((bg_color >> 8) & 0xFF) | ((bg_color & 0xFF) << 8);
        bar_color  = ((bar_color >> 8) & 0xFF) | ((bar_color & 0xFF) << 8);
        text_color = ((text_color >> 8) & 0xFF) | ((text_color & 0xFF) << 8);
        info_color = ((info_color >> 8) & 0xFF) | ((info_color & 0xFF) << 8);
    }

    /* Allocate line buffer */
    uint16_t *line_buf = heap_caps_malloc(DISP_H_RES * 2, MALLOC_CAP_DMA);
    if (!line_buf) return;

    /* Build full screen in a temp buffer for the number area, then send line by line */
    /* We'll draw the number directly into line_buf per scanline */

    lcd_set_window(0, 0, DISP_H_RES, DISP_V_RES);
    gpio_set_level(LCD_DC_PIN, 1);

    int number = test_idx + 1;
    int scale = 8;  /* Each font pixel = 8x8 screen pixels → 64x56 pixel digits */
    int num_w = 8 * scale;  /* digit width in pixels */
    int num_h = 7 * scale;  /* digit height in pixels */
    int num_chars = (number >= 10) ? 2 : 1;
    int total_num_w = num_chars * num_w;
    int num_ox = (DISP_H_RES - total_num_w) / 2;
    int num_oy = (DISP_V_RES - num_h) / 2;

    for (int y = 0; y < DISP_V_RES; y++) {
        for (int x = 0; x < DISP_H_RES; x++) {
            uint16_t color = bg_color;

            /* Top bar: 20 pixels cyan */
            if (y < 20) {
                color = bar_color;
            }
            /* Bottom info bar */
            else if (y >= DISP_V_RES - 20) {
                color = bar_color;
            }
            /* Number area */
            else if (x >= num_ox && x < num_ox + total_num_w &&
                     y >= num_oy && y < num_oy + num_h) {
                /* Check if this pixel is "on" in the font glyph */
                int local_x = x - num_ox;
                int local_y = y - num_oy;
                int char_idx = local_x / num_w;
                int glyph_x = (local_x % num_w) / scale;
                int glyph_y = local_y / scale;
                if (char_idx < num_chars && glyph_x < 8 && glyph_y < 7) {
                    int digit;
                    if (num_chars == 1) digit = number;
                    else digit = (char_idx == 0) ? (number / 10) : (number % 10);
                    const uint8_t *glyph = font_5x7[digit];
                    if (glyph[glyph_y] & (0x80 >> glyph_x)) {
                        color = text_color;
                    }
                }
            }
            /* Crosshair guide lines */
            else if (x == DISP_H_RES / 2 || y == DISP_V_RES / 2) {
                color = 0x4208;  /* Dim gray */
                if (do_swap) color = ((color >> 8) & 0xFF) | ((color & 0xFF) << 8);
            }

            line_buf[x] = color;
        }
        spi_transaction_t t = {
            .length = DISP_H_RES * 2 * 8,
            .tx_buffer = line_buf,
        };
        spi_device_polling_transmit(s_spi_handle, &t);
    }
    free(line_buf);

    /* Advance to next test */
    test_idx = (test_idx + 1) % 8;
}

void display_hal_draw(int x_start, int y_start, int x_end, int y_end,
                      const void *color_data)
{
    if (!s_spi_handle) return;

    if (x_end > DISP_H_RES) x_end = DISP_H_RES;
    if (y_end > DISP_V_RES) y_end = DISP_V_RES;
    if (x_start >= x_end || y_start >= y_end) return;

    lcd_set_window(x_start, y_start, x_end, y_end);

    gpio_set_level(LCD_DC_PIN, 1);  /* Data mode */
    size_t len = (x_end - x_start) * (y_end - y_start) * 2;
    spi_transaction_t t = {
        .length = len * 8,
        .tx_buffer = color_data,
    };
    spi_device_polling_transmit(s_spi_handle, &t);
}

esp_err_t display_hal_init_touch(void)
{
    /* No touch controller on the ALIENTEK 2.4" TFT LCD module */
    ESP_LOGI(TAG, "No touch controller (ALIENTEK TFT LCD)");
    return ESP_ERR_NOT_FOUND;
}

bool display_hal_touch_read(uint16_t *x, uint16_t *y)
{
    return false;
}

void display_hal_set_brightness(uint8_t percent)
{
    /* XL9555 controls backlight as on/off (no PWM via expander) */
    if (s_xl9555_ok) {
        xl9555_write_pin(LCD_BL_IO, percent > 0 ? 1 : 0);
    }
}

#endif /* CONFIG_DISPLAY_ENABLE */
