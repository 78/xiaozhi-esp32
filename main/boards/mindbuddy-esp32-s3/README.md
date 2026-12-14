# MindBuddy ESP32-S3 N16R8

Custom Xiaozhi ESP32 board configuration for the MindBuddy emotional wellness companion.

## Hardware

- ESP32-S3 N16R8
- 16 MB Flash
- 8 MB OPI PSRAM
- INMP441 I2S microphone
- MAX98357A I2S speaker amplifier
- 2.4-inch SPI TFT, 240x320

## Notes

- The display is driven with the ST7789 panel driver in 320x240 landscape
  (`DISPLAY_SWAP_XY`). For an ILI9341 module, switch `LCD_TYPE_ST7789_SERIAL`
  to `LCD_TYPE_ILI9341_SERIAL` in `config.h`.
- The display backlight pin is not configured yet.
- The INMP441 L/R pin must be tied to GND (the firmware reads the left slot).
- There is no hardware echo reference, so device-side AEC is unavailable.
  Keep the microphone away from the speaker.
- Espressif WebRTC noise suppression is enabled in the AFE for this board
  (`AFE_USE_WEBRTC_NS` in `main/audio/engines/afe_audio_engine.cc`). Without
  it, the INMP441 noise floor keeps VAD at SPEECH and "Hi, ESP" is not
  detected.

## Build

```sh
python scripts/build.py mindbuddy-esp32-s3 --name mindbuddy-esp32-s3
```

## Audio GPIO

| Signal | GPIO |
|---|---:|
| Microphone SCK | 4 |
| Microphone WS | 5 |
| Microphone SD | 6 |
| Speaker BCLK | 15 |
| Speaker LRC | 16 |
| Speaker DIN | 7 |

## Speaker wiring (MAX98357A)

The speaker uses its own I2S controller (port 0, GPIO 15/16/7, 24 kHz,
32-bit Philips frames). The microphone uses port 1 (GPIO 4/5/6, 16 kHz).
`MindBuddySpeakerCodec` (`mindbuddy_speaker_codec.cc`) sends stereo frames
with the same sample in the left and right slot, so the MAX98357A plays the
speech whichever channel its SD pin selects. This is the configuration that
produced audible speech on the prototype. (The generic `NoAudioCodecSimplex`
puts mono in the left slot only; the right slot stays silent on the ESP32-S3.)

| MAX98357A | Connect to |
|---|---|
| VIN | 5 V (USB 5V / VBUS), not the 3.3 V pin |
| GND | Common GND with the ESP32-S3 and INMP441 |
| BCLK | GPIO 15 |
| LRC | GPIO 16 |
| DIN | GPIO 7 |
| SD | Tie to VIN (or leave open if the breakout has a pull-up); low = amplifier off |
| GAIN | Unconnected (9 dB) |
| SPK+ / SPK- | Speaker, between these two pins only |

- Never connect SPK- to GND. The output is bridge-tied: both pins carry signal.
- Power the amplifier from 5 V. Loud peaks draw up to about 1 A, which the
  3.3 V regulator cannot supply. It also shares that rail with the INMP441,
  which already has a high noise floor. Use a 5 V / 2 A USB supply.
- Keep the speaker leads and amplifier away from the microphone wires.
- Volume is the standard `self.audio_speaker.set_volume` MCP tool (saved in
  NVS). With nothing saved, MindBuddy starts at 25. On the prototype, speech
  was clear but quiet at 20-25 and buzzed from about 30 with the amplifier
  powered from the ESP32 5 V pin. Louder, distortion-free output still needs
  hardware work (a separate regulated 5 V / 2 A supply for the amplifier).
- There is no echo cancellation. While Mindy speaks, the microphone is not
  sent to the server, but saying "Hi, ESP" over Mindy's voice is unreliable.
- With a speaker connected, the standard sounds become audible: the ready
  chime after connecting, the wake popup, and error or activation alerts.

## Display GPIO

| Signal | GPIO |
|---|---:|
| MOSI | 11 |
| SCK | 12 |
| CS | 8 |
| DC | 9 |
| RESET | 10 |

## Wake word ("Mindy")

The default build keeps the verified WakeNet model `wn9_hiesp` ("Hi, ESP").
ESP-SR ships no "Hey Mindy" WakeNet model; a real one has to be trained by
Espressif from recorded samples.

For testing "Hey, Mindy!" now, build with the MultiNet custom wake word
(English `mn7_en`, recognised from text, no training):

```sh
python scripts/build.py mindbuddy-esp32-s3 --name mindbuddy-esp32-s3 --wake-word "custom:hey mindy"
```

MultiNet is a command recogniser, so expect more false or missed wake-ups in
noise than with a trained WakeNet model; verify it on the device before using
it at an exhibition. The idle hint on screen is built from the wake words the
loaded model reports, so it always names the phrase that actually works.

## Wellness screens

The board registers three device MCP tools the AI can call:
`self.mindy.start_breathing_exercise` (rounds 1-5), `self.mindy.stop_breathing_exercise`
and `self.mindy.show_mood_check_in`. The same screens also open when Mindy
says "how are you feeling" (mood check-in) or "let's do a breathing exercise" /
"follow the circle" (breathing). Each round is Breathe In 4 s, Hold 1.5 s and
Breathe Out 5.5 s (`kBreathInhaleMs`, `kBreathPauseMs`, `kBreathExhaleMs` in
`mindbuddy_display.h`). The circle is redrawn at about 30 fps only while the
exercise runs; the rest of the face uses a 100 ms timer.
