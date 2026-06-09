# ALIENTEK ATK-DNESP32S3 开发板适配

## 硬件规格

| 参数 | 值 |
|------|-----|
| 芯片 | ESP32-S3 (Xtensa 双核) |
| Flash | 8MB (Quad SPI) |
| PSRAM | 无 |
| 显示屏 | 2.4" TFT LCD (ILI9341, 320x240, SPI) |
| I/O 扩展 | XL9555 (I2C, 地址 0x20) |
| 触摸 | 无 |
| 官方仓库 | [openedv/ATK-DNESP32S3-Board](https://github.com/openedv/ATK-DNESP32S3-Board) |

## 引脚定义

### SPI (LCD)

| 功能 | GPIO |
|------|------|
| MOSI | 11 |
| CLK | 12 |
| CS | 21 |
| DC (WR) | 40 |
| MISO | 13 (未使用) |

### I2C (XL9555)

| 功能 | GPIO |
|------|------|
| SDA | 41 |
| SCL | 42 |

### XL9555 I/O 扩展器 (地址 0x20)

| 信号 | 位掩码 | XL9555 引脚 |
|------|--------|------------|
| LCD_BL (背光) | 0x0100 | bit 8 (P10) |
| SLCD_RST (复位) | 0x0400 | bit 10 (P12) |
| SLCD_PWR (电源) | 0x0800 | bit 11 (P13) |

### BOOT 按钮

| 功能 | GPIO |
|------|------|
| BOOT | 0 (低电平有效，内部上拉) |

## ILI9341 配置

### 关键初始化参数

| 命令 | 值 | 说明 |
|------|-----|------|
| MADCTL (0x36) | **0x28** | 横屏模式 (MY=1, MV=1) |
| Pixel Format (0x3A) | 0x55 | 16-bit RGB565 |
| SPI 时钟 | 40 MHz | |

### MADCTL 说明

0x28 = MY(1) + MX(0) + MV(1) + 其他(0)

此配置为 ATK-DNESP32S3 屏幕的正确方向。其他常见值（0x48、0x08、0xE8）会导致画面旋转或镜像。

### LVGL 颜色配置

```
CONFIG_LV_COLOR_16_SWAP=y    # 必须启用
CONFIG_LV_COLOR_DEPTH_16=y   # 16-bit 色深
```

`LV_COLOR_16_SWAP` 使 LVGL 内部交换 RGB565 字节序，匹配 ILI9341 的大端格式。**不需要**在 flush 回调中手动 swap。

## 电源时序 (XL9555)

```
1. PWR=OFF, RST=LOW, BL=OFF    → 50ms
2. PWR=ON                       → 50ms
3. RST=HIGH (释放复位)           → 50ms
4. BL=ON (背光打开)
```

## 与 Waveshare ESP32-S3-Touch-AMOLED-1.8 的区别

| 参数 | ATK-DNESP32S3 | Waveshare AMOLED |
|------|---------------|------------------|
| 显示控制器 | ILI9341 (SPI) | SH8601 (QSPI) |
| 分辨率 | 320x240 | 368x448 |
| 接口 | SPI (40MHz) | QSPI |
| I/O 扩展 | XL9555 (0x20) | TCA9554 (0x20) |
| I2C 引脚 | SDA=41, SCL=42 | SDA=3, SCL=2 |
| SPI 引脚 | MOSI=11, CLK=12, CS=21, DC=40 | D0=18, CLK=47, CS=6 |
| 触摸 | 无 | CST816S |
| MADCTL | 0x28 | N/A (QSPI) |

## 固件适配步骤

1. **Kconfig**: `CONFIG_DISPLAY_ENABLE=y`
2. **sdkconfig**: 设置 `CONFIG_LV_COLOR_16_SWAP=y`
3. **display_hal.c**: 使用 ATK-DNESP32S3 引脚定义（硬编码，不使用 sdkconfig 的 CONFIG_DISPLAY_* 宏）
4. **display_hal.c**: ILI9341 初始化序列 + MADCTL=0x28
5. **display_hal.c**: XL9555 I/O 扩展器驱动（替代 TCA9554）
6. **display_task.c**: GPIO 0 (BOOT) 初始化为输入，用于 view 切换
7. **display_ui.c**: 320x240 布局适配

## 文件清单

| 文件 | 改动 |
|------|------|
| `main/display_hal.c` | 完整重写：ILI9341 SPI + XL9555 驱动 |
| `main/display_hal.h` | 更新注释引用 ILI9341 |
| `main/display_task.c` | 分辨率 320x240，GPIO 0 按钮 |
| `main/display_ui.c` | 320x240 布局，按键切换 view |
| `main/display_ui.h` | 新增按钮切换 API |
| `main/Kconfig.projbuild` | 更新菜单名称和描述 |
| `sdkconfig.defaults` | 添加 DISPLAY_ENABLE + LV_COLOR_16_SWAP |
| `sdkconfig.defaults.template` | 同上 |

## 测试验证

使用 `display_hal_test_pattern()` 循环测试 8 种 MADCTL + byte-swap 组合：

| 编号 | MADCTL | Swap | 结果 |
|------|--------|------|------|
| 1 | 0x48 | 无 | ✗ |
| 2 | 0x28 | 无 | ✓ |
| 3 | 0xE8 | 无 | ✓ |
| 4 | 0x08 | 无 | ✗ |
| 5 | 0x48 | 有 | ✗ |
| 6 | 0x28 | 有 | ✓ |
| 7 | 0xE8 | 有 | ✓ |
| 8 | 0x08 | 有 | ✗ |

**结论**: MADCTL=0x28 + LV_COLOR_16_SWAP=1（无手动 swap）为正确配置。
