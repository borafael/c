#ifndef SOCCER_KIT_H
#define SOCCER_KIT_H

#include <stdint.h>
#include "vector.h"

/* Team kits for the sphere figures: shirt (with a pattern in a second
 * colour), shorts and socks, home and away per country. Our own designs
 * in each country's usual colours, no crests or makers' logos. The
 * plain spheres (figures off) keep wearing the flag. */

typedef enum {
    KIT_PLAIN,      /* trim on the collar only */
    KIT_STRIPES,    /* vertical stripes */
    KIT_HOOPS,      /* horizontal bands */
    KIT_SASH,       /* diagonal band, left shoulder to right hip */
    KIT_HALVES,     /* left / right halves (sleeves too) */
    KIT_CHECKS,     /* chequerboard */
    KIT_BAND,       /* one band across the chest */
} kit_pattern;

typedef struct {
    kit_pattern pattern;
    uint32_t    shirt, trim, shorts, socks;   /* 0xRRGGBB */
} kit;

/* What each side wears in one match: the home side its home kit, the
 * away side its home kit unless the shirts clash, then its away kit.
 * Keepers get a plain kit unlike either outfield shirt. */
typedef struct {
    kit outfield[2];
    kit keeper[2];
    int away_kit[2];    /* which of the country's kits (1 = away) */
} match_kits;

match_kits kits_for_match(int home_country, int away_country);

/* Shirt colour at body-space direction d (unit; x forward, y up, z the
 * wearer's right) on the chest sphere. */
uint32_t kit_shirt_at(const kit *k, vector d);

/* Sleeve colour, side 0 left / 1 right. */
uint32_t kit_sleeve(const kit *k, int side);

/* Number colour: white or near-black, whichever reads on the shirt. */
uint32_t kit_number_colour(const kit *k);

#endif
