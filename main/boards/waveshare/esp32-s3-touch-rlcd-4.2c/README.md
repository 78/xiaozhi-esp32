# Waveshare ESP32-S3-Touch-RLCD-4.2C

[Product page](https://www.waveshare.net/shop/ESP32-S3-Touch-RLCD-4.2C.htm)

ESP32-S3-Touch-RLCD-4.2C is an ESP32-S3 development board with a 4.2-inch
ST7306 reflective LCD, CST836U capacitive touch, dual microphones, and
ES8311/ES7210 audio codecs. It has 16 MB flash and 8 MB octal PSRAM.
The 400 x 300 landscape display shows black, white, and red using ambient
light and has no backlight.

This board supports voice conversation, voice-controlled speaker volume,
device-side acoustic echo cancellation (AEC), ADC battery estimation,
and touch input through LVGL.

## Hardware configuration

| Component | Configuration |
| --- | --- |
| MCU and memory | ESP32-S3, 16 MB flash, 8 MB octal PSRAM |
| Display | ST7306, 400 x 300, black/white/red; SPI3 at 40 MHz |
| Display pins | SCLK GPIO11, MOSI GPIO12, CS GPIO40, DC GPIO5, RST GPIO41 |
| Shared I2C bus | SDA GPIO13, SCL GPIO14; audio codecs and touch controller |
| Touch | CST836U at 0x15, 400 kHz polling; no reset or interrupt GPIO |
| Audio | ES8311 + ES7210; MCLK GPIO16, BCLK GPIO9, WS GPIO45, DOUT GPIO8, DIN GPIO10 |
| Speaker amplifier | GPIO46 |
| BOOT button | GPIO0, active low |
| Battery measurement | GPIO4, ADC1 channel 3, 1:3 voltage divider |

## Build and flash

Follow the project's ESP-IDF requirements: version 6.0.1 or later, with
`release/v6.1` recommended. This board has been built with ESP-IDF 6.0.2.

```bash
python scripts/build.py waveshare/esp32-s3-touch-rlcd-4.2c --name esp32-s3-touch-rlcd-4.2c --language zh-CN
idf.py -p PORT flash monitor
```

Language and wake-word selection use the project's normal build options.
The Chinese build above uses the standard "你好小智" wake word.

When using `menuconfig`, select:

```text
Xiaozhi Assistant -> Board Type -> Waveshare ESP32-S3-Touch-RLCD-4.2C
```

For the first flash, use `idf.py flash` to write all generated partitions,
including the model assets. The generated `build/merged-binary.bin` can
also be flashed at address `0x0`.

## Controls

- **Voice:** standard voice conversation and speaker-volume controls.
- **BOOT, single click:** toggle the chat state; during startup, enter Wi-Fi provisioning.
- **BOOT, double click while idle:** toggle device-side AEC when enabled in the build.
- **Wi-Fi:** ask the assistant to enter Wi-Fi provisioning using `self.disp.network`.
- **Touch:** registered as an LVGL pointer input. The driver reads up to two
  contacts. The optional WeChat-style layout supports scrolling overflowing
  messages; the default emoji/subtitle layout has no dedicated touch actions.
- **Battery:** estimated from ADC voltage; charging state and battery presence
  are not detected.

LVGL renders RGB565, which is converted to the nearest black, white, or red
panel color. The top status text uses red in both light and dark themes.
The ST7306 initialization, native pixel packing, and vertical
orientation correction follow the Waveshare factory firmware.

Use the dedicated `esp32-s3-touch-rlcd-4.2c` firmware. The ST7306 panel requires
different initialization and pixel encoding from the ST7305 used by
ESP32-S3-RLCD-4.2 and ESP32-S3-Touch-RLCD-4.2B.
