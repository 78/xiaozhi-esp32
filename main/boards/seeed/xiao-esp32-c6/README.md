# XIAO ESP32-C6

## Hardware

| XIAO pin | SoC GPIO | Connection |
| --- | ---: | --- |
| D0 | GPIO0 | MS3625 BCLK and MAX98357A BCLK |
| D1 | GPIO1 | MS3625 WS and MAX98357A LRC |
| D2 | GPIO2 | MS3625 SD |
| D3 | GPIO21 | MAX98357A DIN |
| D4 | GPIO22 | SSD1306 SDA |
| D5 | GPIO23 | SSD1306 SCL |
| D7 | GPIO17 | Action button |

The microphone and amplifier share the I2S bit clock and word select. The
firmware uses the ESP32-C6 I2S0 TX/RX full-duplex channels at 24 kHz. Connect
the speaker only between the MAX98357A `SPK+` and `SPK-` outputs; do not connect
`SPK-` to ground.

The display driver currently uses I2C address `0x3C`, matching the official
SSD1306 board example. Confirm that this matches the display module in use.

## Build

From the repository root, with ESP-IDF v6.0.1 or later active:

```powershell
python scripts/build.py seeed/xiao-esp32-c6 --name xiao-esp32-c6
```

This variant selects the 4 MB flash size and `partitions/v2/4m.csv`.
