#include "anduril.h"
#include <math.h>
#include <string.h>

#define HEADER         20
#define GEM_HEADER     8
#define FLOAT_PX       5
#define FLOAT_MS       3200
#define BLINK_MS       4300
#define BLINK_LEN_MS   150
#define GEM_MS         2400
#define GEM_MAX_LIGHT  150  // out of 256: how close to white the gems get
#define PI             3.14159265f

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static bool inside(anduril_rect_t r, uint16_t w, uint16_t h)
{
    return r.w > 0 && r.h > 0 && r.x + r.w <= w && r.y + r.h <= h;
}

static anduril_rect_t read_rect(const uint8_t *p)
{
    return (anduril_rect_t){get16(p), get16(p + 2), get16(p + 4), get16(p + 6)};
}

bool anduril_load(anduril_art_t *art, const uint8_t *data, size_t len)
{
    if (len < HEADER || memcmp(data, "ANDR", 4) != 0 || get16(data + 4) != 1) {
        return false;
    }
    memset(art, 0, sizeof(*art));
    art->width = get16(data + 6);
    art->height = get16(data + 8);
    art->eyes = read_rect(data + 10);
    art->gem_count = get16(data + 18);
    if (art->width == 0 || art->height == 0 || art->width > ANDURIL_SCREEN ||
        art->height > ANDURIL_SCREEN || !inside(art->eyes, art->width, art->height) ||
        art->gem_count > ANDURIL_MAX_GEMS || len < HEADER + (size_t)art->gem_count * GEM_HEADER) {
        return false;
    }

    size_t need = HEADER + (size_t)art->gem_count * GEM_HEADER;
    for (int i = 0; i < art->gem_count; i++) {
        art->gems[i] = read_rect(data + HEADER + i * GEM_HEADER);
        if (!inside(art->gems[i], art->width, art->height)) {
            return false;
        }
    }
    size_t base = need;
    need += (size_t)art->width * art->height * 2;
    size_t blink = need;
    need += (size_t)art->eyes.w * art->eyes.h * 2;
    size_t masks = need;
    for (int i = 0; i < art->gem_count; i++) {
        need += (size_t)art->gems[i].w * art->gems[i].h;
    }
    if (len != need) {
        return false;
    }

    art->base = data + base;
    art->blink = data + blink;
    for (int i = 0; i < art->gem_count; i++) {
        art->gem_masks[i] = data + masks;
        masks += (size_t)art->gems[i].w * art->gems[i].h;
    }
    return true;
}

int anduril_float_offset(uint32_t ms)
{
    return (int)lroundf(FLOAT_PX * sinf(2 * PI * (float)(ms % FLOAT_MS) / FLOAT_MS));
}

bool anduril_eyes_closed(uint32_t ms)
{
    uint32_t cycle = ms / BLINK_MS;
    uint32_t phase = ms % BLINK_MS;
    uint32_t blink = BLINK_MS - 300;
    bool closed = phase >= blink && phase < blink + BLINK_LEN_MS;
    // Every third blink is a double blink.
    bool second = cycle % 3 == 2 && phase >= blink - 300 && phase < blink - 300 + BLINK_LEN_MS;
    return closed || second;
}

static int gem_light(uint32_t ms)
{
    float k = (1 - cosf(2 * PI * (float)(ms % GEM_MS) / GEM_MS)) / 2;
    return (int)(k * GEM_MAX_LIGHT);
}

// Pixels are stored as RGB565 big-endian bytes; the panel wants that same
// byte order in memory, so rows are copied as-is.
static void put_row(uint16_t *dst, const uint8_t *src, int count)
{
    memcpy(dst, src, (size_t)count * 2);
}

static void lighten(uint16_t *dst, const uint8_t *src, int light)
{
    uint16_t c = (uint16_t)(src[0] << 8 | src[1]);
    int r = c >> 11, g = (c >> 5) & 0x3F, b = c & 0x1F;
    r += (31 - r) * light / 256;
    g += (63 - g) * light / 256;
    b += (31 - b) * light / 256;
    c = (uint16_t)(r << 11 | g << 5 | b);
    uint8_t out[2] = {(uint8_t)(c >> 8), (uint8_t)c};
    memcpy(dst, out, 2);
}

void anduril_render(const anduril_art_t *art, uint32_t ms, uint16_t *frame)
{
    memset(frame, 0, ANDURIL_SCREEN * ANDURIL_SCREEN * 2);
    int x0 = (ANDURIL_SCREEN - art->width) / 2;
    int y0 = (ANDURIL_SCREEN - art->height) / 2 + anduril_float_offset(ms);
    bool closed = anduril_eyes_closed(ms);
    int light = gem_light(ms);
    const anduril_rect_t *e = &art->eyes;

    for (int y = 0; y < art->height; y++) {
        int sy = y0 + y;
        if (sy < 0 || sy >= ANDURIL_SCREEN) {
            continue;
        }
        uint16_t *row = &frame[sy * ANDURIL_SCREEN + x0];
        put_row(row, art->base + (size_t)y * art->width * 2, art->width);
        if (closed && y >= e->y && y < e->y + e->h) {
            put_row(row + e->x, art->blink + (size_t)(y - e->y) * e->w * 2, e->w);
        }
        for (int i = 0; i < art->gem_count; i++) {
            const anduril_rect_t *g = &art->gems[i];
            if (y < g->y || y >= g->y + g->h) {
                continue;
            }
            const uint8_t *mask = art->gem_masks[i] + (size_t)(y - g->y) * g->w;
            for (int x = 0; x < g->w; x++) {
                if (mask[x]) {
                    size_t at = (size_t)y * art->width + g->x + x;
                    lighten(&row[g->x + x], art->base + at * 2, light);
                }
            }
        }
    }
}
