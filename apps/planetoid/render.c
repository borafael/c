#include "render.h"
#include "hud.h"
#include "matrix.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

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
    m.tex.color2 = b;
    m.tex.kind = k;
    m.tex.scale = scale;
    m.reflectivity = refl;
    return scene_add_material(s, m);
}

/* ------------------------------------------------------------- Planets */

/* Spheres only, matte, cheap procedural surfaces (no Voronoi, no
 * reflections, no rings) until the game needs more: the CPU tracer's
 * frame time goes to what you play with. A planet still needs some
 * surface pattern, or walking on it gives no sense of motion. */
static void draw_planet(scene *s, const planet *p) {
    int m;
    switch (p->look) {
    case LOOK_MOSS:
        m = textured(s, (scene_color){104, 178, 106}, (scene_color){46, 104, 80}, SCENE_TEX_CHECKER, 1.6f, 0.0f);
        break;
    case LOOK_ICE:
        m = textured(s, (scene_color){232, 244, 255}, (scene_color){160, 204, 240}, SCENE_TEX_CHECKER, 1.3f, 0.0f);
        break;
    case LOOK_ROCK:
        m = textured(s, (scene_color){176, 96, 70}, (scene_color){120, 62, 50}, SCENE_TEX_CHECKER, 2.0f, 0.0f);
        break;
    case LOOK_GAS:
    default: {
        /* Bands around a tilted axis (the texture in the planet's frame). */
        scene_material g = scene_material_default();
        g.albedo = (scene_color){226, 178, 120};
        g.tex.color2 = (scene_color){150, 92, 70};
        g.tex.kind = SCENE_TEX_STRIPES;
        g.tex.scale = p->r * 0.16f;
        g.world_to_obj = mat4_affine_inverse(mat4_trs(p->c, (vector){0.0f, 0.35f, 0.42f},
                                                      (vector){1, 1, 1}));
        m = scene_add_material(s, g);
        break;
    }
    }
    scene_add_sphere(s, (scene_sphere){.center = p->c, .radius = p->r, .material = m});
}

/* --------------------------------------------------------------- Props */

/* All spheres: boulders as they are, a crystal as a small glowing bead
 * at its tip height, the beacon as a column of beads under a pulsing
 * lamp. */
static void draw_props(scene *s, const world *w) {
    int m_rock = textured(s, (scene_color){120, 118, 128}, (scene_color){120, 118, 128}, SCENE_TEX_NONE, 1, 0.0f);
    int m_cry[2] = {unlit_mat(s, (scene_color){90, 240, 255}), unlit_mat(s, (scene_color){255, 110, 230})};
    int m_post = textured(s, (scene_color){210, 214, 226}, (scene_color){210, 214, 226}, SCENE_TEX_NONE, 1, 0.0f);
    float pulse = 0.5f + 0.5f * sinf(w->t * 3.0f);
    int m_lamp = unlit_mat(s, (scene_color){255, (uint8_t)(170 + 60 * pulse), 60});
    for (int i = 0; i < w->n_props; i++) {
        const prop *p = &w->props[i];
        switch (p->kind) {
        case PROP_BOULDER:
            scene_add_sphere(s, (scene_sphere){.center = p->p, .radius = p->r, .material = m_rock});
            break;
        case PROP_CRYSTAL: {
            float r = p->r * 1.6f;
            vector at = vector_add(p->p, vector_scale(p->n, r * 0.6f));
            scene_add_sphere(s, (scene_sphere){.center = at, .radius = r, .material = m_cry[i & 1]});
            break;
        }
        case PROP_BEACON: {
            int beads = (int)(p->h / (p->r * 1.6f)) + 1;
            for (int k = 0; k < beads; k++) {
                float along = p->h * ((float)k + 0.5f) / (float)beads;
                scene_add_sphere(s, (scene_sphere){.center = vector_add(p->p, vector_scale(p->n, along)),
                                                   .radius = p->r, .material = m_post});
            }
            vector top = vector_add(p->p, vector_scale(p->n, p->h + 0.5f));
            scene_add_sphere(s, (scene_sphere){.center = top, .radius = 0.55f + 0.1f * pulse,
                                               .material = m_lamp});
            break;
        }
        }
    }
}

/* --------------------------------------------------- Shells and the arc */

/* Where a charged launch would land, worked out once per frame and shared
 * by the scene (dots, landing ring, highlighted shell) and the HUD. */
typedef struct {
    int    active;
    int    n, landed;
    vector pts[200];
} arc_preview;

static void predict_arc(const world *w, arc_preview *a) {
    a->active = w->pl.charging;
    a->n = 0;
    a->landed = -1;
    if (!a->active) return;
    a->n = world_predict(w, w->pl.charge, 1.0f / 30.0f, a->pts, 200, &a->landed);
}

/* Each reachable planet's capture shell, drawn on the HUD as its
 * outline: the silhouette circle of a sphere of radius `capture` seen
 * from the eye, projected the way the tracer projects (vertical FOV), so
 * it sits exactly around the planet. Costs no rays. Not drawn while
 * you're inside it. */
static void plot(hud_target t, int x, int y, uint32_t rgb, float a) {
    if (x < 0 || y < 0 || x >= t.w || y >= t.h) return;
    uint32_t d = t.px[y * t.w + x];
    uint32_t r = (uint32_t)((float)((d >> 16) & 255) * (1 - a) + (float)((rgb >> 16) & 255) * a);
    uint32_t g = (uint32_t)((float)((d >> 8) & 255) * (1 - a) + (float)((rgb >> 8) & 255) * a);
    uint32_t b = (uint32_t)((float)(d & 255) * (1 - a) + (float)(rgb & 255) * a);
    t.px[y * t.w + x] = 0xFF000000u | r << 16 | g << 8 | b;
}

static void line(hud_target t, int x0, int y0, int x1, int y1, uint32_t rgb, float a) {
    int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (int guard = 0; guard < 4096; guard++) {
        plot(t, x0, y0, rgb, a);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

/* Screen position of world point q; 0 if it's behind the camera. */
static int project(const scene_camera *cam, int w, int h, vector q, float *x, float *y) {
    vector d = vector_sub(q, cam->origin);
    float z = vector_dot(d, cam->forward);
    if (z < 0.05f) return 0;
    float f = (float)h / (2.0f * tanf(FOV / 2.0f));
    *x = (float)w * 0.5f + vector_dot(d, cam->right) / z * f;
    *y = (float)h * 0.5f - vector_dot(d, cam->up) / z * f;
    return 1;
}

static void draw_shells(hud_target t, const scene_camera *cam, const world *w, const arc_preview *a) {
    vector eye = player_eye(w);
    for (int i = 0; i < w->n_planets; i++) {
        const planet *p = &w->planets[i];
        float R = p->capture;
        if (R <= 0.0f) continue;
        vector to_eye = vector_sub(eye, p->c);
        float D = vector_magnitude(to_eye);
        if (D <= R * 1.02f) continue;
        vector n = vector_scale(to_eye, 1.0f / D);
        vector c = vector_add(p->c, vector_scale(n, R * R / D));
        float ring = R * sqrtf(1.0f - (R / D) * (R / D));
        vector u = vector_normalize(vector_cross(n, fabsf(n.y) < 0.9f ? (vector){0, 1, 0} : (vector){1, 0, 0}));
        vector v = vector_cross(n, u);
        uint32_t col = (a->active && a->landed == i) ? 0xFFD66Eu : i == w->pl.owner ? 0x3C8CAAu : 0x8CA0E6u;
        float alpha = (a->active && a->landed == i) ? 0.9f : 0.45f;
        const int N = 96;
        float px0 = 0, py0 = 0;
        int ok0 = 0;
        for (int k = 0; k <= N; k++) {
            float ang = 6.2831853f * (float)k / (float)N;
            vector q = vector_add(c, vector_add(vector_scale(u, ring * cosf(ang)), vector_scale(v, ring * sinf(ang))));
            float px, py;
            int ok = project(cam, t.w, t.h, q, &px, &py);
            if (ok && ok0) line(t, (int)px0, (int)py0, (int)px, (int)py, col, alpha);
            px0 = px; py0 = py; ok0 = ok;
        }
    }
}

/* Dots along the predicted flight, coloured by where it ends: green on
 * another planet, amber back where you are, red still flying; a marble
 * on the ground where you'd land. */
static void draw_arc(scene *s, const world *w, const arc_preview *a) {
    if (!a->active || a->n < 2) return;
    scene_color c = a->landed < 0 ? (scene_color){255, 80, 70}
                  : a->landed == w->pl.owner ? (scene_color){255, 170, 60}
                                             : (scene_color){120, 255, 150};
    int m = unlit_mat(s, c);
    vector eye = player_eye(w);
    for (int i = 2; i < a->n - 1; i += 2) {
        float d = vector_magnitude(vector_sub(a->pts[i], eye));
        if (d < 3.0f) continue;   /* right at the eye they'd blot out the view */
        scene_add_sphere(s, (scene_sphere){.center = a->pts[i], .radius = 0.05f + d * 0.004f,
                                           .material = m});
    }
    if (a->landed >= 0) {   /* a glowing marble where you'd touch down */
        const planet *P = &w->planets[a->landed];
        vector n = vector_normalize(vector_sub(a->pts[a->n - 1], P->c));
        scene_add_sphere(s, (scene_sphere){.center = vector_add(P->c, vector_scale(n, P->r + 0.15f)),
                                           .radius = 0.35f, .material = m});
    }
}

/* --------------------------------------------------------------- Balls */

/* In flight: the shooter's colour (bright); at rest they pulse
 * white-cyan so you can find them, whoever's they were. */
static void draw_balls(scene *s, const world *w, const gun *g) {
    int m_fly[MAX_AGENTS], m_loose = unlit_mat(s, (scene_color){170, 240, 255});
    for (int i = 0; i < MAX_AGENTS; i++) {
        uint8_t c[3], d[3];
        agent_colors(i, c, d);
        m_fly[i] = unlit_mat(s, (scene_color){(uint8_t)((c[0] + 255) / 2), (uint8_t)((c[1] + 255) / 2),
                                              (uint8_t)((c[2] + 255) / 2)});
    }
    for (int k = 0; k < g->n_balls; k++) {
        vector p;
        int rest, by;
        if (!gun_ball(g, k, &p, &rest, &by)) continue;
        int m = by >= 0 ? m_fly[by] : m_loose;
        if (rest) {
            float q = 0.5f + 0.5f * sinf(w->t * 5.0f + (float)k);
            m = unlit_mat(s, (scene_color){(uint8_t)(60 + 140 * q), (uint8_t)(160 + 95 * q), 255});
        }
        scene_add_sphere(s, (scene_sphere){.center = p, .radius = BALL_R, .material = m});
    }
}

/* -------------------------------------------------------------- Agents */

/* Everyone but you, from spheres: a body in their colour, a head, a
 * white eye looking where they aim with a dark pupil, a gun bead at the
 * muzzle. The body rests on the ground; body and head are exactly the
 * spheres balls hit. White all over for a moment when hit. */
static void draw_agents(scene *s, const world *w) {
    int m_eye = unlit_mat(s, (scene_color){250, 250, 250});
    int m_pupil = unlit_mat(s, (scene_color){20, 20, 30});
    int m_gun = textured(s, (scene_color){40, 44, 54}, (scene_color){40, 44, 54}, SCENE_TEX_NONE, 1, 0.0f);
    int m_flash = unlit_mat(s, (scene_color){255, 255, 255});
    for (int i = 1; i < w->n_agents; i++) {
        const agent *a = &w->ag[i];
        if (!a->alive) continue;
        uint8_t c[3], d[3];
        agent_colors(i, c, d);
        int flash = a->hurt_t < 0.12f;
        int m_body = flash ? m_flash : textured(s, (scene_color){c[0], c[1], c[2]},
                                                (scene_color){d[0], d[1], d[2]}, SCENE_TEX_NONE, 1, 0.0f);
        vector up = a->up_frame, look = agent_look(w, i);
        vector body = agent_body(w, i), head = agent_head(w, i);
        scene_add_sphere(s, (scene_sphere){.center = body, .radius = BODY_R, .material = m_body});
        scene_add_sphere(s, (scene_sphere){.center = head, .radius = HEAD_R, .material = m_body});
        vector eye = vector_add(head, vector_scale(look, HEAD_R * 0.75f));
        scene_add_sphere(s, (scene_sphere){.center = eye, .radius = 0.12f, .material = m_eye});
        scene_add_sphere(s, (scene_sphere){.center = vector_add(eye, vector_scale(look, 0.08f)),
                                           .radius = 0.06f, .material = m_pupil});
        scene_add_sphere(s, (scene_sphere){.center = gun_muzzle_agent(w, i), .radius = 0.09f,
                                           .material = m_gun});
    }
}

/* ----------------------------------------------------------------- HUD */

static void draw_hud(const game *gm, uint32_t *px, int width, int height,
                     const fx_state *fx, const arc_preview *a) {
    const world *w = &gm->w;
    const gun *g = &gm->g;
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
    char buf[96];
    const player *pl = &w->pl;

    /* Hurt: the screen flushes red, fading. */
    if (pl->hurt_t < 0.4f) hud_tint(t, 0xFF2020u, (0.4f - pl->hurt_t) / 0.4f * 0.45f);

    /* HP above the planet name. */
    {
        int bw = 50 * sc, bh = 3 * sc, bx = 6 * sc, by = height - 22 * sc;
        float k = pl->hp / AGENT_HP;
        if (k < 0.0f) k = 0.0f;
        uint32_t c = k > 0.5f ? 0xFF60E070u : (k > 0.25f ? 0xFFF0C040u : 0xFFF04040u);
        hud_text(t, bx, by - 9 * sc, "HP", sc, 0xFFFFFFFFu);
        hud_rect(t, bx - 1, by - 1, bw + 2, bh + 2, 0xFF000000u);
        hud_rect(t, bx, by, bw, bh, 0xFF302020u);
        hud_rect(t, bx, by, (int)((float)bw * k), bh, c);
    }

    /* Score, above the ammo; the kill feed, top left. */
    snprintf(buf, sizeof buf, "KILLS %d  DEATHS %d", pl->kills, pl->deaths);
    hud_text(t, width - 6 * sc - hud_text_width(buf, sc), height - 36 * sc, buf, sc, 0xFFFFE070u);
    if (!fx->debug) {
        for (int k = 0, y = 6 * sc; k < FEED_N; k++) {
            const feed_line *f = &gm->feed[k];
            if (!f->text[0] || f->t > 5.0f) continue;
            hud_text(t, 6 * sc, y, f->text, sc, f->about_you ? 0xFFFFD66Eu : 0xFFB0B8D0u);
            y += 9 * sc;
        }
    }

    /* Dead: say so and count down. */
    if (!pl->alive) {
        hud_tint(t, 0x200000u, 0.5f);
        hud_text_center(t, height / 3, "YOU DIED", sc * 3, 0xFFFF6050u);
        snprintf(buf, sizeof buf, "BACK IN %d", (int)ceilf(gm->respawn_t[0]));
        hud_text_center(t, height / 3 + 26 * sc, buf, sc, 0xFFFFFFFFu);
        return;
    }

    /* Where you are, and the moment another planet takes you. */
    snprintf(buf, sizeof buf, "%s", w->planets[pl->owner].name);
    hud_text(t, 6 * sc, height - 13 * sc, buf, sc, 0xFFB0F0FFu);
    if (pl->handoffs > 0 && pl->captured_t < 1.6f) {
        snprintf(buf, sizeof buf, "CAPTURED BY %s", w->planets[pl->owner].name);
        hud_text_center(t, height / 3, buf, sc * 2, 0xFFFFD66Eu);
    }

    /* Launch charge under the crosshair, coloured like the arc. */
    if (pl->charging) {
        float k = pl->charge / LAUNCH_CHARGE;
        if (k > 1.0f) k = 1.0f;
        uint32_t c = a->landed < 0 ? 0xFFFF5046u : a->landed == pl->owner ? 0xFFFFAA3Cu : 0xFF78FF96u;
        int bw = 44 * sc, bh = 3 * sc, bx = cx - bw / 2, by = cy + 12 * sc;
        hud_rect(t, bx - 1, by - 1, bw + 2, bh + 2, 0xFF000000u);
        hud_rect(t, bx, by, bw, bh, 0xFF202830u);
        hud_rect(t, bx, by, (int)((float)bw * k), bh, c);
        snprintf(buf, sizeof buf, a->landed >= 0 ? "%.0f M/S  %s" : "%.0f M/S", launch_speed(w, pl->charge),
                 a->landed >= 0 ? w->planets[a->landed].name : "");
        hud_text_center(t, by + bh + 3 * sc, buf, sc, c);
    }

    /* Ammo: the count, and a bar (bright = in hand, dim = out there). */
    {
        int aw = 50 * sc, ah = 3 * sc, ax = width - 6 * sc - aw, ay = height - 6 * sc - ah;
        float ld = (float)g->ammo[0] / (float)g->mag;
        if (ld > 1.0f) ld = 1.0f;
        uint32_t ac = ld > 0.30f ? 0xFF78F5FFu : (ld > 0.12f ? 0xFFFFBE3Cu : 0xFFFF4A3Cu);
        snprintf(buf, sizeof buf, "%d", g->ammo[0]);
        hud_text(t, width - 6 * sc - hud_text_width(buf, sc * 2), ay - 17 * sc, buf, sc * 2, ac);
        hud_rect(t, ax - 1, ay - 1, aw + 2, ah + 2, 0xFF000000u);
        hud_rect(t, ax, ay, aw, ah, 0xFF203040u);
        hud_rect(t, ax, ay, (int)((float)aw * ld), ah, ac);
        if (g->ammo[0] == 0 && sinf(w->t * 8.0f) > -0.4f)
            hud_text_center(t, cy + 14 * sc, "OUT OF SPHERES - GO COLLECT THEM", sc, 0xFFFF7060u);
    }

    /* The air burst: a ring while it's there to use. */
    if (!pl->grounded) {
        int r = 3 * sc;
        hud_circle(t, cx, height - 10 * sc, r, pl->burst ? 0xFF78F5FFu : 0xFF304050u, pl->burst);
    }

    if (!fx->debug) return;
    vector up = player_up(w);
    float vr = vector_dot(w->pl.v, up);
    float vt = vector_magnitude(vector_sub(w->pl.v, vector_scale(up, vr)));
    snprintf(buf, sizeof buf, "ALT %.2f  SPEED %.1f  VUP %.1f", player_altitude(w), vt, vr);
    hud_text(t, 4 * sc, 4 * sc, buf, sc, 0xFFB0F0FFu);
    snprintf(buf, sizeof buf, "%s  JUMPS %d", w->pl.grounded ? "GROUNDED" : "AIR", w->pl.jumps);
    hud_text(t, 4 * sc, 13 * sc, buf, sc, 0xFFB0F0FFu);
    snprintf(buf, sizeof buf, "UP %.2f %.2f %.2f", up.x, up.y, up.z);
    hud_text(t, 4 * sc, 22 * sc, buf, sc, 0xFF8090A0u);
    snprintf(buf, sizeof buf, "LAUNCHES %d  HANDOFFS %d  BURSTS %d", pl->launches, pl->handoffs, pl->bursts);
    hud_text(t, 4 * sc, 31 * sc, buf, sc, 0xFF8090A0u);
    snprintf(buf, sizeof buf, "SHOTS %d  PICKUPS %d  RECYCLED %d", g->shots, g->pickups, g->recycled);
    hud_text(t, 4 * sc, 40 * sc, buf, sc, 0xFF8090A0u);
}

/* ---------------------------------------------------------------- Frame */

void render_frame(const game *gm, rt_renderer *rnd, scene *s, scene_camera *cam,
                  uint32_t *px, int width, int height, fx_state *fx) {
    const world *w = &gm->w;
    const gun *g = &gm->g;
    scene_camera_place_up(cam, player_eye(w), player_look(w), player_view_up(w));
    static arc_preview arc;
    predict_arc(w, &arc);

    scene_clear(s);
    int sky = scene_add_texture(s, (scene_texture){sky_px, SKY_W, SKY_H});
    scene_set_background(s, (scene_color){8, 8, 20}, sky);
    scene_set_ambient(s, 0.26f);
    scene_add_light(s, (scene_light){.direction = vector_normalize((vector){0.5f, 0.75f, 0.35f}),
                                     .intensity = 0.95f});
    /* A dim, cool fill from the gas giant's side so the night side isn't flat. */
    scene_add_light(s, (scene_light){.direction = vector_normalize((vector){-0.5f, 0.2f, 0.8f}),
                                     .intensity = 0.18f});
    /* And a faint one from below: the undersides of the planets above
     * you are what you look at before a launch. */
    scene_add_light(s, (scene_light){.direction = vector_normalize((vector){0.2f, -1.0f, -0.3f}),
                                     .intensity = 0.14f});

    for (int i = 0; i < w->n_planets; i++) draw_planet(s, &w->planets[i]);
    draw_props(s, w);
    draw_balls(s, w, g);
    draw_agents(s, w);
    draw_arc(s, w, &arc);

    rt_viewport vp = {width, height, FOV};
    rt_renderer_render(rnd, s, cam, &vp, px, NULL);
    if (fx->bloom_on && fx->bloom) {
        postfx_bloom cfg = {1, 0.70f, 0.2f, 0.6f, 4, 2};
        postfx_bloom_apply(fx->bloom, px, width, height, &cfg);
    }
    postfx_vignette vig = {1, 0.35f, 0.55f};
    postfx_vignette_apply(px, width, height, &vig);
    draw_shells((hud_target){px, width, height}, cam, w, &arc);
    draw_hud(gm, px, width, height, fx, &arc);
}
