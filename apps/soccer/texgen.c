#include "texgen.h"
#include "hud.h"

#include <math.h>
#include <string.h>
#include <stdio.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static uint32_t argb(uint32_t rgb) { return 0xFF000000u | rgb; }

static uint32_t rgb3(int r, int g, int b) {
    if (r < 0) r = 0; if (r > 255) r = 255;
    if (g < 0) g = 0; if (g > 255) g = 255;
    if (b < 0) b = 0; if (b > 255) b = 255;
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static uint32_t hash2(uint32_t x, uint32_t y) {
    uint32_t h = x * 0x8DA6B343u ^ y * 0xD8163841u;
    h ^= h >> 13; h *= 0x5BD1E995u; h ^= h >> 15;
    return h;
}

/* ---------------------------------------------------------- Flag balls */

void tex_flag_sphere(uint32_t *out, const country *c) {
    for (int y = 0; y < SPHERE_TEX_H; y++) {
        float fy = ((float)y + 0.5f) / SPHERE_TEX_H;
        for (int x = 0; x < SPHERE_TEX_W; x++) {
            float u = ((float)x + 0.5f) / SPHERE_TEX_W;
            /* u = 0.5 is body +x (the facing direction): the middle of
             * the flag. Twice around, hoist to fly as u grows. */
            float fx = 2.0f * u - 0.5f;
            fx -= floorf(fx);
            out[y * SPHERE_TEX_W + x] = argb(country_sample(c, fx, fy));
        }
    }
}

/* Unit world direction of every texel, matching the renderer's uv_sphere:
 * u = atan2(z, x) / 2pi + 0.5, v = acos(y) / pi. */
static vector texel_dir[SPHERE_TEX_W * SPHERE_TEX_H];
static int texel_dir_ready;

static void texel_dir_init(void) {
    for (int y = 0; y < SPHERE_TEX_H; y++) {
        float t = ((float)y + 0.5f) / SPHERE_TEX_H * (float)M_PI;
        for (int x = 0; x < SPHERE_TEX_W; x++) {
            float p = (((float)x + 0.5f) / SPHERE_TEX_W - 0.5f) * 2.0f * (float)M_PI;
            texel_dir[y * SPHERE_TEX_W + x] = (vector){sinf(t) * cosf(p), cosf(t), sinf(t) * sinf(p)};
        }
    }
    texel_dir_ready = 1;
}

/* Fast atan2 / acos, a few thousandths of a radian off: well under one
 * texel (2pi / 128 = 0.049 rad). */
static float fast_atan2(float y, float x) {
    float ax = fabsf(x), ay = fabsf(y);
    float mx = ax > ay ? ax : ay, mn = ax > ay ? ay : ax;
    if (mx < 1e-12f) return 0.0f;
    float a = mn / mx, s = a * a;
    float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
    if (ay > ax) r = 1.57079637f - r;
    if (x < 0.0f) r = 3.14159274f - r;
    return y < 0.0f ? -r : r;
}

static float fast_acos(float x) {
    float ax = fabsf(x);
    if (ax > 1.0f) ax = 1.0f;
    float r = sqrtf(1.0f - ax) * (1.5707288f + ax * (-0.2121144f + ax * (0.0742610f - 0.0187293f * ax)));
    return x < 0.0f ? 3.14159274f - r : r;
}

void tex_rotated(uint32_t *out, const uint32_t *body, const vector axes[3]) {
    if (!texel_dir_ready) texel_dir_init();
    const float inv_2pi = 1.0f / (2.0f * (float)M_PI), inv_pi = 1.0f / (float)M_PI;
    for (int i = 0; i < SPHERE_TEX_W * SPHERE_TEX_H; i++) {
        vector n = texel_dir[i];
        float bx = vector_dot(n, axes[0]), by = vector_dot(n, axes[1]), bz = vector_dot(n, axes[2]);
        int ix = (int)((fast_atan2(bz, bx) * inv_2pi + 0.5f) * SPHERE_TEX_W);
        int iy = (int)(fast_acos(by) * inv_pi * SPHERE_TEX_H);
        if (ix >= SPHERE_TEX_W) ix -= SPHERE_TEX_W;
        if (ix < 0) ix = 0;
        if (iy >= SPHERE_TEX_H) iy = SPHERE_TEX_H - 1;
        out[i] = body[iy * SPHERE_TEX_W + ix];
    }
}

/* ------------------------------------------------------------ Kit shirt */

void tex_kit_sphere(uint32_t *out, const kit *k, int number) {
    if (!texel_dir_ready) texel_dir_init();
    for (int i = 0; i < SPHERE_TEX_W * SPHERE_TEX_H; i++)
        out[i] = argb(kit_shirt_at(k, texel_dir[i]));
    if (number < 1 || number > 99) return;

    /* The number, centred on the back (u = 0, wrapping) a little above
     * the middle, glyphs doubled: 10 x 14 texels a digit. A patterned
     * shirt gets an outline so it still reads on the stripes. */
    char digits[3];
    snprintf(digits, sizeof digits, "%d", number);
    int nd = (int)strlen(digits);
    const int S = 2, GW = 5 * S, GH = 7 * S, GAP = 2;
    int width = nd * GW + (nd - 1) * GAP;
    int x0 = -width / 2, y0 = SPHERE_TEX_H * 30 / 100;
    uint8_t ink[SPHERE_TEX_H][SPHERE_TEX_W];
    memset(ink, 0, sizeof ink);
    for (int d = 0; d < nd; d++) {
        const uint8_t *g = hud_glyph(digits[d]);
        for (int gy = 0; gy < GH; gy++)
            for (int gx = 0; gx < GW; gx++) {
                if (!(g[gy / S] & (0x10 >> (gx / S)))) continue;
                int x = (x0 + d * (GW + GAP) + gx + SPHERE_TEX_W) % SPHERE_TEX_W;
                ink[y0 + gy][x] = 1;
            }
    }
    uint32_t fg = argb(kit_number_colour(k));
    uint32_t edge = (fg & 0xFFFFFF) == 0xFFFFFF ? argb(0x16161C) : argb(0xFFFFFF);
    int outline = k->pattern != KIT_PLAIN;
    for (int y = 1; y < SPHERE_TEX_H - 1; y++)
        for (int x = 0; x < SPHERE_TEX_W; x++) {
            if (ink[y][x]) { out[y * SPHERE_TEX_W + x] = fg; continue; }
            if (!outline) continue;
            int xl = (x + SPHERE_TEX_W - 1) % SPHERE_TEX_W, xr = (x + 1) % SPHERE_TEX_W;
            if (ink[y - 1][x] || ink[y + 1][x] || ink[y][xl] || ink[y][xr])
                out[y * SPHERE_TEX_W + x] = edge;
        }
}

/* ---------------------------------------------------------------- Ball */

/* A truncated icosahedron's faces: pentagons centred on the 12 icosahedron
 * vertices, hexagons on the 20 dodecahedron vertices. A direction belongs
 * to the face whose plane a ray from the centre meets first, i.e. the
 * face maximising dot(n, d) / h with h that face's distance from the
 * centre. Using plain nearest-normal would draw the pentagons too big. */
#define BALL_FACES 32
static vector ball_n[BALL_FACES];
static float  ball_inv_h[BALL_FACES];
static int    ball_ready;

static void ball_init(void) {
    const float phi = (1.0f + sqrtf(5.0f)) * 0.5f;
    int n = 0;
    /* Cyclic permutations of (0, +-1, +-phi). */
    for (int perm = 0; perm < 3; perm++)
        for (int s1 = -1; s1 <= 1; s1 += 2)
            for (int s2 = -1; s2 <= 1; s2 += 2) {
                float a[3] = {0.0f, (float)s1, (float)s2 * phi};
                ball_n[n++] = vector_normalize((vector){a[perm], a[(perm + 1) % 3], a[(perm + 2) % 3]});
            }
    for (int sx = -1; sx <= 1; sx += 2)
        for (int sy = -1; sy <= 1; sy += 2)
            for (int sz = -1; sz <= 1; sz += 2)
                ball_n[n++] = vector_normalize((vector){(float)sx, (float)sy, (float)sz});
    for (int perm = 0; perm < 3; perm++)
        for (int s1 = -1; s1 <= 1; s1 += 2)
            for (int s2 = -1; s2 <= 1; s2 += 2) {
                /* (0, phi, 1/phi), not (0, 1/phi, phi): the dodecahedron
                 * dual to the icosahedron above, so each hexagon centre sits
                 * between three pentagon centres. */
                float a[3] = {0.0f, (float)s1 * phi, (float)s2 / phi};
                ball_n[n++] = vector_normalize((vector){a[perm], a[(perm + 1) % 3], a[(perm + 2) % 3]});
            }

    /* Face distances from the solid's vertices (edge 2): cyclic
     * permutations of (0, +-1, +-3phi), (+-1, +-(2+phi), +-2phi),
     * (+-phi, +-2, +-(2phi+1)). */
    const float base[3][3] = {
        {0.0f, 1.0f, 3.0f * phi}, {1.0f, 2.0f + phi, 2.0f * phi}, {phi, 2.0f, 2.0f * phi + 1.0f},
    };
    for (int f = 0; f < BALL_FACES; f++) {
        float h = 0.0f;
        for (int b = 0; b < 3; b++)
            for (int perm = 0; perm < 3; perm++)
                for (int s = 0; s < 8; s++) {
                    float a[3] = {base[b][0] * ((s & 1) ? -1.0f : 1.0f),
                                  base[b][1] * ((s & 2) ? -1.0f : 1.0f),
                                  base[b][2] * ((s & 4) ? -1.0f : 1.0f)};
                    vector v = {a[perm], a[(perm + 1) % 3], a[(perm + 2) % 3]};
                    float d = vector_dot(v, ball_n[f]);
                    if (d > h) h = d;
                }
        ball_inv_h[f] = 1.0f / h;
    }
    ball_ready = 1;
}

void tex_ball(uint32_t *out, const vector axes[3]) {
    if (!ball_ready) ball_init();
    if (!texel_dir_ready) texel_dir_init();
    for (int y = 0; y < SPHERE_TEX_H; y++) {
        for (int x = 0; x < SPHERE_TEX_W; x++) {
            vector n = texel_dir[y * SPHERE_TEX_W + x];
            vector b = {vector_dot(n, axes[0]), vector_dot(n, axes[1]), vector_dot(n, axes[2])};
            float best = -1e9f, second = -1e9f;
            int face = 0;
            for (int f = 0; f < BALL_FACES; f++) {
                float s = vector_dot(b, ball_n[f]) * ball_inv_h[f];
                if (s > best) { second = best; best = s; face = f; }
                else if (s > second) second = s;
            }
            uint32_t c;
            if (best - second < 0.006f) c = rgb3(70, 70, 76);          /* stitching */
            else if (face < 12)         c = rgb3(22, 22, 28);          /* pentagon */
            else                        c = rgb3(244, 244, 238);       /* hexagon */
            out[y * SPHERE_TEX_W + x] = c;
        }
    }
}

/* --------------------------------------------------------------- Pitch */

int tex_pitch_size(void) { return 1024; }

static int near(float v, float target, float hw) { return fabsf(v - target) < hw; }

void tex_pitch(uint32_t *out, int size, const pitch *p, float span) {
    const float hl = p->half_len, hw = p->half_wid;
    /* Keep lines at least ~2 texels wide so they survive minification. */
    float lw = fmaxf(0.12f, 2.2f * span / (float)size);
    float h = 0.5f * lw;
    float stripe = 2.0f * hl / 12.0f;
    for (int iy = 0; iy < size; iy++) {
        float z = ((float)iy + 0.5f) / (float)size * span;
        if (z >= 0.5f * span) z -= span;
        for (int ix = 0; ix < size; ix++) {
            float x = ((float)ix + 0.5f) / (float)size * span;
            if (x >= 0.5f * span) x -= span;

            float ax = hl - fabsf(x);   /* distance in from the nearest goal line */
            float az = fabsf(z);
            int inside = ax >= -h && az <= hw + h;
            int line = 0;
            if (inside) {
                if (near(az, hw, h) || near(ax, 0.0f, h)) line = 1;       /* touch / goal lines */
                if (near(x, 0.0f, h) && az <= hw) line = 1;               /* halfway */
                float rc = sqrtf(x * x + z * z);
                if (near(rc, p->circle_r, h) || rc < 0.22f) line = 1;     /* centre circle, spot */
                /* Penalty area and goal area. */
                if (ax <= p->box_depth + h && ax >= 0.0f &&
                    (near(az, p->box_half_w, h) || (near(ax, p->box_depth, h) && az <= p->box_half_w)))
                    line = 1;
                if (ax <= p->six_depth + h && ax >= 0.0f &&
                    (near(az, p->six_half_w, h) || (near(ax, p->six_depth, h) && az <= p->six_half_w)))
                    line = 1;
                float sx = ax - p->spot_dist;
                float rs = sqrtf(sx * sx + z * z);
                if (rs < 0.18f) line = 1;                                  /* penalty spot */
                if (near(rs, p->circle_r, h) && ax > p->box_depth + h) line = 1;   /* the D */
                float cx = ax, cz = hw - az;
                if (cx >= 0.0f && cz >= 0.0f && near(sqrtf(cx * cx + cz * cz), 1.0f, h)) line = 1;
            }

            uint32_t nz = hash2((uint32_t)ix, (uint32_t)iy);
            int jitter = (int)(nz & 15) - 8;
            if (line) {
                out[iy * size + ix] = rgb3(236 + jitter / 3, 240 + jitter / 3, 232 + jitter / 3);
                continue;
            }
            int band = (int)floorf((x + hl) / stripe);
            int light = (band & 1) == 0;
            int r = light ? 64 : 54, g = light ? 150 : 134, b = light ? 62 : 54;
            if (!(ax >= 0.0f && az <= hw)) { r -= 8; g -= 18; b -= 8; }   /* run-off */
            out[iy * size + ix] = rgb3(r + jitter / 2, g + jitter, b + jitter / 2);
        }
    }
}
