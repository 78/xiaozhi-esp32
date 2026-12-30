# Custom text fonts

Fonts are generated with
[lv_font_conv](https://github.com/lvgl/lv_font_conv). There are two kinds in
this project:

- The built-in Noto Sans text font: generated once and shipped with the repo.
  The `basic` subset is compiled into the firmware, the `common` subset is a
  binary blob packed into the generated assets partition by
  `scripts/build_default_assets.py`. This pipeline is internal — its
  `--builtin_text_font` option takes a font symbol name (e.g.
  `font_noto_sans_basic_16_4`), not a font file you provide.
- A custom font: `lv_font_conv` writes a `.c` file that you compile with your
  board sources, next to the board code (see
  `main/boards/otto-robot/otto_icon_font.c` for a shipped example). It is part
  of the firmware image and never goes through `scripts/build_default_assets.py`.

## Always generate with `--no-compress`

`sdkconfig.defaults` builds LVGL with `CONFIG_LV_USE_FONT_COMPRESSED=n`, so
compressed glyph bitmaps have no decoder: the affected glyphs render as blank
areas and nothing is written to the log. `lv_font_conv` compresses by default
(`.bitmap_format = 1` or `2` in the generated `.c`), so pass `--no-compress`:

```
lv_font_conv --size 20 --bpp 4 --no-compress \
    --font NotoSansSC-Regular.ttf \
    -r 0x20-0x7F \
    --format lvgl \
    --lv-font-name builtin_text_font \
    -o builtin_text_font.c
```

(`--format lvgl` generates the `.c` form; `--lv-font-name` pins the symbol
name.)

A board can opt into compressed fonts by enabling
`CONFIG_LV_USE_FONT_COMPRESSED=y` in its `config.json` `sdkconfig_append`
(see `main/boards/zhengchen/cam/config.json`); on such a board generate the
font to match. Check a generated font afterwards with:

```
grep 'bitmap_format' builtin_text_font.c
```

A non-zero `.bitmap_format` means compressed bitmaps.
