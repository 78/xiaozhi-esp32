// Host-side tests for head/main/anduril.c.
// Build and run: gcc -std=c11 -Wall -Werror -Ihead/main head/tools/test_anduril.c head/main/anduril.c -lm

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "anduril.h"

static int failures;

#define CHECK(cond)                                                \
    do {                                                           \
        if (!(cond)) {                                             \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                            \
        }                                                          \
    } while (0)

static uint8_t *put16(uint8_t *p, uint16_t v)
{
    p[0] = v & 0xFF;
    p[1] = v >> 8;
    return p + 2;
}

// A 4 x 4 sprite: base pixels 0x1111, a 2 x 1 blink patch 0x2222 at (1, 1),
// and one 2 x 2 gem at (2, 2) whose mask covers only its top-left pixel.
static size_t make_art(uint8_t *buf)
{
    uint8_t *p = buf;
    memcpy(p, "ANDR", 4);
    p += 4;
    p = put16(p, 1);
    p = put16(p, 4);
    p = put16(p, 4);
    p = put16(p, 1);
    p = put16(p, 1);
    p = put16(p, 2);
    p = put16(p, 1);
    p = put16(p, 1);
    p = put16(p, 2);
    p = put16(p, 2);
    p = put16(p, 2);
    p = put16(p, 2);
    for (int i = 0; i < 16; i++) {
        *p++ = 0x11;
        *p++ = 0x11;
    }
    for (int i = 0; i < 2; i++) {
        *p++ = 0x22;
        *p++ = 0x22;
    }
    const uint8_t mask[4] = {1, 0, 0, 0};
    memcpy(p, mask, 4);
    p += 4;
    return (size_t)(p - buf);
}

static uint16_t *find_sprite(uint16_t *frame, int *x0, int *y0)
{
    for (int y = 0; y < ANDURIL_SCREEN; y++) {
        for (int x = 0; x < ANDURIL_SCREEN; x++) {
            if (frame[y * ANDURIL_SCREEN + x] != 0) {
                *x0 = x;
                *y0 = y;
                return &frame[y * ANDURIL_SCREEN + x];
            }
        }
    }
    return NULL;
}

static uint32_t first_ms(bool closed)
{
    for (uint32_t ms = 0; ms < 20000; ms += 10) {
        if (anduril_eyes_closed(ms) == closed) {
            return ms;
        }
    }
    return UINT32_MAX;
}

int main(void)
{
    uint8_t buf[256];
    size_t len = make_art(buf);
    anduril_art_t art;

    CHECK(anduril_load(&art, buf, len));
    CHECK(art.width == 4 && art.height == 4);
    CHECK(art.eyes.x == 1 && art.eyes.w == 2 && art.eyes.h == 1);
    CHECK(art.gem_count == 1 && art.gems[0].x == 2 && art.gems[0].w == 2);

    CHECK(!anduril_load(&art, buf, len - 1));
    buf[0] = 'X';
    CHECK(!anduril_load(&art, buf, len));
    buf[0] = 'A';
    CHECK(!anduril_load(&art, buf, 10));

    CHECK(anduril_load(&art, buf, len));
    static uint16_t frame[ANDURIL_SCREEN * ANDURIL_SCREEN];

    // Eyes open: every sprite pixel shows the base, except the glowing gem pixel.
    uint32_t open = first_ms(false);
    CHECK(open != UINT32_MAX);
    anduril_render(&art, open, frame);
    int x0 = -1, y0 = -1;
    uint16_t *s = find_sprite(frame, &x0, &y0);
    CHECK(s != NULL);
    if (s != NULL) {
        CHECK(x0 == (ANDURIL_SCREEN - 4) / 2);
        CHECK(s[1 * ANDURIL_SCREEN + 1] == 0x1111);
        CHECK(s[2 * ANDURIL_SCREEN + 3] == 0x1111);
        CHECK(s[3 * ANDURIL_SCREEN + 3] == 0x1111);
    }

    // Eyes closed: the blink patch replaces the eye rectangle only.
    uint32_t closed = first_ms(true);
    CHECK(closed != UINT32_MAX);
    anduril_render(&art, closed, frame);
    s = find_sprite(frame, &x0, &y0);
    CHECK(s != NULL);
    if (s != NULL) {
        CHECK(s[1 * ANDURIL_SCREEN + 1] == 0x2222);
        CHECK(s[1 * ANDURIL_SCREEN + 2] == 0x2222);
        CHECK(s[1 * ANDURIL_SCREEN + 0] == 0x1111);
        CHECK(s[2 * ANDURIL_SCREEN + 1] == 0x1111);
    }

    // Gems pulse: the masked pixel brightens over time, unmasked ones never change.
    uint16_t lo = 0xFFFF, hi = 0;
    for (uint32_t ms = 0; ms < 5000; ms += 50) {
        anduril_render(&art, ms, frame);
        s = find_sprite(frame, &x0, &y0);
        if (s == NULL) {
            continue;
        }
        uint16_t gem = s[2 * ANDURIL_SCREEN + 2];
        lo = gem < lo ? gem : lo;
        hi = gem > hi ? gem : hi;
        CHECK(s[2 * ANDURIL_SCREEN + 3] == 0x1111);
    }
    CHECK(hi > lo);

    // The face floats: the offset moves both ways and stays small.
    int min = 0, max = 0;
    for (uint32_t ms = 0; ms < 10000; ms += 20) {
        int off = anduril_float_offset(ms);
        min = off < min ? off : min;
        max = off > max ? off : max;
    }
    CHECK(min < 0 && max > 0);
    CHECK(min >= -8 && max <= 8);

    if (failures == 0) {
        printf("test_anduril: all checks passed\n");
    }
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
