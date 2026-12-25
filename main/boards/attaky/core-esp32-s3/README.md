# Attaky Core

Attaky Core is a modular handheld based on the ESP32-S3. This board support targets the
Core module together with the Media I/O expansion module, which provides the microphone
and speaker.

## Hardware

- SoC: ESP32-S3, 16 MB flash, 8 MB octal PSRAM
- Display: 320x240 SPI LCD with a capacitive touch panel
- Audio: I2S digital microphone and mono I2S speaker amplifier on the Media I/O module
- Buttons: BOOT (GPIO 38); other keys on an I2C expander

The Media I/O module is required for voice features.

## Controls

- Press SELECT: start a conversation, interrupt a reply, or stop listening.
- Press SELECT during startup: enter Wi-Fi setup.
- Press SELECT in Wi-Fi setup: start or stop the audio test.
- Press UP or DOWN: change the volume by 10.
- Press LEFT or RIGHT: change the screen brightness by 10.
- Swipe up or down on the screen: scroll through the conversation.
- Say the wake word during a reply: interrupt it.
- Hold BOOT for 10 seconds: erase saved settings, including Wi-Fi, and restart. A short
  press does nothing.

## Build

```sh
python3 scripts/build.py attaky/core-esp32-s3 --name attaky-core-esp32-s3
```
