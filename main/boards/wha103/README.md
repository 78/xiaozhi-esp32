# YYLX WHA103

ESP32-C3 board profile for the `YYLX-C3-AI-EJ-V102025-10-10` / WHA103 hardware
(board type and build name: `wha103`, separate from `xmini-c3`).

## Hardware Overview

| Peripheral | Pin / Address | Notes |
| --- | --- | --- |
| ES8311 audio codec (I2C) | SDA `GPIO3`, SCL `GPIO4`, addr `0x18` | Verified via chip ID registers `0xFD/0xFE` (`0x83/0x11`) |
| I2S audio | MCLK `GPIO10`, BCLK `GPIO8`, WS `GPIO6`, DOUT `GPIO5`, DIN `GPIO7` | 24 kHz input/output |
| Speaker PA enable | `GPIO11` | Shares `VDD_SPI` on ESP32-C3; see notes below |
| SSD1306 OLED (I2C) | `128x64`, addr `0x3C` | Shared I2C bus with ES8311, X/Y mirrored |
| BOOT button | `GPIO9` | Click to toggle chat, hold for press-to-talk |
| Battery ADC | `GPIO2` (`ADC1_CH2`) | 12-bit, 12 dB attenuation; not used as an RGB LED |

> **Important (GPIO11 / PA eFuse):** On ESP32-C3, `GPIO11` defaults to `VDD_SPI`.
> Matching `xmini-c3`, this profile verifies the ES8311 chip ID registers
> (`0xFD/0xFE` = `0x83/0x11`) before calling
> `esp_efuse_write_field_bit(ESP_EFUSE_VDD_SPI_AS_GPIO)` at the end of board
> initialization so `GPIO11` operates as the speaker PA enable pin on fresh
> boards. Do **not** flash this firmware onto incompatible ESP32-C3 boards that
> power external flash from `VDD_SPI`.

## Battery Estimation and Sleep Policy

ADC1 channel 2 (`GPIO2`) is sampled by a lightweight one-shot `esp_timer`
(`wha103_battery` running on `ESP_TIMER_TASK`, avoiding a dedicated FreeRTOS
task stack). Each reading averages 16 successful 12-bit samples (`12 dB`
attenuation), converts the averaged raw code to pin millivolts via ESP-IDF
`adc_cali` curve-fitting calibration, scales by the `2:1` voltage divider, and
`Wha103BatteryEstimate` smooths the last three valid readings (`2500–5000 mV`).
The first three readings are 1 s apart; subsequent readings are 5 s apart.

The percentage curve maps calibrated 1S Li-Ion/Li-Po battery voltage under light
MCU/Wi-Fi load (not a coulomb-counter fuel gauge):

| `V_bat` (mV) | Estimated percentage |
| --- | --- |
| 3350 | 0 |
| 3550 | 10 |
| 3680 | 20 |
| 3760 | 40 |
| 3850 | 60 |
| 3990 | 80 |
| 4160 | 100 |

- The OLED displays the battery icon and an approximate percentage (`85%`) using
  the board's built-in text font, placed after the mute icon and before the
  battery icon. During startup or after a failed/implausible reading, it shows
  `--%`.
- There is no charger detection, charging icon, or automatic power-off.

Sleep control uses the existing `PowerSaveTimer::SetEnabled(!keep_awake)` API
directly from `ESP_TIMER_TASK`:

- **>= 80%:** disables `PowerSaveTimer` (`SetEnabled(false)`), stopping the 1 Hz
  timer and waking the board if sleeping.
- **<= 60%:** enables `PowerSaveTimer` (`SetEnabled(true)`), applying current
  web-portal sleep settings and starting a fresh idle countdown (default 5 min).
- **61%–79%:** retains the previous state during the current boot.
- On startup before three valid readings, or after an invalid/rail ADC reading,
  sleep is permitted.

## Build

```sh
python scripts/build.py wha103 --name wha103 \
  --language ru-RU --wake-word wn9s_hiesp \
  --build-options-json '{"wifi_provisioning":"hotspot"}' --zip
```

Flash size and partition layout use `16 MB` and `partitions/v2/16m_c3.csv`.

## Host Tests

```sh
python3 -m unittest scripts.tests.test_wha103_battery scripts.tests.test_power_save_timer -v
```

## Hardware Validation Checklist

Before production use on a new hardware revision, confirm on device:

- OLED rendered layout (status scroll width, `mute` icon order, `--%` and `100%` text with built-in font).
- Speaker/PA output and enable polarity on hardware.
- Full voice conversation (microphone capture, wake word, playback).
- Battery voltage calibration against the raw ADC table and physical discharge across the 80% → 60% sleep transition.
