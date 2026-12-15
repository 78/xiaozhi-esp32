# Custom assets: the assets partition

The `assets` partition (subtype `spiffs`, label `assets`) stores
network-loadable content: speech recognition models, the text font, emoji
images and other bundled files. The `v2` partition tables define it; its
address depends on the flash size, for example:

- `partitions/v2/16m.csv`: `assets` at `0x800000`, 8M
- `partitions/v2/8m.csv`: `assets` at `0x600000`, 2M

Always read the offset from the partition table your board builds with.

## What flashing does to your assets

A device with custom assets (a wake word model, a custom font, a GIF) keeps
them across normal updates — except for merged images:

| Method | Assets partition |
|---|---|
| `xiaozhi.bin` flashed to the OTA slot (`0x20000`) | untouched |
| OTA update | untouched |
| `merged.bin` flashed at `0x0` | **overwritten with the stock assets from the build** |
| `assets.bin` flashed at the assets offset | replaced with your image |

So after flashing a `merged.bin`, re-flash your custom assets:

```
esptool write_flash 0x0 merged.bin
esptool write_flash 0x800000 assets.bin
```

(The second offset is for the 16MB `v2/16m.csv` layout.)

## Container format

The assets image is a flat container written to the partition:

- header (12 bytes): `file_num` (u32), `checksum` (u32), `table_len` (u32);
- file table: `file_num` packed entries of 44 bytes:
  `asset_name[32]`, `asset_size` (u32), `asset_offset` (u32),
  `asset_width` (u16), `asset_height` (u16);
- data area: each file preceded by a 2-byte magic (`0x5A5A`).

One of the files is `index.json`, the manifest read by the firmware:

- `version`: 1
- `srmodels`: speech recognition models file (e.g. `srmodels.bin`)
- `text_font`, `text_font_meta`: the font file and its
  `charset`/`size`/`bpp`/`bundle`
- `emoji_collection`: emoji image files
- `extra_files`: additional bundled files
- `multinet_model`: the MultiNet speech model entry
