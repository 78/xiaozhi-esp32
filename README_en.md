# Xiaozhi AI Companion Kit (XIAO ESP32-C6)

A DIY voice-AI companion kit based on Xiaozhi and the Seeed Studio XIAO ESP32-C6. It captures speech through a microphone, connects to a voice-AI service over Wi-Fi, and plays responses through a speaker. A 128×64 OLED displays the character.

This repository documents the XIAO ESP32-C6 hardware configuration, wiring, firmware build, and flashing procedure.

> This is an unofficial community project. It is not an official, certified, or affiliated product of Xiaozhi or Seeed Studio.

## Features

- Voice input through an I2S microphone and audio response through a speaker
- Connection to a voice-AI service over Wi-Fi
- Character display and animated eyes on a 128×64 OLED
- Japanese UI
- Dedicated board configuration for XIAO ESP32-C6
- Wake-word model: `wn9s_hilexin`

The startup hint is displayed in Japanese as “ハイ・レイシン”. This is display localization only; the recognition model is unchanged. Use the wake phrase specified by the model.

## Required parts

- Seeed Studio XIAO ESP32-C6
- MS3625 I2S MEMS microphone module
- MAX98357A I2S amplifier module
- Small passive speaker
- 128×64 SSD1306 I2C OLED display
- Mini breadboard
- Jumper wires
- USB data cable for programming and power

The USB cable and power supply should be provided separately. Module appearance and pin layouts may vary by vendor.

## Wiring

| XIAO pin | ESP32-C6 GPIO | Connection |
| --- | ---: | --- |
| D0 | GPIO0 | MS3625 BCLK, MAX98357A BCLK |
| D1 | GPIO1 | MS3625 WS, MAX98357A LRC |
| D2 | GPIO2 | MS3625 SD |
| D3 | GPIO21 | MAX98357A DIN |
| D4 | GPIO22 | OLED SDA |
| D5 | GPIO23 | OLED SCL |
| D7 | GPIO17 | Action button |

- The microphone and amplifier share BCLK and WS.
- I2S audio input/output is configured for 24 kHz.
- The OLED driver uses I2C address `0x3C`. Change the configuration if your module uses another address.
- Connect the speaker between the MAX98357A `SPK+` and `SPK-` outputs. Do not connect `SPK-` to GND.
- Check module power, ground, and signal wiring before applying power.

## Development environment

- ESP-IDF v6.0.1 or later
- Python version required by ESP-IDF
- Git
- XIAO ESP32-C6 with USB connectivity

This project uses ESP-IDF, not Arduino or PlatformIO. Dependencies are managed by the ESP-IDF Component Manager.

## Build

1. Install ESP-IDF v6.0.1 or later and activate its environment.
2. Clone the repository:

```sh
git clone --recurse-submodules https://github.com/downtheline0141/xiaozhi-c6-companion.git
cd xiaozhi-c6-companion
```

3. Build from the repository root:

```sh
python scripts/build.py seeed/xiao-esp32-c6 --name xiao-esp32-c6
```

The board configuration selects ESP32-C6, 4 MB flash, the Japanese locale (ja-JP), and the `wn9s_hilexin` wake-word model.

## Flash

Connect the XIAO ESP32-C6 to your PC over USB and identify its serial port.

```sh
idf.py -p PORT flash monitor
```

Replace `PORT` with the actual port name (for example, `COM12` on Windows). Do not flash firmware built for a different board or partition layout.

The 4 MB partition layout does not include a second application slot for OTA updates. Firmware updates are performed over USB serial.

## Troubleshooting

- **Serial port not found:** Check that the USB cable supports data, and verify the driver, port number, and connection.
- **OLED remains blank:** Check VCC/GND, SDA (GPIO22), SCL (GPIO23), and I2C address `0x3C`.
- **No voice detection:** Check the MS3625 SD, BCLK, and WS connections and microphone power.
- **No audio output:** Check MAX98357A DIN, BCLK, LRC, power, and speaker wiring. The speaker must be connected across SPK+ and SPK-.
- **Cannot connect to Wi-Fi or the service:** Follow the first-boot prompts to configure Wi-Fi, then verify network connectivity and service-side settings.

## Development status

- Build completed with ESP-IDF 6.0.1.
- Firmware flashed to a physical XIAO ESP32-C6 and basic operation tested.
- The earlier firmware including the font changes was tested on hardware without issues, according to the user's report.
- The katakana wake-word display change is now in source, but a firmware rebuild and hardware verification including this change are still pending.

## License and third-party materials

This fork is based on [78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32). The upstream repository's top-level license is MIT, but it does not automatically grant rights to every model, sound asset, font, library, trademark, or cloud service included or used by the firmware.

- [FIRMWARE_LICENSE_AUDIT.md](FIRMWARE_LICENSE_AUDIT.md): audit scope, evidence, and unresolved items
- [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md): third-party component and asset notices
- [firmware_license_inventory.csv](firmware_license_inventory.csv): component/material inventory and review status

The rights and redistribution terms for Japanese OGG sound assets, binary embedding and redistribution terms for the WakeNet model, and exact notices for some dependencies remain unverified or require further confirmation. **This project does not claim that all rights required for commercial redistribution of the complete firmware or sale of a kit have been cleared.** Review the unresolved items in the audit before distributing binaries or selling kits.

## Related links

- Upstream project: [78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32)
- ESP-SR: [espressif/esp-sr](https://github.com/espressif/esp-sr)
- Board-specific configuration: [main/boards/seeed/xiao-esp32-c6](main/boards/seeed/xiao-esp32-c6)
- 日本語README: [README.md](README.md)
