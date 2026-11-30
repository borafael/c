#ifndef SOCCER_FLAGS_H
#define SOCCER_FLAGS_H

#include <stdint.h>

/* National teams. A flag is a square RGB image (see flag_images.h),
 * sampled at (x, y) in [0,1]^2 (x left to right, y top to bottom).
 */

typedef struct {
    const char *code;           /* "BRA" — what the scoreboard shows */
    const char *name;           /* "Brazil" */
    uint32_t    hud_rgb;        /* scoreboard colour, 0xRRGGBB */
    const unsigned char *image; /* FLAG_IMG_SIZE^2 RGB */
} country;

int            country_count(void);
const country *country_get(int i);
/* Case-insensitive lookup by code; -1 if unknown. */
int            country_find(const char *code);
/* Flag colour at (x, y), 0xRRGGBB. */
uint32_t       country_sample(const country *c, float x, float y);

#endif
