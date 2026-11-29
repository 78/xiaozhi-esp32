// Renders Anduril's animation on the host with the head's own code, as raw
// 240 x 240 RGB565 big-endian frames on stdout, to preview it without hardware:
//
//   gcc -std=c11 -Ihead/main -o render head/tools/render-anduril.c head/main/anduril.c -lm
//   ./render head/main/anduril.bin 13 25 > frames.raw
//   ffmpeg -f rawvideo -pixel_format rgb565be -video_size 240x240 -framerate 25 -i frames.raw anduril.mp4

#include <stdio.h>
#include <stdlib.h>
#include "anduril.h"

int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "usage: render-anduril <anduril.bin> <seconds> <fps>\n");
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (f == NULL) {
        perror(argv[1]);
        return 1;
    }
    static uint8_t data[512 * 1024];
    size_t len = fread(data, 1, sizeof(data), f);
    fclose(f);

    anduril_art_t art;
    if (!anduril_load(&art, data, len)) {
        fprintf(stderr, "%s: not a valid anduril.bin\n", argv[1]);
        return 1;
    }
    int seconds = atoi(argv[2]);
    int fps = atoi(argv[3]);
    if (seconds <= 0 || fps <= 0) {
        fprintf(stderr, "seconds and fps must be positive\n");
        return 2;
    }
    static uint16_t frame[ANDURIL_SCREEN * ANDURIL_SCREEN];
    for (int i = 0; i < seconds * fps; i++) {
        anduril_render(&art, (uint32_t)(i * 1000 / fps), frame);
        fwrite(frame, sizeof(frame), 1, stdout);
    }
    return 0;
}
