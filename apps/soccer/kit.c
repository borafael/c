#include "kit.h"
#include "flags.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Home and away per country, in flags.c order. */
static const struct { const char *code; kit home, away; } KITS[] = {
    {"BRA", {KIT_PLAIN,   0xF7D117, 0x1E8E3E, 0x1B3FA0, 0xFFFFFF}, {KIT_PLAIN,   0x1B3FA0, 0xF7D117, 0xFFFFFF, 0x1B3FA0}},
    {"ARG", {KIT_STRIPES, 0xFFFFFF, 0x74ACDF, 0x1A1A22, 0xFFFFFF}, {KIT_PLAIN,   0x1C2541, 0x74ACDF, 0x1C2541, 0x1C2541}},
    {"GER", {KIT_PLAIN,   0xF4F4F4, 0x1A1A1A, 0x1A1A1A, 0xF4F4F4}, {KIT_BAND,    0x1F5E3B, 0xF4F4F4, 0xF4F4F4, 0x1F5E3B}},
    {"FRA", {KIT_PLAIN,   0x1D2A5C, 0xE03A3E, 0xFFFFFF, 0xE03A3E}, {KIT_PLAIN,   0xF4F4F4, 0x1D2A5C, 0x1D2A5C, 0xF4F4F4}},
    {"ITA", {KIT_PLAIN,   0x1E66C8, 0xFFFFFF, 0xFFFFFF, 0x1E66C8}, {KIT_PLAIN,   0xF4F4F4, 0x1E66C8, 0x1E66C8, 0xF4F4F4}},
    {"ESP", {KIT_PLAIN,   0xC8102E, 0xF1BF00, 0x1C2541, 0xC8102E}, {KIT_SASH,    0xF4F4F4, 0xC8102E, 0xF4F4F4, 0xF4F4F4}},
    {"ENG", {KIT_PLAIN,   0xFFFFFF, 0x1C2541, 0x1C2541, 0xFFFFFF}, {KIT_PLAIN,   0xC8102E, 0xFFFFFF, 0xC8102E, 0xC8102E}},
    {"NED", {KIT_PLAIN,   0xFF7A00, 0x1A1A22, 0x1A1A22, 0xFF7A00}, {KIT_PLAIN,   0x1C2D6B, 0xFF7A00, 0x1C2D6B, 0x1C2D6B}},
    {"POR", {KIT_PLAIN,   0xB3122E, 0x1E7A3C, 0x1E7A3C, 0xB3122E}, {KIT_SASH,    0xF4F4F4, 0x1E7A3C, 0xF4F4F4, 0xF4F4F4}},
    {"BEL", {KIT_PLAIN,   0xD7263D, 0xF6C800, 0x1A1A1A, 0xD7263D}, {KIT_PLAIN,   0xF4F4F4, 0xD7263D, 0xF4F4F4, 0xF4F4F4}},
    {"URU", {KIT_PLAIN,   0x6FB1E8, 0x1A1A22, 0x1A1A22, 0x1A1A22}, {KIT_PLAIN,   0xF4F4F4, 0x6FB1E8, 0xF4F4F4, 0xF4F4F4}},
    {"CRO", {KIT_CHECKS,  0xFFFFFF, 0xE02A2A, 0xFFFFFF, 0x1E3C8C}, {KIT_PLAIN,   0x1C2541, 0xE02A2A, 0x1C2541, 0x1C2541}},
    {"MEX", {KIT_PLAIN,   0x0F7A45, 0xFFFFFF, 0xFFFFFF, 0xC8102E}, {KIT_PLAIN,   0x1A1A1A, 0x0F7A45, 0x1A1A1A, 0x1A1A1A}},
    {"USA", {KIT_PLAIN,   0xFFFFFF, 0xB22234, 0x1C2541, 0xFFFFFF}, {KIT_HOOPS,   0x1C2541, 0xB22234, 0x1C2541, 0x1C2541}},
    {"JPN", {KIT_PLAIN,   0x1B2F80, 0xE60026, 0x1B2F80, 0x1B2F80}, {KIT_PLAIN,   0xF4F4F4, 0x1B2F80, 0xF4F4F4, 0xF4F4F4}},
    {"KOR", {KIT_PLAIN,   0xD7182A, 0x1A1A22, 0x1A1A22, 0xD7182A}, {KIT_PLAIN,   0xF4F4F4, 0xD7182A, 0x1A1A22, 0xF4F4F4}},
    {"SWE", {KIT_PLAIN,   0xFECC00, 0x1D5BA8, 0x1D5BA8, 0xFECC00}, {KIT_PLAIN,   0x1D5BA8, 0xFECC00, 0x1D5BA8, 0x1D5BA8}},
    {"DEN", {KIT_PLAIN,   0xC8102E, 0xFFFFFF, 0xFFFFFF, 0xC8102E}, {KIT_HALVES,  0xF4F4F4, 0x1C2541, 0x1C2541, 0xF4F4F4}},
    {"MAR", {KIT_PLAIN,   0xC1272D, 0x006233, 0x006233, 0xC1272D}, {KIT_PLAIN,   0xF4F4F4, 0xC1272D, 0xF4F4F4, 0xF4F4F4}},
    {"SEN", {KIT_PLAIN,   0xFFFFFF, 0x00853F, 0xFFFFFF, 0x00853F}, {KIT_PLAIN,   0x00853F, 0xFDEF42, 0x00853F, 0x00853F}},
    {"GHA", {KIT_BAND,    0xFFFFFF, 0x1A1A1A, 0xFFFFFF, 0xFFFFFF}, {KIT_BAND,    0x1A1A1A, 0xFCD116, 0x1A1A1A, 0x1A1A1A}},
    {"NGA", {KIT_HOOPS,   0x008751, 0xB8E986, 0x008751, 0x008751}, {KIT_PLAIN,   0xF4F4F4, 0x008751, 0xF4F4F4, 0x008751}},
};

/* Keeper shirts to choose from: colours no outfield kit uses much. */
static const uint32_t KEEPER[] = {0xB6E21A, 0x7A2BBF, 0x1A1A1A, 0xFF5FA2, 0x22C7C7, 0x8A8F99};

static const kit *kit_of(int c, int away) {
    const char *code = country_get(c)->code;
    for (size_t i = 0; i < sizeof KITS / sizeof KITS[0]; i++)
        if (!strcmp(KITS[i].code, code)) return away ? &KITS[i].away : &KITS[i].home;
    return away ? &KITS[0].away : &KITS[0].home;
}

/* Squared "redmean" distance: a cheap approximation of how different two
 * colours look (unlike plain RGB distance it doesn't call yellow and
 * pink close just because both are bright). */
static float dist2(uint32_t a, uint32_t b) {
    float r1 = (float)((a >> 16) & 255), r2 = (float)((b >> 16) & 255);
    float dr = r1 - r2;
    float dg = (float)((a >> 8) & 255) - (float)((b >> 8) & 255);
    float db = (float)(a & 255) - (float)(b & 255);
    float rm = 0.5f * (r1 + r2);
    return (2.0f + rm / 256.0f) * dr * dr + 4.0f * dg * dg + (2.0f + (255.0f - rm) / 256.0f) * db * db;
}

static uint32_t mix(uint32_t a, uint32_t b, float t) {
    uint32_t o = 0;
    for (int s = 0; s <= 16; s += 8) {
        float x = (float)((a >> s) & 255), y = (float)((b >> s) & 255);
        o |= (uint32_t)(x + (y - x) * t + 0.5f) << s;
    }
    return o;
}

/* How a shirt reads from a distance: its main colour, pulled toward the
 * trim by how much of the shirt the pattern covers. */
static uint32_t look(const kit *k) {
    static const float COVER[] = {0.05f, 0.5f, 0.5f, 0.25f, 0.5f, 0.5f, 0.25f};
    return mix(k->shirt, k->trim, COVER[k->pattern]);
}

/* Below this the two shirts are hard to tell apart on a sunny pitch. */
#define CLASH (180.0f * 180.0f)

match_kits kits_for_match(int home, int away) {
    match_kits mk;
    memset(&mk, 0, sizeof mk);
    mk.outfield[0] = *kit_of(home, 0);
    const kit *ah = kit_of(away, 0), *aa = kit_of(away, 1);
    float dh = dist2(look(&mk.outfield[0]), look(ah)), da = dist2(look(&mk.outfield[0]), look(aa));
    mk.away_kit[1] = dh < CLASH && da > dh;
    mk.outfield[1] = mk.away_kit[1] ? *aa : *ah;

    /* Keepers: the palette colour furthest from both shirts (and from
     * the other keeper). */
    for (int t = 0; t < 2; t++) {
        uint32_t best = KEEPER[0];
        float best_d = -1.0f;
        for (size_t i = 0; i < sizeof KEEPER / sizeof KEEPER[0]; i++) {
            float d = fminf(dist2(KEEPER[i], look(&mk.outfield[0])), dist2(KEEPER[i], look(&mk.outfield[1])));
            if (t == 1) d = fminf(d, dist2(KEEPER[i], mk.keeper[0].shirt));
            if (d > best_d) { best_d = d; best = KEEPER[i]; }
        }
        uint32_t dark = mix(best, 0x000000, 0.45f);
        mk.keeper[t] = (kit){KIT_PLAIN, best, dark, dark, best};
    }
    return mk;
}

uint32_t kit_shirt_at(const kit *k, vector d) {
    if (d.y > 0.9f) return k->trim;   /* collar */
    float ang = atan2f(d.z, d.x);     /* round the body, 0 = front */
    int alt = 0;
    switch (k->pattern) {
    case KIT_PLAIN:   break;
    case KIT_STRIPES: alt = (int)floorf(ang / (2.0f * (float)M_PI) * 12.0f + 64.5f) & 1; break;
    case KIT_HOOPS:   alt = (int)floorf((d.y + 1.0f) * 3.5f) & 1; break;
    case KIT_SASH:    alt = fabsf(d.y + 0.85f * d.z) < 0.22f; break;
    case KIT_HALVES:  alt = d.z > 0.0f; break;
    case KIT_CHECKS:  alt = ((int)floorf(ang / (2.0f * (float)M_PI) * 16.0f + 64.0f) +
                             (int)floorf((d.y + 1.0f) * 4.0f)) & 1; break;
    case KIT_BAND:    alt = fabsf(d.y - 0.3f) < 0.16f; break;
    }
    return alt ? k->trim : k->shirt;
}

uint32_t kit_sleeve(const kit *k, int side) {
    return k->pattern == KIT_HALVES && side == 1 ? k->trim : k->shirt;
}

uint32_t kit_number_colour(const kit *k) {
    uint32_t c = k->pattern == KIT_PLAIN || k->pattern == KIT_SASH || k->pattern == KIT_BAND
               ? k->shirt : look(k);
    float lum = 0.3f * (float)((c >> 16) & 255) + 0.59f * (float)((c >> 8) & 255) + 0.11f * (float)(c & 255);
    return lum > 150.0f ? 0x16161C : 0xFFFFFF;
}
