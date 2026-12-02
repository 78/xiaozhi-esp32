# Waveshare ESP32-S3-Touch-RLCD-4.2B

[产品页面](https://www.waveshare.net/shop/ESP32-S3-Touch-RLCD-4.2B.htm)

本适配使用与 ESP32-S3-RLCD-4.2 相同的 ST7305 黑白显示和音频配置，并增加 CST836U 触摸输入。屏幕采用 400 × 300 横屏显示，无背光。

## 硬件配置

| 部件 | 配置 |
| --- | --- |
| 主控 | ESP32-S3，16 MB Flash、8 MB OPI PSRAM |
| 屏幕 | ST7305，400 × 300，SPI3；SCLK GPIO11、MOSI GPIO12、CS GPIO40、DC GPIO5、RST GPIO41 |
| I2C | SDA GPIO13、SCL GPIO14，音频与触摸共用 |
| 触摸 | CST836U，地址 0x15，400 kHz 轮询，无独立复位和中断引脚 |
| 音频 | ES8311 + ES7210；MCLK GPIO16、BCLK GPIO9、WS GPIO45、DOUT GPIO8、DIN GPIO10 |
| 功放 | GPIO46 |
| BOOT | GPIO0，低电平有效 |
| 电池采样 | GPIO4，ADC1 通道3，电阻分压比 1:3 |

## 编译和烧录

使用 ESP-IDF 6.0.2 或更新版本，推荐使用项目要求的 ESP-IDF `release/v6.1`。

```bash
python scripts/build.py waveshare/esp32-s3-touch-rlcd-4.2b --name esp32-s3-touch-rlcd-4.2b --language zh-CN
idf.py -p PORT flash monitor
```

也可以在 `menuconfig` 中选择：

```text
Xiaozhi Assistant -> Board Type -> Waveshare ESP32-S3-Touch-RLCD-4.2B
```

中文构建通过标准构建流程选择“你好小智”唤醒词。首次烧录时请同时烧录构建生成的模型资源，避免仅更新应用固件导致唤醒模型缺失。

## 操作说明

- 语音对话和语音调节音量使用小智的标准功能。
- BOOT 单击切换对话状态；在启动阶段单击进入 Wi-Fi 配网。
- 开启设备端 AEC 时，在空闲状态双击 BOOT 可切换 AEC。
- 可通过语音请求重新配网，对应工具为 `self.disp.network`。
- CST836U 已注册为 LVGL 输入设备，沿用出厂 BSP 的读取方式和坐标校正。驱动最多读取两个触点，当前标准界面使用指针输入，未增加点击对话或自定义手势操作。
- 默认使用表情和字幕布局。切换到微信聊天布局后，可滑动查看超出显示区域的聊天内容。
- 电池图标沿用原 RLCD 的 ADC 电压估算，不提供充电状态或电池是否接入的检测。

此型号使用独立的板型标识 `esp32-s3-touch-rlcd-4.2b`。
