# Waveshare ESP32-C5-Touch-AMOLED-1.8

## Hardware Summary

- **MCU** ESP32-C5 with 16 MB DIO flash, 8 MB Quad PSRAM at 80 MHz and Wi-Fi 6
- **Display**: 1.8" 368 × 448 QSPI AMOLED (CO5300, X offset `0x10`)
- **Touch**: CST816S / CST820 over I2C (`0x15`, INT `GPIO3`, RST via TCA9554 `EXIO0`)
- **Audio**: ES8311 (`0x18`, full-duplex I2S without MCLK: BCLK `GPIO25`, WS `GPIO24`, DOUT `GPIO26`, DIN `GPIO23`), PA enable via TCA9554 `EXIO3`
- **PMU**: AXP2101 (`0x34`)
- **IO Expander**: TCA9554 (`0x20`)
- **Button**: BOOT (`GPIO28`)

## Pin assignments

GPIO numbers refer to the ESP32-C5. EXIO numbers refer to the TCA9554.

| Interface | Signals | Pins in signal order |
| --- | --- | --- |
| Shared I2C | SDA, SCL | GPIO8, GPIO9 |
| LCD on SPI2 | CS, PCLK | GPIO10, GPIO6 |
| LCD QSPI | D0, D1, D2, D3 | GPIO7, GPIO2, GPIO5, GPIO4 |
| Touch | Interrupt | GPIO3 |
| Audio I2S | BCLK, WS, DOUT, DIN | GPIO25, GPIO24, GPIO26, GPIO23 |
| BOOT | Button | GPIO28 |
| Touch | Reset | EXIO0 |
| LCD | Reset | EXIO1 |
| SD card | CS (held high) | EXIO2 |
| Amplifier | Enable (active high) | EXIO3 |

The codec uses 24 kHz input and output. The panel controls brightness through
command `0x51` without a separate backlight GPIO.

## Operation

- Click BOOT during startup to enter Wi-Fi setup. During normal operation,
  click BOOT to toggle the conversation.
- While the battery is discharging, the default idle timer dims the display
  to 20% after 60 seconds and requests AXP2101 power-off after 300 seconds
  of total idle time. Saved power settings can override both delays.
  Waking the board restores the saved brightness.
- The TCA9554 is required at startup. If touch setup fails, the firmware
  logs a warning and continues with the BOOT button available.

## Build

Run these commands from the repository root with ESP-IDF 6.1 activated.
Use `idf.py build` directly to keep an existing configuration for this board.
For a fresh variant build with the board defaults, run

```bash
python scripts/build.py waveshare/esp32-c5-touch-amoled-1.8 --name esp32-c5-touch-amoled-1.8 --language zh-CN
```

For manual setup, select DIO flash, the 16 MB partition table
(`partitions/v2/16m.csv`) and 80 MHz Quad PSRAM. Apply the remaining
overrides in [config.json](config.json) before building.

```bash
idf.py set-target esp32c5
idf.py menuconfig   # Xiaozhi Assistant -> Board Type -> Waveshare ESP32-C5-Touch-AMOLED-1.8
idf.py build
idf.py -p COMx flash monitor
```

## References

- [Waveshare board documentation](https://docs.waveshare.net/ESP32-C5-Touch-AMOLED-1.8/)
- [Board schematic (PDF)](https://files.waveshare.net/wiki/ESP32-C5-Touch-AMOLED-1.8/ESP32-C5-Touch-AMOLED-1.8-schematic.pdf)
