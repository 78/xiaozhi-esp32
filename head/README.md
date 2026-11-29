# Narsil head

Firmware for the ESP32-S3-LCD-1.3-C (ST7789, 240 × 240, under the prism cube). This first version only proves the head works: it shows a red alignment square for three seconds, then Narsil (stage 1, pose `parada`) on a pure black background, mirrored for the prism. The UART link to the belly comes later.

Build and flash steps are in the repository [README](../.github/README.md).

## Pins

From Waveshare's schematic `ESP32S3_1.3inch.pdf`:

| Signal    | GPIO |
| --------- | ---- |
| SPI CLK   | 40   |
| SPI MOSI  | 41   |
| CS        | 39   |
| DC        | 38   |
| Reset     | 42   |
| Backlight | 20   |

## Art and licenses

- The code in this folder is MIT, like the rest of the repository.
- `main/faces.bin` is generated from the `-oscuro` art of [davshn/narsil-pet](https://github.com/davshn/narsil-pet) and keeps its license, GPL-3.0-or-later. It holds 25 LVGL 9 binary images (`RGB565_SWAPPED`, flattened on black): stages 1 to 5, and within each stage the poses `parada`, `trabajando`, `necesita`, `terminado`, `error`.

To regenerate it, from the repository root, with a clone of narsil-pet next to this repository and LVGL's `LVGLImage.py` (the belly build downloads it into `managed_components/lvgl__lvgl/scripts/`):

```powershell
docker run --rm -v ${PWD}:/project -v ${PWD}/../narsil-pet:/pet -w /project -e HOME=/tmp `
  espressif/idf:release-v6.1 `
  sh head/tools/make-faces.sh /pet managed_components/lvgl__lvgl/scripts/LVGLImage.py
```
