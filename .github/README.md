# anduril-bot

Firmware for the Narsil desk bot, built in the workshop at [narsil.davshn.tech/es/bot](https://narsil.davshn.tech/es/bot). The workshop calls this repository `narsil-bot`; it is named `anduril-bot` so the robot gets a name of its own, distinct from the Narsil assistant on the computer, and "Anduril" will be its wake word in a later milestone. Its head shows Anduril, Narsil's earth-serpent sister.

- **Belly**: Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3. It runs [Xiaozhi](https://github.com/78/xiaozhi-esp32), and this repository is a fork of it: the root of the tree is Xiaozhi.
- **Head**: ESP32-S3-LCD-1.3-C under its prism cube, with its own firmware in [`head/`](../head/).

This README lives in `.github/` so that Xiaozhi's own `README.md` stays untouched and merges from upstream stay clean.

## Current milestone: both boards run

- The belly runs Xiaozhi built for the 4.3-inch board in Spanish (`es-ES`, wake word "Hi ESP"), with one fix to boot on ESP-IDF 6 (see [Syncing with Xiaozhi](#syncing-with-xiaozhi)). It joins your Wi-Fi and waits for the own server, which comes in a later milestone.
- The head shows Anduril, Narsil's earth-serpent sister, under the cube: a red alignment square for three seconds, then her face animated on black (floating, blinking, glowing gems), mirrored for the prism.

The boards are not connected to each other yet. Each one gets its own USB-C data cable.

## What you need on the PC

- [Docker Desktop](https://www.docker.com/products/docker-desktop/), to build. ESP-IDF itself runs in Espressif's image `espressif/idf:release-v6.1`, the `release/v6.1` branch that Xiaozhi requires.
- [esptool](https://github.com/espressif/esptool/releases), to flash from Windows: download `esptool-<version>-windows-amd64.zip` from the latest release and unzip it. Docker on Windows cannot reach USB serial ports, so flashing happens outside the container.

Find each board's COM port in Device Manager: unplug the board, plug it back in, and the port that disappears and comes back is the one. If no port appears, try another cable; charge-only cables have no data lines.

All commands below run in PowerShell from the root of this repository. They call esptool through `$esptool`; set it once per PowerShell window to where you unzipped it, for example:

```powershell
$esptool = "$env:USERPROFILE\Downloads\esptool-v5.7.0-windows-amd64\esptool-windows-amd64\esptool.exe"
```

## Belly

### 1. Check the chip revision

Plug the belly in through its Type-C port marked **USB to UART** (not the OTG one) and run, with your port:

```powershell
& $esptool --port COM5 chip-id
```

esptool prints the chip and its revision, for example `Chip type: ESP32-P4 (revision v1.3)`. That picks the build variant:

| Revision  | Variant                         |
| --------- | ------------------------------- |
| below v3  | `esp32-p4-wifi6-touch-lcd-4.3`  |
| v3.x      | `esp32-p4x-wifi6-touch-lcd-4.3` |

### 2. Build

Replace the `--name` value with your variant. `-c narsil.json` picks the bot's own build variants (see [Syncing with Xiaozhi](#syncing-with-xiaozhi)); without it the belly boots in a loop.

```powershell
docker run --rm -v ${PWD}:/project -w /project -e HOME=/tmp -e IDF_GIT_SAFE_DIR=/project `
  espressif/idf:release-v6.1 `
  python scripts/build.py waveshare/esp32-p4-wifi6-touch-lcd -c narsil.json --name esp32-p4-wifi6-touch-lcd-4.3 --language es-ES
```

The result is `build/merged-binary.bin`. The first build downloads the image and the components; on Windows it takes close to an hour, because Docker reads the mounted folder slowly. After a change of ESP-IDF version, run `idf.py fullclean` in the container before building again.

### 3. Flash

```powershell
& $esptool --port COM5 write-flash 0x0 build/merged-binary.bin
```

If the board does not answer, hold **BOOT**, press **RESET**, release **BOOT**, and try again.

### 4. First boot

1. Plug the speaker (8 Ω 2 W, GH1.25 plug) into the belly's speaker connector.
2. On your phone, join the Wi-Fi network `Xiaozhi-` followed by four characters.
3. Open `http://192.168.4.1`, choose your Wi-Fi network, enter its password and save.
4. Leave the **Advanced** tab's OTA URL empty for now. Without its own server the belly reaches Xiaozhi's official service, shows an activation code for [xiaozhi.me](https://xiaozhi.me) and waits there. That is the end of this milestone: the bot does not use a xiaozhi.me account. Once the own server exists (guide 4 of the workshop), its OTA URL goes in this field, for example `http://192.168.1.50:8003/xiaozhi/ota/`. The server address is saved on the device and never in this repository.
5. With the own server running, say "Hi ESP": the belly switches to listening and answers.

## Head

### 1. Build

```powershell
docker run --rm -v ${PWD}:/project -w /project/head -e HOME=/tmp -e IDF_GIT_SAFE_DIR=/project `
  espressif/idf:release-v6.1 `
  sh -c "idf.py set-target esp32s3 && idf.py build && idf.py merge-bin"
```

`set-target` is only needed the first time. The result is `head/build/merged-binary.bin`, in a few minutes.

### 2. Flash

```powershell
& $esptool --port COM6 write-flash 0x0 head/build/merged-binary.bin
```

### 3. Check the alignment

The head boots right after flashing, so the red square is usually gone before the cube is in place. Put the cube on the screen first, then unplug the head's USB cable and plug it back in. Look at it from the front, at eye level.

1. Turn the cube on the screen until the image looks bright from the front. A dim image means the cube is turned the wrong way: its diagonal face is throwing the reflection to another side. Only check with the cube in the bright position; from any other side, left, right, up and down can be swapped.
2. For three seconds Anduril sits in the middle with a red square in a corner.
3. The red square must appear in the **top-left** corner as you see it in the cube. In any other corner one or both mirror axes are wrong. Tell us which corner you see and the firmware gets adjusted.
4. Anduril's face is upright and centered, with no glowing rectangle around her and no band of noise at an edge. From the side you see the desk through the cube.
5. After the red square goes away she floats gently up and down, blinks every few seconds, and the gems on her hood pulse. Smooth motion with no tearing band means the frame rate holds.

If the colors look like a negative, or red and blue are swapped, report that too: both are one-line changes in `head/main/main.c`.

## Logs

esptool does not open a serial monitor. Any serial terminal at 115200 baud on the board's COM port shows the boot log, or run ESP-IDF's monitor through the serial bridge that ships next to `esptool.exe`:

```powershell
& (Join-Path (Split-Path $esptool) esp_rfc2217_server.exe) -v -p 4000 COM5
```

and, in another terminal:

```powershell
docker run --rm -it -v ${PWD}:/project -w /project -e HOME=/tmp -e IDF_GIT_SAFE_DIR=/project `
  espressif/idf:release-v6.1 `
  idf.py --port "rfc2217://host.docker.internal:4000?ign_set_control" monitor
```

Leave the monitor with `Ctrl+]`. For the head, share `COM6` instead and use `-w /project/head`.

## Syncing with Xiaozhi

Add Xiaozhi as the `upstream` remote once, then merge it whenever you want its changes:

```powershell
git remote add upstream https://github.com/78/xiaozhi-esp32
git fetch upstream
git merge upstream/main
```

Narsil's own changes go in new files or in `head/`, never over an existing board's configuration: Xiaozhi's custom board guide warns that OTA can replace a modified stock board with the official firmware.

The belly builds from `main/boards/waveshare/esp32-p4-wifi6-touch-lcd/narsil.json`, a Narsil-owned copy of the two 4.3-inch variants of that folder's `config.json` that adds `CONFIG_ESP_HOSTED_MEMPOOL_PREFER_SPIRAM=y`, as Xiaozhi's M5Stack Tab5 already does. Without it, ESP-Hosted cannot allocate its SDIO buffer pool in internal RAM on ESP-IDF 6 and the belly reboots in a loop with `assert failed: sdio_mempool_create`. Being a separate file, it never conflicts with upstream; after a merge, compare it with the 4.3-inch entries in `config.json` and copy over any change.

## License

MIT, like Xiaozhi (see [`LICENSE`](../LICENSE)). The head's art and where it comes from are described in [`head/README.md`](../head/README.md).
