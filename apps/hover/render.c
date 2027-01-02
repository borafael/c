#include "render.h"
#include "hud.h"
#include "mesh.h"
#include "renderer.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int mat(scene *s, scene_color a, scene_color b, scene_tex_kind tex, float scale,
               float refl, int unlit, int no_shadow) {
    scene_material m = scene_material_default();
    m.albedo = a;
    m.tex.color2 = b;
    m.tex.kind = tex;
    m.tex.scale = scale;
    m.reflectivity = refl;
    m.unlit = unlit;
    m.no_shadow = no_shadow;
    return scene_add_material(s, m);
}

static scene_sphere sphere_at(vector c, float r, int m) {
    scene_sphere sp;
    memset(&sp, 0, sizeof(sp));
    sp.center = c;
    sp.radius = r;
    sp.material = m;
    /* Portal slots stay 0 (memset): they're 1-based, and anything else
     * makes the renderer treat the sphere as portal-straddling and keep it
     * out of its BVH. */
    return sp;
}

#define SC(r, g, b) ((scene_color){r, g, b})

/* The sky used to be an enclosing 600 m sphere and the sun a 22 m one at
 * 520 m: two primitives whose bounds span the whole world, so they sat
 * in every BVH branch and every ray paid for them. Bake both into an
 * equirectangular background once (the renderer's mapping: u from
 * atan2(z, x), v from acos(y)), sampling the same CLOUDS material at the
 * point the old dome would have been hit from the map centre. */
#define SKY_W      2048
#define SKY_H      1024
#define SKY_RADIUS 600.0f
#define SUN_COS    0.99911f   /* cos(atan(22 / 520)): the old sun's size */

static uint32_t *bake_sky(scene *s, vector sun_dir) {
    uint32_t *px = malloc((size_t)SKY_W * SKY_H * sizeof(uint32_t));
    if (!px) return NULL;
    scene_material sky = scene_material_default();
    sky.albedo = SC(70, 110, 175);
    sky.tex.color2 = SC(225, 170, 120);
    sky.tex.kind = SCENE_TEX_CLOUDS;
    sky.tex.scale = 40.0f;
    const scene_color sun = SC(255, 236, 190);
    for (int y = 0; y < SKY_H; y++) {
        float phi = ((float)y + 0.5f) / SKY_H * (float)M_PI;
        float sp = sinf(phi), cp = cosf(phi);
        for (int x = 0; x < SKY_W; x++) {
            float th = (((float)x + 0.5f) / SKY_W - 0.5f) * 2.0f * (float)M_PI;
            vector d = { sp * cosf(th), cp, sp * sinf(th) };
            scene_color c = vector_dot(d, sun_dir) > SUN_COS
                ? sun : rt_material_color(&sky, NULL, vector_scale(d, SKY_RADIUS), 0, 0);
            px[(size_t)y * SKY_W + x] = 0xFF000000u | (uint32_t)c.r << 16 |
                                        (uint32_t)c.g << 8 | c.b;
        }
    }
    scene_texture tex = { px, SKY_W, SKY_H };
    scene_set_background(s, SC(70, 110, 175), scene_add_texture(s, tex));
    return px;
}

#define SEA_RIPPLE       0.10f   /* slope of the normal tilt */
#define SEA_RIPPLE_SCALE 6.0f    /* longest wave, m */

int render_init(render_state *r, const course *c) {
    memset(r, 0, sizeof(*r));
    scene *s = scene_create();
    if (!s) return 0;
    r->s = s;
    r->cam_zoom = 1.0f;

    int look_mat[LOOK_COUNT];
    look_mat[LOOK_ROAD]       = mat(s, SC(46, 48, 56), SC(36, 38, 46), SCENE_TEX_NOISE, 0.6f, 0.22f, 0, 0);
    look_mat[LOOK_START]      = mat(s, SC(235, 235, 235), SC(20, 20, 20), SCENE_TEX_CHECKER, 1.75f, 0.10f, 0, 0);
    look_mat[LOOK_CURB_RED]   = mat(s, SC(205, 40, 40), SC(0, 0, 0), SCENE_TEX_NONE, 1, 0.0f, 0, 0);
    look_mat[LOOK_CURB_WHITE] = mat(s, SC(232, 232, 232), SC(0, 0, 0), SCENE_TEX_NONE, 1, 0.0f, 0, 0);
    look_mat[LOOK_KICKER]     = mat(s, SC(240, 200, 30), SC(25, 25, 25), SCENE_TEX_STRIPES, 0.7f, 0.0f, 0, 0);
    look_mat[LOOK_PILLAR]     = mat(s, SC(150, 148, 140), SC(115, 112, 108), SCENE_TEX_NOISE, 0.8f, 0.0f, 0, 0);
    look_mat[LOOK_HILL]       = mat(s, SC(78, 128, 52), SC(52, 96, 40), SCENE_TEX_NOISE, 4.0f, 0.0f, 0, 0);
    look_mat[LOOK_ROCK]       = mat(s, SC(120, 110, 98), SC(70, 64, 58), SCENE_TEX_CRACKS, 1.2f, 0.0f, 0, 0);
    /* The loop is 1 m facets: reflections would band at every edge. */
    look_mat[LOOK_LOOP]       = mat(s, SC(70, 74, 88), SC(52, 56, 68), SCENE_TEX_NOISE, 0.8f, 0.0f, 0, 0);
    look_mat[LOOK_RAIL]       = mat(s, SC(200, 205, 215), SC(0, 0, 0), SCENE_TEX_NONE, 1, 0.55f, 0, 0);
    look_mat[LOOK_BARRIER]    = mat(s, SC(220, 70, 40), SC(240, 240, 240), SCENE_TEX_STRIPES, 3.0f, 0.0f, 0, 0);
    look_mat[LOOK_SAND]       = mat(s, SC(226, 204, 150), SC(200, 178, 126), SCENE_TEX_NOISE, 2.5f, 0.0f, 0, 0);
    look_mat[LOOK_TRUNK]      = mat(s, SC(120, 88, 58), SC(92, 66, 44), SCENE_TEX_STRIPES, 0.35f, 0.0f, 0, 0);
    look_mat[LOOK_LEAF]       = mat(s, SC(52, 140, 50), SC(36, 104, 38), SCENE_TEX_NOISE, 0.6f, 0.0f, 0, 0);
    look_mat[LOOK_COCONUT]    = mat(s, SC(92, 70, 40), SC(0, 0, 0), SCENE_TEX_NONE, 1, 0.0f, 0, 0);

    for (int i = 0; i < c->solid_count; i++) {
        const course_solid *so = &c->solids[i];
        int m = look_mat[so->look];
        if (so->shape == SOLID_BOX) {
            scene_box b = so->box;
            b.material = m;
            scene_add_box(s, b);
        } else {
            scene_add_sphere(s, sphere_at(so->sphere.center, so->sphere.radius, m));
        }
    }

    /* Ground: everywhere, drivable, rough; or the sea, a mirror-ish plane
     * with a faint noise so speed still reads on it. */
    int m_ground = c->water
        ? mat(s, SC(20, 92, 118), SC(30, 112, 134), SCENE_TEX_NOISE, 5.0f, 0.30f, 0, 0)
        : mat(s, SC(92, 120, 58), SC(118, 104, 64), SCENE_TEX_NOISE, 7.0f, 0.0f, 0, 0);
    r->m_sea = -1;
    if (c->water) {
        /* Ripples: the plane stays flat, its reflections shimmer. */
        s->materials[m_ground].ripple_strength = SEA_RIPPLE;
        s->materials[m_ground].ripple_scale = SEA_RIPPLE_SCALE;
        r->m_sea = m_ground;
    }
    scene_add_plane(s, (scene_plane){ .normal = {0, 1, 0}, .point = {0, 0, 0}, .material = m_ground });

    /* Sky + sun, baked into the background image. */
    vector sun_dir = vector_normalize((vector){-0.45f, 0.62f, -0.64f});
    r->sky_px = bake_sky(s, sun_dir);

    scene_set_ambient(s, 0.32f);
    r->light = scene_add_light(s, (scene_light){ .direction = sun_dir, .intensity = 0.9f });

    /* Ship rig (racer's 10-piece composite; posed every frame). */
    int m_ship   = mat(s, SC(30, 140, 210), SC(0, 0, 0), SCENE_TEX_NONE, 1, 0.30f, 0, 0);
    int m_canopy = mat(s, SC(25, 30, 60), SC(0, 0, 0), SCENE_TEX_NONE, 1, 0.85f, 0, 0);
    int m_wing   = mat(s, SC(225, 225, 235), SC(0, 0, 0), SCENE_TEX_NONE, 1, 0.45f, 0, 0);
    int m_engine = mat(s, SC(35, 40, 55), SC(0, 0, 0), SCENE_TEX_NONE, 1, 0.50f, 0, 0);
    r->m_glow     = mat(s, SC(90, 160, 200), SC(0, 0, 0), SCENE_TEX_NONE, 1, 0.0f, 1, 1);
    r->m_glow_hot = mat(s, SC(200, 250, 255), SC(0, 0, 0), SCENE_TEX_NONE, 1, 0.0f, 1, 1);
    vector z = {0, 0, 0};
    r->hull   = scene_add_box(s, scene_box_obb(z, (vector){0.35f, 0.20f, 0.85f}, z, m_ship));
    r->nose   = scene_add_cone(s, (scene_cone){ .apex = z, .axis = {0, 0, -1}, .height = 0.40f,
                                                .radius = 0.32f, .material = m_ship });
    r->canopy = scene_add_sphere(s, sphere_at(z, 0.30f, m_canopy));
    r->fin    = scene_add_box(s, scene_box_obb(z, (vector){0.04f, 0.28f, 0.18f}, z, m_wing));
    r->wing_l = scene_add_box(s, scene_box_obb(z, (vector){0.45f, 0.07f, 0.42f}, z, m_wing));
    r->wing_r = scene_add_box(s, scene_box_obb(z, (vector){0.45f, 0.07f, 0.42f}, z, m_wing));
    r->eng_l  = scene_add_cylinder(s, (scene_cylinder){ .center = z, .axis = {0, 0, 1}, .radius = 0.16f,
                                                        .half_height = 0.30f, .material = m_engine });
    r->eng_r  = scene_add_cylinder(s, (scene_cylinder){ .center = z, .axis = {0, 0, 1}, .radius = 0.16f,
                                                        .half_height = 0.30f, .material = m_engine });
    r->glow_l = scene_add_sphere(s, sphere_at(z, 0.13f, r->m_glow));
    r->glow_r = scene_add_sphere(s, sphere_at(z, 0.13f, r->m_glow));

    rt_scene_build_accel(s);
    r->cam = scene_camera_create((vector){0, 3, -8}, (vector){0, 0, 1});
    return r->cam != NULL;
}

void render_free(render_state *r) {
    if (r->cam) scene_camera_destroy(r->cam);
    if (r->s) scene_destroy(r->s);
    free(r->sky_px);
    memset(r, 0, sizeof(*r));
}

void render_set_shadows(render_state *r, int on) {
    r->shadows = on;
    r->s->lights[r->light].casts_shadows = on;
}

static vector local(const hover_ship *sh, float x, float y, float zf) {
    return vector_add(sh->pos, vector_add(vector_add(vector_scale(sh->right, x),
                                                     vector_scale(sh->up, y)),
                                          vector_scale(sh->fwd, zf)));
}

static void frame_box(scene_box *b, const hover_ship *sh, float x, float y, float zf) {
    b->center = local(sh, x, y, zf);
    b->ux = sh->right; b->uy = sh->up; b->uz = sh->fwd;
}

static void pose_ship(render_state *r, const hover_ship *sh, float throttle) {
    scene *s = r->s;
    /* The rig sits 0.05 m above the physics origin: its hull bottom
     * lines up with the hover points. */
    const float y0 = 0.05f;
    frame_box(&s->boxes[r->hull], sh, 0, y0, 0);
    s->cones[r->nose].apex = local(sh, 0, y0, 1.15f);
    s->cones[r->nose].axis = vector_scale(sh->fwd, -1.0f);
    s->spheres[r->canopy].center = local(sh, 0, y0 + 0.26f, 0.20f);
    frame_box(&s->boxes[r->fin], sh, 0, y0 + 0.42f, -0.55f);
    frame_box(&s->boxes[r->wing_l], sh, -0.72f, y0 - 0.05f, -0.10f);
    frame_box(&s->boxes[r->wing_r], sh, 0.72f, y0 - 0.05f, -0.10f);
    s->cylinders[r->eng_l].center = local(sh, -0.45f, y0 - 0.05f, -0.78f);
    s->cylinders[r->eng_r].center = local(sh, 0.45f, y0 - 0.05f, -0.78f);
    s->cylinders[r->eng_l].axis = sh->fwd;
    s->cylinders[r->eng_r].axis = sh->fwd;
    s->spheres[r->glow_l].center = local(sh, -0.45f, y0 - 0.05f, -1.12f);
    s->spheres[r->glow_r].center = local(sh, 0.45f, y0 - 0.05f, -1.12f);
    int glow = throttle > 0.1f ? r->m_glow_hot : r->m_glow;
    s->spheres[r->glow_l].material = glow;
    s->spheres[r->glow_r].material = glow;
}

void render_update(render_state *r, const game *g, hover_input in, float dt) {
    const hover_ship *sh = &g->ship;
    pose_ship(r, sh, in.throttle);
    if (r->m_sea >= 0 && dt > 0) r->s->materials[r->m_sea].ripple_time += dt;

    /* Chase cam. Its up follows the ship's up while the ship is on a
     * surface (so it rolls round the loop with you) and eases back to
     * world up in the air, so a fall off the loop reads as a fall. */
    vector world_up = {0, 1, 0};
    vector up_target = sh->contacts ? sh->up : world_up;
    if (!r->cam_ready || dt <= 0) r->cam_up = up_target;
    else r->cam_up = vector_normalize(vector_add(r->cam_up,
                     vector_scale(vector_sub(up_target, r->cam_up), 1.0f - expf(-5.0f * dt))));
    vector cu = r->cam_up;
    vector head = vector_sub(sh->fwd, vector_scale(cu, vector_dot(sh->fwd, cu)));
    if (vector_magnitude(head) < 0.2f) {
        head = vector_sub(r->cam_look, r->cam_pos);
        head = vector_sub(head, vector_scale(cu, vector_dot(head, cu)));
    }
    head = vector_normalize(head);
    float z = r->cam_zoom;
    vector want = vector_add(sh->pos, vector_add(vector_scale(head, -7.0f * z),
                                                 vector_scale(cu, 2.6f * z)));
    vector look = vector_add(sh->pos, vector_add(vector_scale(head, 6.0f), vector_scale(cu, 0.7f)));
    if (!r->cam_ready || dt <= 0) {
        r->cam_pos = want;
        r->cam_look = look;
        r->cam_ready = 1;
    } else {
        float k = 1.0f - expf(-6.0f * dt), kl = 1.0f - expf(-10.0f * dt);
        r->cam_pos = vector_add(r->cam_pos, vector_scale(vector_sub(want, r->cam_pos), k));
        r->cam_look = vector_add(r->cam_look, vector_scale(vector_sub(look, r->cam_look), kl));
    }
    /* Keep the camera off whatever surface is under it (in its own down). */
    vector cdown = vector_scale(cu, -1.0f);
    course_hit h = course_raycast(g->c, vector_add(r->cam_pos, vector_scale(cu, 0.5f)), cdown, 3.0f);
    if (h.t >= 0 && h.t < 1.3f) r->cam_pos = vector_add(r->cam_pos, vector_scale(cu, 1.3f - h.t));

    vector dir = vector_sub(r->cam_look, r->cam_pos);
    if (vector_magnitude(dir) < 1e-3f) dir = head;
    scene_camera_place_up(r->cam, r->cam_pos, vector_normalize(dir), cu);
}

static void fmt_time(char *buf, size_t n, float t) {
    if (t < 0) { snprintf(buf, n, "--.--"); return; }
    int m = (int)(t / 60.0f);
    float sec = t - m * 60.0f;
    if (m > 0) snprintf(buf, n, "%d:%05.2f", m, sec);
    else snprintf(buf, n, "%.2f", sec);
}

void render_hud(const render_state *r, const game *g, uint32_t *px, int w, int h,
                int help, const char *tune_msg) {
    (void)r;
    hud_target t = { px, w, h };
    int sc = h / 120;
    if (sc < 1) sc = 1;
    const uint32_t amber = 0xFFFFB450u, white = 0xFFF0F0F0u, red = 0xFFFF5040u;
    int pad = 4 * sc, line = 9 * sc;
    char buf[64], tb[24];

    if (g->flash > 0) hud_tint(t, 0xFFFFFF, g->flash * 2.0f);

    snprintf(buf, sizeof(buf), "LAP %d", g->lap);
    hud_text(t, pad, pad, buf, sc, amber);
    fmt_time(tb, sizeof(tb), g->lap_time);
    snprintf(buf, sizeof(buf), "TIME %s", tb);
    hud_text(t, pad, pad + line, buf, sc, white);
    fmt_time(tb, sizeof(tb), g->best_lap);
    snprintf(buf, sizeof(buf), "BEST %s", tb);
    hud_text(t, pad, pad + 2 * line, buf, sc, white);

    int kmh = (int)(vector_magnitude(g->ship.vel) * 3.6f + 0.5f);
    snprintf(buf, sizeof(buf), "%d KM/H", kmh);
    hud_text(t, w - hud_text_width(buf, sc) - pad, pad, buf, sc, amber);
    if (g->ship.contacts && g->ship.on_road * 2 < g->ship.contacts) {
        const char *rough = "ROUGH";
        hud_text(t, w - hud_text_width(rough, sc) - pad, pad + line, rough, sc, white);
    }
    if (g->ship.air_time > 0.3f) {
        snprintf(buf, sizeof(buf), "AIR %.1f", g->ship.air_time);
        hud_text(t, w - hud_text_width(buf, sc) - pad, pad + 2 * line, buf, sc, white);
    }

    if (g->wrong_way) hud_text_center(t, h / 3, "WRONG WAY", sc * 2, red);
    else if (g->message_time > 0) hud_text_center(t, h / 3, g->message, sc * 2, amber);
    else if (g->upset_time > 0.5f) hud_text_center(t, h / 3, "HOLD ON", sc, white);

    if (tune_msg && tune_msg[0]) hud_text_center(t, h - pad - 7 * sc, tune_msg, sc, amber);

    if (help) {
        static const char *legend[] = {
            "W/S UP/DOWN THRUST/BRAKE", "A/D LEFT/RIGHT STEER", "R RESPAWN",
            "K/L GRIP  N/M GRAVITY", "B BOT DRIVES  O LEVEL", "G SHADOWS  P POSTFX",
            "I INTERLACE  1-6 RES", "Z ZOOM  TAB BACKEND", "F11 FULLSCREEN  ESC QUIT",
        };
        int n = (int)(sizeof(legend) / sizeof(legend[0]));
        int y0 = pad + 4 * line;
        hud_blend_rect(t, 0, y0 - sc * 2, w, n * line + sc * 4, 0x000000, 0.5f);
        for (int i = 0; i < n; i++) hud_text(t, pad, y0 + i * line, legend[i], sc, white);
    }
}
