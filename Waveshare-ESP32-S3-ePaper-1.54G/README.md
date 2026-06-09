# Waveshare ESP32-S3-ePaper-1.54G Test

Waveshare ESP32-S3 电子墨水屏 1.54G 版本的基础测试工程。

## 硬件信息

- 开发板: Waveshare ESP32-S3-ePaper-1.54G
- 屏幕: 1.54 英寸 200x200 4灰度电子墨水屏
- 控制器: 非 SSD1681（1.54G 专用控制器）
- PSRAM: 8MB Octal
- Flash: 8MB

## 关键差异（1.54 vs 1.54G）

| 项目 | 1.54 (SSD1681) | 1.54G |
|------|----------------|-------|
| BUSY 逻辑 | LOW=空闲 | HIGH=空闲 |
| 像素格式 | 1-bit/像素 | 2-bit/像素 (4灰度) |
| 刷新命令 | 0x22+0xc7+0x20 | 0x12+0x00 |
| 数据命令 | 0x24 | 0x10 |
| SPI 速度 | 40 MHz | 20 MHz |
| 复位延时 | 50ms | 200ms |

## 引脚定义

| 功能 | GPIO |
|------|------|
| EPD_DC | 10 |
| EPD_CS | 11 |
| EPD_SCK | 12 |
| EPD_MOSI | 13 |
| EPD_RST | 9 |
| EPD_BUSY | 8 |
| EPD_PWR | 6 (Active LOW) |
| LED | 3 |

## 编译烧录

需要 ESP-IDF >= v5.2.3

```bash
source ~/esp-idf/export.sh
idf.py build
idf.py -p /dev/cu.usbmodem11301 flash monitor
```

## 4灰度级别

| 值 | 颜色 |
|----|------|
| 0 | 白色 |
| 1 | 浅灰 |
| 2 | 深灰 |
| 3 | 黑色 |
