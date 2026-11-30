#include "render.h"
#include "hud.h"
#include "matrix.h"

#include <math.h>
#include <stdio.h>

#define FOV ((float)M_PI / 2.5f)

/* ------------------------------------------------------------------ Sky */

#define SKY_W 1024
#define SKY_H 512
static uint32_t sky_px[SKY_W * SKY_H];

static uint32_t hash32(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

static float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }

/* Value noise on the integer lattice, smoothly interpolated: 0..1. */
static float lattice(int x, int y, int z) {
    uint32_t h = hash32((uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u);
    return (float)(h & 0xFFFF) / 65535.0f;
}

static float noise3(vector p) {
    int xi = (int)floorf(p.x), yi = (int)floorf(p.y), zi = (int)floorf(p.z);
    float fx = p.x - (float)xi, fy = p.y - (float)yi, fz = p.z - (float)zi;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy); fz = fz * fz * (3 - 2 * fz);
    float v[2][2][2];
    for (int k = 0; k < 8; k++) v[k & 1][(k >> 1) & 1][k >> 2] = lattice(xi + (k & 1), yi + ((k >> 1) & 1), zi + (k >> 2));
    float x00 = v[0][0][0] + (v[1][0][0] - v[0][0][0]) * fx, x10 = v[0][1][0] + (v[1][1][0] - v[0][1][0]) * fx;
    float x01 = v[0][0][1] + (v[1][0][1] - v[0][0][1]) * fx, x11 = v[0][1][1] + (v[1][1][1] - v[0][1][1]) * fx;
    float y0 = x00 + (x10 - x00) * fy, y1 = x01 + (x11 - x01) * fy;
    return y0 + (y1 - y0) * fz;
}

static float fbm3(vector p) {
    return 0.55f * noise3(p) + 0.3f * noise3(vector_scale(p, 2.1f)) + 0.15f * noise3(vector_scale(p, 4.3f));
}

/* Equirectangular starfield: deep blue-black, a faint violet band where
 * a galaxy would be (with more stars in it), stars of a few colours. */
void render_init(void) {
    static int done;
    if (done) return;
    done = 1;
    const vector band_n = vector_normalize((vector){0.3f, 0.9f, -0.35f});
    for (int y = 0; y < SKY_H; y++) {
        float th = ((float)y + 0.5f) / SKY_H * (float)M_PI;
        for (int x = 0; x < SKY_W; x++) {
            float ph = ((float)x + 0.5f) / SKY_W * 2.0f * (float)M_PI;
            vector d = {sinf(th) * cosf(ph), cosf(th), sinf(th) * sinf(ph)};
            float b = vector_dot(d, band_n);
            float band = expf(-b * b * 18.0f);
            /* Wispy: break the band up with smooth value noise on the
             * direction (no seams, no squares). */
            float wisp = 0.45f + 0.55f * fbm3(vector_scale(d, 5.0f));
            float r = 6 + 34 * band * wisp, g = 6 + 16 * band * wisp, bl = 16 + 46 * band * wisp;
            uint32_t h = hash32((uint32_t)(y * SKY_W + x) * 2654435761u + 12345u);
            /* Rows near the poles are squashed: thin the stars there. */
            float density = (0.0045f + 0.010f * band) * sinf(th);
            if ((float)(h & 0xFFFF) / 65536.0f < density) {
                float k = 0.35f + 0.65f * (float)((h >> 16) & 255) / 255.0f;
                k = k * k;
                int tint = (h >> 24) % 5;
                float sr = 1, sg = 1, sb = 1;
                if (tint == 0) { sr = 0.75f; sg = 0.85f; }          /* blue */
                else if (tint == 1) { sb = 0.7f; sg = 0.9f; }       /* warm */
                r += 255 * k * sr; g += 255 * k * sg; bl += 255 * k * sb;
            }
            uint32_t R = (uint32_t)(clamp01(r / 255) * 255), G = (uint32_t)(clamp01(g / 255) * 255),
                     B = (uint32_t)(clamp01(bl / 255) * 255);
            sky_px[y * SKY_W + x] = 0xFF000000u | R << 16 | G << 8 | B;
        }
    }
}

/* ------------------------------------------------------------- Helpers */

static int unlit_mat(scene *s, scene_color c) {
    scene_material m = scene_material_default();
    m.albedo = c;
    m.unlit = 1;
    return scene_add_material(s, m);
}

static int textured(scene *s, scene_color a, scene_color b, scene_tex_kind k, float scale,
                    float refl) {
    scene_material m = scene_material_default();
    m.albedo = a;
    m.albedo2 = b;
    m.tex_kind = k;
    m.tex_scale = scale;
    m.reflectivity = refl;
    return scene_add_material(s, m);
}

/* ------------------------------------------------------------- Planets */

static void draw_planet(scene *s, const planet *p, int i) {
    int m;
    switch (p->look) {
    case LOOK_MOSS:
        m = textured(s, (scene_color){112, 186, 110}, (scene_color){34, 88, 74}, SCENE_TEX_CELLS, 0.9f, 0.04f);
        break;
    case LOOK_ICE:
        m = textured(s, (scene_color){220, 236, 250}, (scene_color){120, 170, 220}, SCENE_TEX_CRACKS, 1.2f, 0.25f);
        break;
    case LOOK_ROCK:
        m = textured(s, (scene_color){176, 96, 70}, (scene_color){96, 50, 44}, SCENE_TEX_NOISE, 3.0f, 0.02f);
        break;
    case LOOK_GAS:
    default: {
        /* Bands around a tilted axis: the texture lives in the planet's
         * own frame (world_to_obj), and so does the ring. */
        scene_material g = scene_material_default();
        g.albedo = (scene_color){226, 178, 120};
        g.albedo2 = (scene_color){150, 92, 70};
        g.tex_kind = SCENE_TEX_STRIPES;
        g.tex_scale = p->r * 0.16f;
        vector tilt = {0.0f, 0.35f, 0.42f};
        g.world_to_obj = mat4_affine_inverse(mat4_trs(p->c, tilt, (vector){1, 1, 1}));
        m = scene_add_material(s, g);
        if (p->ring) {
            vector axis = mat4_transform_dir(mat4_rotate_xyz(tilt), (vector){1, 0, 0});
            int mr = textured(s, (scene_color){200, 180, 150}, (scene_color){130, 110, 96},
                              SCENE_TEX_NONE, 1.0f, 0.0f);
            static const float R[3] = {1.45f, 1.62f, 1.78f}, T[3] = {0.035f, 0.05f, 0.03f};
            for (int k = 0; k < 3; k++)
                scene_add_torus(s, (scene_torus){.center = p->c, .axis = axis,
                                                 .major_radius = p->r * R[k],
                                                 .minor_radius = p->r * T[k], .material = mr});
        }
        break;
    }
    }
    (void)i;
    scene_add_sphere(s, (scene_sphere){.center = p->c, .radius = p->r, .material = m});
}

/* --------------------------------------------------------------- Props */

static void draw_props(scene *s, const world *w) {
    int m_rock = textured(s, (scene_color){120, 118, 128}, (scene_color){70, 70, 82}, SCENE_TEX_NOISE, 0.5f, 0.05f);
    int m_cry[2] = {unlit_mat(s, (scene_color){90, 240, 255}), unlit_mat(s, (scene_color){255, 110, 230})};
    int m_post = textured(s, (scene_color){210, 214, 226}, (scene_color){210, 214, 226}, SCENE_TEX_NONE, 1, 0.3f);
    float pulse = 0.5f + 0.5f * sinf(w->t * 3.0f);
    int m_lamp = unlit_mat(s, (scene_color){255, (uint8_t)(170 + 60 * pulse), 60});
    for (int i = 0; i < w->n_props; i++) {
        const prop *p = &w->props[i];
        switch (p->kind) {
        case PROP_BOULDER:
            scene_add_sphere(s, (scene_sphere){.center = p->p, .radius = p->r, .material = m_rock});
            break;
        case PROP_CRYSTAL: {
            /* A cone pointing out of the ground, apex at the top. */
            vector apex = vector_add(p->p, vector_scale(p->n, p->h));
            scene_add_cone(s, (scene_cone){.apex = apex, .axis = vector_scale(p->n, -1.0f),
                                           .height = p->h, .radius = p->r, .material = m_cry[i & 1]});
            break;
        }
        case PROP_BEACON: {
            vector mid = vector_add(p->p, vector_scale(p->n, p->h * 0.5f));
            scene_add_cylinder(s, (scene_cylinder){.center = mid, .axis = p->n, .radius = p->r,
                                                   .half_height = p->h * 0.5f, .material = m_post});
            vector top = vector_add(p->p, vector_scale(p->n, p->h + 0.5f));
            scene_add_sphere(s, (scene_sphere){.center = top, .radius = 0.55f + 0.1f * pulse,
                                               .material = m_lamp});
            scene_add_torus(s, (scene_torus){.center = vector_add(p->p, vector_scale(p->n, 0.1f)),
                                             .axis = p->n, .major_radius = 1.2f, .minor_radius = 0.08f,
                                             .material = m_lamp});
            break;
        }
        }
    }
}

/* ----------------------------------------------------------------- HUD */

static void draw_hud(const world *w, uint32_t *px, int width, int height, const fx_state *fx) {
    hud_target t = {px, width, height};
    int sc = height / 150;
    if (sc < 1) sc = 1;
    int cx = width / 2, cy = height / 2, gap = 2 * sc, len = 3 * sc;
    for (int pass = 0; pass < 2; pass++) {
        uint32_t c = pass ? 0xFFFFFFFFu : 0xFF000000u;
        int o = pass ? 0 : 1;
        hud_rect(t, cx - gap - len - o, cy - o, len + 2 * o, 1 + 2 * o, c);
        hud_rect(t, cx + gap + 1 - o, cy - o, len + 2 * o, 1 + 2 * o, c);
        hud_rect(t, cx - o, cy - gap - len - o, 1 + 2 * o, len + 2 * o, c);
        hud_rect(t, cx - o, cy + gap + 1 - o, 1 + 2 * o, len + 2 * o, c);
    }
    if (!fx->debug) return;
    char buf[96];
    vector up = player_up(w);
    float vr = vector_dot(w->pl.v, up);
    float vt = vector_magnitude(vector_sub(w->pl.v, vector_scale(up, vr)));
    snprintf(buf, sizeof buf, "ALT %.2f  SPEED %.1f  VUP %.1f", player_altitude(w), vt, vr);
    hud_text(t, 4 * sc, 4 * sc, buf, sc, 0xFFB0F0FFu);
    snprintf(buf, sizeof buf, "%s  JUMPS %d", w->pl.grounded ? "GROUNDED" : "AIR", w->pl.jumps);
    hud_text(t, 4 * sc, 13 * sc, buf, sc, 0xFFB0F0FFu);
    snprintf(buf, sizeof buf, "UP %.2f %.2f %.2f", up.x, up.y, up.z);
    hud_text(t, 4 * sc, 22 * sc, buf, sc, 0xFF8090A0u);
}

/* ---------------------------------------------------------------- Frame */

void render_frame(const world *w, rt_renderer *rnd, scene *s, scene_camera *cam,
                  uint32_t *px, int width, int height, fx_state *fx) {
    scene_camera_place_up(cam, player_eye(w), player_look(w), player_up(w));

    scene_clear(s);
    int sky = scene_add_texture(s, (scene_texture){sky_px, SKY_W, SKY_H});
    scene_set_background(s, (scene_color){8, 8, 20}, sky);
    scene_set_ambient(s, 0.26f);
    scene_add_light(s, (scene_light){.direction = vector_normalize((vector){0.5f, 0.75f, 0.35f}),
                                     .intensity = 0.95f});
    /* A dim, cool fill from the gas giant's side so the night side isn't flat. */
    scene_add_light(s, (scene_light){.direction = vector_normalize((vector){-0.5f, 0.2f, 0.8f}),
                                     .intensity = 0.18f});

    for (int i = 0; i < w->n_planets; i++) draw_planet(s, &w->planets[i], i);
    draw_props(s, w);

    rt_viewport vp = {width, height, FOV};
    rt_renderer_render(rnd, s, cam, &vp, px, NULL);
    if (fx->bloom_on && fx->bloom) {
        postfx_bloom cfg = {1, 0.70f, 0.2f, 0.6f, 4, 2};
        postfx_bloom_apply(fx->bloom, px, width, height, &cfg);
    }
    postfx_vignette vig = {1, 0.35f, 0.55f};
    postfx_vignette_apply(px, width, height, &vig);
    draw_hud(w, px, width, height, fx);
}
