#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Anduril's art as packed by head/tools/make-anduril.py. Pure C, no ESP-IDF,
// so the same code renders on the head and in host-side tests.

#define ANDURIL_SCREEN   240
#define ANDURIL_MAX_GEMS 4

typedef struct {
    uint16_t x, y, w, h;
} anduril_rect_t;

typedef struct {
    uint16_t width, height;
    const uint8_t *base;  // width * height RGB565 big-endian pixels
    anduril_rect_t eyes;
    const uint8_t *blink;  // eyes.w * eyes.h RGB565 big-endian pixels
    uint16_t gem_count;
    anduril_rect_t gems[ANDURIL_MAX_GEMS];
    const uint8_t *gem_masks[ANDURIL_MAX_GEMS];  // gems[i].w * gems[i].h bytes
} anduril_art_t;

// Parses anduril.bin. Returns false if the data is truncated or malformed.
bool anduril_load(anduril_art_t *art, const uint8_t *data, size_t len);

// Draws the frame at `ms` milliseconds into a 240 x 240 buffer of
// byte-swapped RGB565 pixels (the panel's order): the face floats up and
// down, blinks, and its gems pulse.
void anduril_render(const anduril_art_t *art, uint32_t ms, uint16_t *frame);

// Animation timing, exposed for tests.
int anduril_float_offset(uint32_t ms);
bool anduril_eyes_closed(uint32_t ms);
