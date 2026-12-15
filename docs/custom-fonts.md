# Custom text fonts

The built-in text font is a font file generated with
[lv_font_conv](https://github.com/lvgl/lv_font_conv) and packed into the
generated assets partition through `scripts/build_default_assets.py`:

```
./scripts/build_default_assets.py --sdkconfig <path> \
    --builtin_text_font <generated_font.c> ...
```

## Always generate with `--no-compress`

This project builds LVGL with `CONFIG_LV_USE_FONT_COMPRESSED=n`
(`sdkconfig.defaults`), so compressed glyph bitmaps have no decoder. A font
generated with RLE compression (`.bitmap_format = 1` or `2` in the generated
`.c` file) renders as blank glyphs: the screen shows no text (or falls back to
the tiny default font) and nothing is written to the log.

Generate the font with `--no-compress` (the same flag LVGL's own
`scripts/built_in_font/generate_all.py` uses):

```
lv_font_conv --size 20 --bpp 4 --no-compress \
    --font NotoSansSC-Regular.ttf \
    -r 0x20-0x7F \
    --format lvgl \
    -o builtin_text_font.c
```

To check a generated font afterwards, grep the `.c` file: a non-zero
`.bitmap_format` means compressed bitmaps:

```
grep 'bitmap_format' builtin_text_font.c
```

The assets build prints a `WARNING:` when the font passed to
`--builtin_text_font` stores compressed bitmaps.
