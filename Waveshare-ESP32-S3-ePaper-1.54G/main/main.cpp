#include <stdio.h>
#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <driver/spi_master.h>
#include <driver/gpio.h>
#include <esp_log.h>
#include "image_data.h"

#define TAG "epd"

// Pin definitions (Waveshare ESP32-S3-ePaper-1.54G)
#define EPD_SPI_NUM     SPI2_HOST
#define EPD_DC_PIN      GPIO_NUM_10
#define EPD_CS_PIN      GPIO_NUM_11
#define EPD_SCK_PIN     GPIO_NUM_12
#define EPD_MOSI_PIN    GPIO_NUM_13
#define EPD_RST_PIN     GPIO_NUM_9
#define EPD_BUSY_PIN    GPIO_NUM_8
#define EPD_PWR_PIN     GPIO_NUM_6
#define Audio_PWR_PIN   GPIO_NUM_42
#define VBAT_PWR_PIN    GPIO_NUM_17
#define LED_PIN         GPIO_NUM_3
#define BOOT_BTN_PIN    GPIO_NUM_0

#define EPD_WIDTH  200
#define EPD_HEIGHT 200

static spi_device_handle_t spi;

#define rst_1 gpio_set_level(EPD_RST_PIN, 1)
#define rst_0 gpio_set_level(EPD_RST_PIN, 0)
#define cs_1  gpio_set_level(EPD_CS_PIN, 1)
#define cs_0  gpio_set_level(EPD_CS_PIN, 0)
#define dc_1  gpio_set_level(EPD_DC_PIN, 1)
#define dc_0  gpio_set_level(EPD_DC_PIN, 0)
#define ReadBusy gpio_get_level(EPD_BUSY_PIN)

static void epaper_readbusyh(void) {
    ESP_LOGI(TAG, "  BUSY: waiting...");
    vTaskDelay(pdMS_TO_TICKS(100));
    int cnt = 0;
    while (1) {
        if (ReadBusy) {
            ESP_LOGI(TAG, "  BUSY: ready after %d ms", cnt * 100);
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
        cnt++;
        if (cnt % 50 == 0) ESP_LOGW(TAG, "  BUSY: waiting %d ms", cnt * 100);
        if (cnt > 300) {
            ESP_LOGE(TAG, "  BUSY: TIMEOUT!");
            return;
        }
    }
}

static void spi_send_byte(uint8_t cmd) {
    spi_transaction_t t;
    memset(&t, 0, sizeof(t));
    t.length = 8;
    t.tx_buffer = &cmd;
    spi_device_polling_transmit(spi, &t);
}

static void epaper_SendCommand(uint8_t Reg) {
    dc_0; cs_0; spi_send_byte(Reg); cs_1;
}

static void epaper_SendData(uint8_t Data) {
    dc_1; cs_0; spi_send_byte(Data); cs_1;
}

static void epaper_SendBuffer(const uint8_t *Data, int len) {
    dc_1; cs_0;
    spi_transaction_t t;
    memset(&t, 0, sizeof(t));
    int chunks = len / 5000;
    int remainder = len % 5000;
    const uint8_t *ptr = Data;
    while (chunks--) {
        t.length = 8 * 5000;
        t.tx_buffer = ptr;
        spi_device_polling_transmit(spi, &t);
        ptr += 5000;
    }
    if (remainder > 0) {
        t.length = 8 * remainder;
        t.tx_buffer = ptr;
        spi_device_polling_transmit(spi, &t);
    }
    cs_1;
}

static void epaper_reset(void) {
    rst_1; vTaskDelay(pdMS_TO_TICKS(200));
    rst_0; vTaskDelay(pdMS_TO_TICKS(20));
    rst_1; vTaskDelay(pdMS_TO_TICKS(200));
}

static void epaper_TurnOnDisplay(void) {
    epaper_SendCommand(0x12);
    epaper_SendData(0x00);
    epaper_readbusyh();
}

void epaper_port_init(void) {
    ESP_LOGI(TAG, "=== EPD 1.54G Init ===");

    gpio_config_t gpio_conf = {};
    gpio_conf.intr_type = GPIO_INTR_DISABLE;
    gpio_conf.mode = GPIO_MODE_OUTPUT;
    gpio_conf.pin_bit_mask = (1ULL<<EPD_RST_PIN)|(1ULL<<EPD_DC_PIN)|(1ULL<<EPD_CS_PIN);
    gpio_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
    gpio_conf.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&gpio_conf);

    gpio_conf.mode = GPIO_MODE_INPUT;
    gpio_conf.pin_bit_mask = (1ULL<<EPD_BUSY_PIN);
    gpio_config(&gpio_conf);

    rst_1;
    epaper_reset();

    epaper_SendCommand(0x4D); epaper_SendData(0x78);

    epaper_SendCommand(0x00);  // PSR
    epaper_SendData(0x0F); epaper_SendData(0x29);

    epaper_SendCommand(0x06);  // BTST_P
    epaper_SendData(0x0D); epaper_SendData(0x12); epaper_SendData(0x30);
    epaper_SendData(0x20); epaper_SendData(0x19); epaper_SendData(0x2A);
    epaper_SendData(0x22);

    epaper_SendCommand(0x50); epaper_SendData(0x37);  // CDI

    epaper_SendCommand(0x61);  // Resolution
    epaper_SendData(EPD_WIDTH / 256); epaper_SendData(EPD_WIDTH % 256);
    epaper_SendData(EPD_HEIGHT / 256); epaper_SendData(EPD_HEIGHT % 256);

    epaper_SendCommand(0xE9); epaper_SendData(0x01);
    epaper_SendCommand(0x30); epaper_SendData(0x08);

    epaper_SendCommand(0x04);  // Power On
    epaper_readbusyh();

    ESP_LOGI(TAG, "=== Init DONE ===");
}

void epaper_display(const uint8_t *image) {
    epaper_SendCommand(0x10);
    epaper_SendBuffer(image, IMG_SIZE);
    epaper_TurnOnDisplay();
}

void epaper_clear(uint8_t color) {
    uint16_t Width = (EPD_WIDTH % 4 == 0) ? (EPD_WIDTH / 4) : (EPD_WIDTH / 4 + 1);
    epaper_SendCommand(0x10);
    for (int j = 0; j < EPD_HEIGHT; j++) {
        for (int i = 0; i < Width; i++) {
            epaper_SendData((color << 6) | (color << 4) | (color << 2) | color);
        }
    }
    epaper_TurnOnDisplay();
}

void epaper_sleep(void) {
    epaper_SendCommand(0x02); epaper_SendData(0x00);
    epaper_readbusyh();
    epaper_SendCommand(0x07); epaper_SendData(0xA5);
}

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "  EPD 1.54G - Lei Jun Slideshow");
    ESP_LOGI(TAG, "  Press BOOT button to switch image");
    ESP_LOGI(TAG, "========================================");

    // Power on
    gpio_config_t gc = {};
    gc.intr_type = GPIO_INTR_DISABLE;
    gc.mode = GPIO_MODE_OUTPUT;
    gc.pin_bit_mask = (1ULL<<EPD_PWR_PIN)|(1ULL<<Audio_PWR_PIN)|(1ULL<<VBAT_PWR_PIN);
    gc.pull_down_en = GPIO_PULLDOWN_DISABLE;
    gc.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&gc);
    gpio_set_level(EPD_PWR_PIN, 0);
    gpio_set_level(Audio_PWR_PIN, 0);
    gpio_set_level(VBAT_PWR_PIN, 1);
    vTaskDelay(pdMS_TO_TICKS(200));

    // BOOT button as input (active LOW, internal pull-up)
    gc.mode = GPIO_MODE_INPUT;
    gc.pin_bit_mask = (1ULL<<BOOT_BTN_PIN);
    gc.pull_up_en = GPIO_PULLUP_ENABLE;
    gc.pull_down_en = GPIO_PULLDOWN_DISABLE;
    gpio_config(&gc);

    // SPI init
    spi_bus_config_t buscfg = {};
    buscfg.miso_io_num = -1;
    buscfg.mosi_io_num = EPD_MOSI_PIN;
    buscfg.sclk_io_num = EPD_SCK_PIN;
    buscfg.quadwp_io_num = -1;
    buscfg.quadhd_io_num = -1;
    buscfg.max_transfer_sz = 65536;
    spi_bus_initialize(EPD_SPI_NUM, &buscfg, SPI_DMA_CH_AUTO);

    spi_device_interface_config_t devcfg = {};
    devcfg.spics_io_num = -1;
    devcfg.clock_speed_hz = 20 * 1000 * 1000;
    devcfg.mode = 0;
    devcfg.queue_size = 1;
    spi_bus_add_device(EPD_SPI_NUM, &devcfg, &spi);

    // Init display
    epaper_port_init();

    // Show first image
    int current = 0;
    ESP_LOGI(TAG, "Showing image 1/%d", IMG_COUNT);
    epaper_display(images[current]);

    // Button loop: press BOOT to switch to next image
    while (1) {
        if (gpio_get_level(BOOT_BTN_PIN) == 0) {
            vTaskDelay(pdMS_TO_TICKS(50));  // debounce
            if (gpio_get_level(BOOT_BTN_PIN) == 0) {
                // Wait for release
                while (gpio_get_level(BOOT_BTN_PIN) == 0) {
                    vTaskDelay(pdMS_TO_TICKS(10));
                }
                vTaskDelay(pdMS_TO_TICKS(50));  // debounce release

                current = (current + 1) % IMG_COUNT;
                ESP_LOGI(TAG, ">>> Switching to image %d/%d", current + 1, IMG_COUNT);
                epaper_display(images[current]);
                ESP_LOGI(TAG, ">>> Image %d displayed", current + 1);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
