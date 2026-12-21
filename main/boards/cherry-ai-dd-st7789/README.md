# CherryAI-DD-ST7789

在 `cherry-ai-dd`（ESP32-S3-LCD-EV-BOARD v1.5 主板，未接官方 LCD 子板）基础上，通过主板 40Pin LCD 座（J4）外接 SPI 接口 ST7789 屏幕的变体。音频、按键、指示灯与 `cherry-ai-dd` 完全一致。

| 项目 | 取值 |
| --- | --- |
| 板型宏 | `CONFIG_BOARD_TYPE_CHERRY_AI_DD_ST7789` |
| 上报类型 | `cherry-ai-dd-st7789` |
| 构建变体 | `cherry-ai-dd-st7789` |
| 目标芯片 | `esp32s3`（ESP-IDF v6.1，最低 v6.0.1） |
| 音频 | ES8311 + ES7210（`BoxAudioCodec`，硬件回采 AEC） |
| 屏幕 | ST7789 SPI（默认 240x240，可改 240x320） |

## 屏幕接线

ST7789 接在主板 J4 座子的空闲引脚上，避开音频（IO4/5/6/7/15/16）、I2C（IO47/48）、WS2812（IO1）、BOOT（IO0）、串口/USB（IO19/20/43/44）以及八线 PSRAM 占用的 IO35/36/37。

| ST7789 引脚 | GPIO | J4 针脚 |
| --- | --- | --- |
| VCC | 3V3 | 33 / 35 / 37 / 39 |
| GND | GND | 1 / 2 / 8 等 |
| SCL (SCK) | IO9 | 14 |
| SDA (MOSI) | IO10 | 13 |
| CS | IO11 | 16 |
| DC | IO12 | 15 |
| RES (RST) | IO13 | 18 |
| BLK (BL) | IO14 | 17 |

背光由 GPIO14 上的 `PwmBacklight` 控制（高电平有效，25 kHz）。如果屏幕 BLK 直接接 3.3V 常亮，需将 `GetBacklight()` 改为返回 `nullptr`。

## 分辨率与显示调整

在 `config.h` 中修改：

- **240x320（2.0/2.4/2.8 寸）**：将 `DISPLAY_HEIGHT` 改为 `320`，偏移量保持 `0`。
- **非 IPS 屏颜色异常**：将 `DISPLAY_INVERT_COLOR` 改为 `false`；红蓝互换时将驱动中的 `LCD_RGB_ELEMENT_ORDER_RGB` 改为 `LCD_RGB_ELEMENT_ORDER_BGR`。
- **方向或偏移不对**：调整 `DISPLAY_SWAP_XY`、`DISPLAY_MIRROR_X/Y`、`DISPLAY_OFFSET_X/Y`。
- **杜邦线较长导致花屏**：默认 `DISPLAY_PCLK_HZ` 已设为 `20 * 1000 * 1000` 保证稳定；若仍花屏可继续降至 `10 * 1000 * 1000`，短线稳定后可尝试 `40 * 1000 * 1000`。

## 编译与烧录

```sh
python3 scripts/build.py cherry-ai-dd-st7789 --name cherry-ai-dd-st7789 \
    --language zh-CN --wake-word nihaoxiaozhi

python3 -m esptool --chip esp32s3 -p COM19 -b 460800 write-flash "@build/flash_args"
```
