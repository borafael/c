#include "flags.h"
#include "flag_images.h"

#include <ctype.h>

/* Flags are wrapped twice around a sphere (see texgen.c), so one flag
 * covers 180 degrees of longitude by 180 of latitude: on the ball it is
 * square. The images are therefore the square (1x1) designs of
 * lipis/flag-icons, which re-lay emblems for a square field instead of
 * squashing the official 3:2 artwork. */

uint32_t country_sample(const country *c, float x, float y) {
    int ix = (int)(x * FLAG_IMG_SIZE), iy = (int)(y * FLAG_IMG_SIZE);
    if (ix < 0) ix = 0; if (ix >= FLAG_IMG_SIZE) ix = FLAG_IMG_SIZE - 1;
    if (iy < 0) iy = 0; if (iy >= FLAG_IMG_SIZE) iy = FLAG_IMG_SIZE - 1;
    const unsigned char *p = c->image + (iy * FLAG_IMG_SIZE + ix) * 3;
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | (uint32_t)p[2];
}

static const country COUNTRIES[] = {
    {"BRA", "Brazil",      0xFEDF00, flag_img_br},
    {"ARG", "Argentina",   0x74ACDF, flag_img_ar},
    {"GER", "Germany",     0xFFCE00, flag_img_de},
    {"FRA", "France",      0x4C6FE0, flag_img_fr},
    {"ITA", "Italy",       0x2FBF6A, flag_img_it},
    {"ESP", "Spain",       0xF1BF00, flag_img_es},
    {"ENG", "England",     0xFFFFFF, flag_img_gb_eng},
    {"NED", "Netherlands", 0xFF8C1A, flag_img_nl},
    {"POR", "Portugal",    0xDA291C, flag_img_pt},
    {"BEL", "Belgium",     0xEF3340, flag_img_be},
    {"URU", "Uruguay",     0x7FB3E8, flag_img_uy},
    {"CRO", "Croatia",     0xFF4040, flag_img_hr},
    {"MEX", "Mexico",      0x2FA36B, flag_img_mx},
    {"USA", "USA",         0x8FA2FF, flag_img_us},
    {"JPN", "Japan",       0xFF3B5C, flag_img_jp},
    {"KOR", "Korea",       0xFF5A66, flag_img_kr},
    {"SWE", "Sweden",      0xFECC00, flag_img_se},
    {"DEN", "Denmark",     0xFF4D5E, flag_img_dk},
    {"MAR", "Morocco",     0x2FBF6A, flag_img_ma},
    {"SEN", "Senegal",     0xFDEF42, flag_img_sn},
    {"GHA", "Ghana",       0xFCD116, flag_img_gh},
    {"NGA", "Nigeria",     0x2FBF6A, flag_img_ng},
};

int country_count(void) {
    return (int)(sizeof COUNTRIES / sizeof COUNTRIES[0]);
}

const country *country_get(int i) {
    if (i < 0 || i >= country_count()) return &COUNTRIES[0];
    return &COUNTRIES[i];
}

int country_find(const char *code) {
    for (int i = 0; i < country_count(); i++) {
        const char *a = COUNTRIES[i].code, *b = code;
        while (*a && *b && toupper((unsigned char)*a) == toupper((unsigned char)*b)) { a++; b++; }
        if (!*a && !*b) return i;
    }
    return -1;
}
