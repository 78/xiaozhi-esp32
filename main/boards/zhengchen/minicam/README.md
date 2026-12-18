# 征辰科技 AI Camera（ES8388 单键版）

## 硬件说明

该板型适配征辰科技 AI Camera 的 ES8388 单电源键硬件版本（原厂固件板型标识为 `zhengchen-minicam`），与 `zhengchen-cam`（PCA9557 + ES8311/ES7210 + 三按键）硬件不兼容。

引脚与配置已通过原厂可用固件（xiaozhi v2.2.6 / ESP-IDF v5.5.2）反汇编核对。注意：原理图 LCD FPC 座上的部分网络标签存在错位，请以本文件和 `config.h` 为准。

- 主控：ESP32-S3R8N16
- 电源/状态输出：IO47（开机配置为输出并拉高）
- 音频：ES8388（标准 `Es8388AudioCodec`，`master_mode=true`）
  - I2C0：SDA=IO1，SCL=IO2（与摄像头 SCCB 共用）
  - I2S0：MCLK=IO38，BCLK=IO14，LRCK=IO13，DSDIN=IO45，ASDOUT=IO12，PA=NC
  - 采样率：输入/输出均为 24000Hz，双通道输入（麦克风 + 播放参考，支持设备端 AEC）
- 屏幕：ST7789 SPI（SPI3，40MHz，RGB 顺序，240×320 竖屏；支持横竖屏切换，状态持久化于 NVS `zc_minicam`）
  - SCLK=IO46，MOSI=IO41，DC=IO39，CS=IO40，RST=NC（软件复位）
  - 设置菜单（BOOT 双击打开，单击确认，音量键上下选择）：语音打断（设备端 AEC）开关、屏幕方向、重新配网
- 背光：IO42（P-MOSFET 低电平导通，`PwmBacklight` 25kHz，`output_invert=true`）
- 板载 LED：IO48（`SingleLed`）
- BOOT 按键：IO11（单击对话/菜单确认，长按进配网，双击开关设置菜单）
- 音量加减：IO9（ADC1_CHANNEL_8 分压，0~700mV 减、900~3000mV 加，3 次稳定采样判定，步进 ±10）
- 电池电量检测：IO3（ADC1_CHANNEL_2）；电池参考：IO4（ADC1_CHANNEL_3，>2300mV 原始值判定充电中；8 样本滑动平均，3.4~4.2V 映射百分比）
- 摄像头：GC0308（已启用，RGB565 VGA，2 帧缓冲 GRAB_LATEST，开机延时 2s 等待电源稳定；注册 MCP 工具 `self.camera.capture` 拍照预览）
  - XCLK=IO17（**20MHz**），PCLK=IO16，VSYNC=IO21，HREF=IO18
  - SCCB 复用 I2C0（IO1/IO2），PWDN=NC，RESET=NC
  - D0~D7=IO7/43/5/6/8/44/10/15

## 编译

```bash
python ./scripts/build.py zhengchen/minicam --name zhengchen-minicam --language zh-CN
```

## 烧录

```bash
idf.py -p COM9 flash
```
