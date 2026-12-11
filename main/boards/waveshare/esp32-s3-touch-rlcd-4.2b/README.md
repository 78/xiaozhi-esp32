# Waveshare ESP32-S3-Touch-RLCD-4.2B

[ESP32-S3-Touch-RLCD-4.2B](https://www.waveshare.net/shop/ESP32-S3-Touch-RLCD-4.2B.htm)
is an ESP32-S3 development board with a 4.2-inch reflective monochrome LCD,
CST836U capacitive touch, dual microphones, and ES8311/ES7210 audio codecs.
It has 16 MB flash and 8 MB octal PSRAM. The display uses ambient light and
has no backlight; this firmware uses a 400 x 300 landscape layout.

The board supports voice conversation, voice-controlled speaker volume,
device-side acoustic echo cancellation (AEC), battery voltage estimation,
and touch input through LVGL.

## Product image

[<img src="https://raw.githubusercontent.com/waveshareteam/ESP32-S3-Touch-RLCD-4.2B/main/docs/images/esp32-s3-touch-rlcd-4.2b.png" alt="Waveshare ESP32-S3-Touch-RLCD-4.2B development board" width="360">](https://www.waveshare.net/shop/ESP32-S3-Touch-RLCD-4.2B.htm)

## Hardware configuration

| Component | Configuration |
| --- | --- |
| MCU and memory | ESP32-S3, 16 MB flash, 8 MB octal PSRAM |
| Display | ST7305, 400 x 300 landscape, SPI3; SCLK GPIO11, MOSI GPIO12, CS GPIO40, DC GPIO5, RST GPIO41 |
| Shared I2C bus | SDA GPIO13, SCL GPIO14; audio codecs and touch controller |
| Touch | CST836U at 0x15, 400 kHz polling; no reset or interrupt GPIO |
| Audio | ES8311 + ES7210; MCLK GPIO16, BCLK GPIO9, WS GPIO45, DOUT GPIO8, DIN GPIO10 |
| Speaker amplifier | GPIO46 |
| BOOT button | GPIO0, active low |
| Battery measurement | GPIO4, ADC1 channel 3, 1:3 voltage divider |

## Build and flash

Follow the project's ESP-IDF requirements: version 6.0.1 or later, with
`release/v6.1` recommended. This board has been built and tested with
ESP-IDF 6.0.2.

```bash
python scripts/build.py waveshare/esp32-s3-touch-rlcd-4.2b --name esp32-s3-touch-rlcd-4.2b
idf.py -p PORT flash monitor
```

Add `--language zh-CN` to build Chinese firmware with the standard
"你好小智" wake word. Language and wake-word selection use the project's
normal build options.

When using `menuconfig`, select:

```text
Xiaozhi Assistant -> Board Type -> Waveshare ESP32-S3-Touch-RLCD-4.2B
```

For the first flash, use `idf.py flash` to write all generated partitions,
including the model assets. The generated `build/merged-binary.bin` can
also be flashed at address `0x0`.

## Controls

- **Voice:** use the standard voice conversation and speaker-volume controls.
- **BOOT, single click:** toggle the chat state; during startup, enter Wi-Fi provisioning.
- **BOOT, double click while idle:** toggle device-side AEC when it is enabled in the build.
- **Wi-Fi:** ask the assistant to enter Wi-Fi provisioning using the board's `self.disp.network` tool.
- **Touch:** CST836U is registered as an LVGL pointer input device. The driver
  reads up to two contacts. In the WeChat-style chat layout, swipe to scroll
  overflowing messages. The default emoji/subtitle layout has no dedicated
  touch actions.
- **Battery:** the battery level is estimated from ADC voltage; charging state
  and battery presence are not detected.

The firmware uses the dedicated board identity `esp32-s3-touch-rlcd-4.2b`.
