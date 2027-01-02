#include "render.h"
#include "texgen.h"
#include "flags.h"
#include "hud.h"
#include "figure.h"
#include "anim.h"
#include "roster.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static const vector SUN = {0.30f, 0.88f, -0.36f};

static scene_color rgb(uint32_t c) {
    return (scene_color){(uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c};
}

static int add_mat(scene *s, scene_color c, float refl, int unlit) {
    scene_material m = scene_material_default();
    m.albedo = c;
    m.reflectivity = refl;
    m.unlit = unlit;
    return scene_add_material(s, m);
}

static int add_tex_mat(scene *s, uint32_t *px, int w, int h, float scale, float refl) {
    int t = scene_add_texture(s, (scene_texture){px, w, h});
    scene_material m = scene_material_default();
    m.tex.kind = SCENE_TEX_IMAGE;
    m.tex.index = t;
    m.tex.scale = scale;
    m.reflectivity = refl;
    return scene_add_material(s, m);
}

/* ----------------------------------------------------------- Lifecycle */

static void free_textures(render_ctx *r) {
    free(r->pitch_px);
    for (int t = 0; t < 2; t++) free(r->flag_body[t]);
    for (int i = 0; i < 2 * TEAM_MAX; i++) { free(r->player_px[i]); free(r->kit_body[i]); }
    free(r->ball_px);
    r->pitch_px = NULL;
    r->flag_body[0] = r->flag_body[1] = NULL;
    memset(r->player_px, 0, sizeof r->player_px);
    memset(r->kit_body, 0, sizeof r->kit_body);
    r->ball_px = NULL;
}

static int build_textures(render_ctx *r, const match *m) {
    const size_t sph = (size_t)SPHERE_TEX_W * SPHERE_TEX_H;
    r->pitch_size = tex_pitch_size();
    r->pitch_span = 2.0f * (m->p.half_len + m->p.margin);
    r->pitch_px = malloc((size_t)r->pitch_size * r->pitch_size * sizeof(uint32_t));
    r->ball_px = malloc(sph * sizeof(uint32_t));
    if (!r->pitch_px || !r->ball_px) return 0;
    tex_pitch(r->pitch_px, r->pitch_size, &m->p, r->pitch_span);
    for (int t = 0; t < 2; t++) {
        r->flag_body[t] = malloc(sph * sizeof(uint32_t));
        if (!r->flag_body[t]) return 0;
        tex_flag_sphere(r->flag_body[t], country_get(m->team[t].country));
    }
    for (int i = 0; i < 2 * m->n_per_team; i++) {
        r->player_px[i] = malloc(sph * sizeof(uint32_t));
        r->kit_body[i] = malloc(sph * sizeof(uint32_t));
        if (!r->player_px[i] || !r->kit_body[i]) return 0;
        r->kit_baked[i] = -1;
    }
    r->home = m->team[0].country;
    r->away = m->team[1].country;
    r->team_size = m->n_per_team;
    return 1;
}

int render_init(render_ctx *r, const match *m) {
    memset(r, 0, sizeof *r);
    r->cam = CAM_BROADCAST;
    if (!build_textures(r, m)) { free_textures(r); return 0; }
    return 1;
}

void render_dispose(render_ctx *r) { free_textures(r); }

void render_sync(render_ctx *r, const match *m) {
    if (r->home == m->team[0].country && r->away == m->team[1].country &&
        r->team_size == m->n_per_team && r->pitch_span == 2.0f * (m->p.half_len + m->p.margin))
        return;
    free_textures(r);
    build_textures(r, m);
}

/* -------------------------------------------------------------- Scene */

/* Night: floodlight tower i (0..3, one per corner), top of the lamp bank.
 * Behind the corner of the stands, high enough to light the pitch from
 * about 30 degrees up. */
static vector floodlight_pos(const pitch *p, int i) {
    float x = p->half_len + p->margin + 12.0f, z = p->half_wid + p->margin + 12.0f;
    float h = fmaxf(22.0f, 0.6f * sqrtf(x * x + z * z));
    return (vector){(i & 1) ? x : -x, h, (i & 2) ? z : -z};
}

static void add_cyl(scene *s, vector a, vector b, float radius, int mat) {
    vector d = vector_sub(b, a);
    float len = vector_magnitude(d);
    if (len < 1e-4f) return;
    scene_add_cylinder(s, (scene_cylinder){
        .center = vector_scale(vector_add(a, b), 0.5f),
        .axis = vector_scale(d, 1.0f / len),
        .radius = radius, .half_height = 0.5f * len, .material = mat,
    });
}

static void add_goal(scene *s, const pitch *p, float side, int m_post, int m_net) {
    float gx = side * p->half_len, back = side * (p->half_len + p->goal_depth - 0.05f);
    float gw = p->goal_half_w, gh = p->goal_h;
    const float pr = 0.07f;
    add_cyl(s, (vector){gx, 0, -gw}, (vector){gx, gh, -gw}, pr, m_post);
    add_cyl(s, (vector){gx, 0,  gw}, (vector){gx, gh,  gw}, pr, m_post);
    add_cyl(s, (vector){gx, gh, -gw - pr}, (vector){gx, gh, gw + pr}, pr, m_post);

    /* Net: a coarse mesh of thin strings, cheap with the scene BVH. */
    const float step = 0.55f, nr = 0.022f;
    for (float z = -gw; z <= gw + 1e-3f; z += step) {
        add_cyl(s, (vector){back, 0, z}, (vector){back, gh, z}, nr, m_net);       /* back */
        add_cyl(s, (vector){gx, gh, z}, (vector){back, gh, z}, nr, m_net);        /* roof */
    }
    for (float y = step; y < gh; y += step)
        add_cyl(s, (vector){back, y, -gw}, (vector){back, y, gw}, nr, m_net);
    for (int k = -1; k <= 1; k += 2) {
        float z = k * gw;
        for (float x = 0.0f; x <= p->goal_depth; x += step)
            add_cyl(s, (vector){gx + side * x, 0, z}, (vector){gx + side * x, gh, z}, nr, m_net);
        for (float y = step; y < gh; y += step)
            add_cyl(s, (vector){gx, y, z}, (vector){back, y, z}, nr, m_net);
    }
}

/* Boards around the court plus three tiers of crowd behind them on the
 * far side and both ends, speckled in both teams' colours. The near side
 * is the main stand the cameras sit in, so it is left open. */
static void add_stadium(scene *s, const match *m) {
    const pitch *p = &m->p;
    float ex = p->half_len + p->margin, ez = p->half_wid + p->margin;
    scene_material board = scene_material_default();
    board.albedo = (scene_color){20, 32, 80};
    board.tex.color2 = (scene_color){235, 235, 240};
    board.tex.kind = SCENE_TEX_STRIPES;
    board.tex.scale = 3.0f;
    int m_board = scene_add_material(s, board);
    int m_end = add_mat(s, (scene_color){20, 32, 80}, 0.0f, 0);
    const float t = 0.25f, bh = 0.9f;
    scene_add_box(s, scene_box_aabb((vector){-ex - t, 0, -ez - t}, (vector){ex + t, bh, -ez}, m_board));
    scene_add_box(s, scene_box_aabb((vector){-ex - t, 0, ez}, (vector){ex + t, bh, ez + t}, m_board));
    scene_add_box(s, scene_box_aabb((vector){-ex - t, 0, -ez}, (vector){-ex, bh, ez}, m_end));
    scene_add_box(s, scene_box_aabb((vector){ex, 0, -ez}, (vector){ex + t, bh, ez}, m_end));

    scene_material crowd = scene_material_default();
    crowd.albedo = rgb(country_get(m->team[0].country)->hud_rgb);
    crowd.tex.color2 = rgb(country_get(m->team[1].country)->hud_rgb);
    crowd.tex.kind = SCENE_TEX_SPOTS;
    crowd.tex.scale = 0.35f;
    int m_crowd = scene_add_material(s, crowd);
    int m_step = add_mat(s, (scene_color){70, 72, 80}, 0.0f, 0);
    for (int tier = 0; tier < 3; tier++) {
        float in = 1.5f + 2.2f * (float)tier, out = in + 2.2f;
        float y0 = 0.0f, y1 = 1.6f + 1.5f * (float)tier;
        int mat = tier == 2 ? m_step : m_crowd;
        scene_add_box(s, scene_box_aabb((vector){-ex - out, y0, ez + in}, (vector){ex + out, y1, ez + out}, mat));
        scene_add_box(s, scene_box_aabb((vector){-ex - out, y0, -ez - in}, (vector){-ex - in, y1, ez + in}, mat));
        scene_add_box(s, scene_box_aabb((vector){ex + in, y0, -ez - in}, (vector){ex + out, y1, ez + in}, mat));
    }
}

void render_build(render_ctx *r, scene *s, const match *m) {
    scene_clear(s);
    const pitch *p = &m->p;
    float ex = p->half_len + p->margin, ez = p->half_wid + p->margin;

    if (r->night) {
        /* Four floodlight towers, one behind each corner of the stands.
         * The pitch is small next to the towers' distance, so each one is
         * a directional light from its corner (four soft-edged shadows per
         * player when shadows are on). */
        scene_set_background(s, (scene_color){8, 10, 22}, -1);
        scene_set_ambient(s, 0.10f);
        for (int i = 0; i < 4; i++) {
            vector at = floodlight_pos(p, i);
            scene_add_light(s, (scene_light){.direction = vector_normalize(at), .intensity = 0.34f,
                                             .casts_shadows = r->shadows});
        }
    } else {
        scene_set_background(s, (scene_color){118, 168, 226}, -1);
        scene_set_ambient(s, 0.36f);
        scene_add_light(s, (scene_light){.direction = vector_normalize(SUN), .intensity = 0.82f,
                                         .casts_shadows = r->shadows});
        scene_add_light(s, (scene_light){.direction = vector_normalize((vector){-0.4f, 0.5f, 0.7f}), .intensity = 0.22f});
    }

    /* Concourse below everything, then the textured field box. */
    int m_ground = r->night ? add_mat(s, (scene_color){26, 28, 34}, 0.0f, 0)
                            : add_mat(s, (scene_color){84, 86, 92}, 0.0f, 0);
    scene_add_plane(s, (scene_plane){.normal = {0, 1, 0}, .point = {0, -0.05f, 0}, .material = m_ground});
    int m_pitch = add_tex_mat(s, r->pitch_px, r->pitch_size, r->pitch_size, r->pitch_span, 0.0f);
    scene_add_box(s, scene_box_aabb((vector){-ex, -0.5f, -ez}, (vector){ex, 0.0f, ez}, m_pitch));

    add_stadium(s, m);
    if (r->night) {
        /* The towers themselves: a mast and a glowing lamp bank. Neither
         * blocks light: the lamps sit right on their own light's path. */
        scene_material mast = scene_material_default();
        mast.albedo = (scene_color){90, 94, 102};
        mast.no_shadow = 1;
        int m_mast = scene_add_material(s, mast);
        scene_material lamp = scene_material_default();
        lamp.albedo = (scene_color){255, 250, 225};
        lamp.unlit = 1;
        lamp.no_shadow = 1;
        int m_lamp = scene_add_material(s, lamp);
        for (int i = 0; i < 4; i++) {
            vector top = floodlight_pos(p, i);
            add_cyl(s, (vector){top.x, 0, top.z}, (vector){top.x, top.y - 1.0f, top.z}, 0.6f, m_mast);
            scene_add_box(s, scene_box_aabb((vector){top.x - 2.2f, top.y - 1.2f, top.z - 2.2f},
                                            (vector){top.x + 2.2f, top.y + 1.2f, top.z + 2.2f}, m_lamp));
        }
    }
    int m_post = add_mat(s, (scene_color){250, 250, 250}, 0.0f, 0);
    int m_net = add_mat(s, (scene_color){225, 228, 232}, 0.0f, 1);
    add_goal(s, p, 1.0f, m_post, m_net);
    add_goal(s, p, -1.0f, m_post, m_net);

    int m_ring = add_mat(s, (scene_color){255, 226, 60}, 0.0f, 1);
    int m_ball_ring = add_mat(s, (scene_color){235, 40, 40}, 0.0f, 1);
    s->materials[m_ring].no_shadow = s->materials[m_ball_ring].no_shadow = 1;   /* HUD, not things */

    /* Figures wear kits (kit.c); kit[t][1] is the keeper's. */
    figure_kit kit[2][2];
    match_kits mk = kits_for_match(m->team[0].country, m->team[1].country);
    if (r->figures)
        for (int t = 0; t < 2; t++) {
            kit[t][0] = figure_kit_add(s, &mk.outfield[t], 0);
            kit[t][1] = figure_kit_add(s, &mk.keeper[t], 1);
        }
    for (int i = 0; i < 2 * m->n_per_team; i++) {
        const player *pl = &m->pl[i];
        if (pl->absent) continue;
        if (r->figures) {
            /* Sphere skeleton posed by anim.c; the shirt on its chest
             * (pattern, number on the back) faces where the player faces. */
            int gk = pl->role == ROLE_GK;
            const figure_kit *fk = &kit[pl->team][gk];
            int key = pl->number * 2 + gk;
            if (r->kit_baked[i] != key) {
                tex_kit_sphere(r->kit_body[i], gk ? &mk.keeper[pl->team] : &mk.outfield[pl->team], pl->number);
                r->kit_baked[i] = key;
            }
            float f = pl->facing;
            vector axes[3] = {{cosf(f), 0, sinf(f)}, {0, 1, 0}, {-sinf(f), 0, cosf(f)}};
            tex_rotated(r->player_px[i], r->kit_body[i], axes);
            int chest = add_tex_mat(s, r->player_px[i], SPHERE_TEX_W, SPHERE_TEX_H, 1.0f, 0.0f);
            figure_pose pose = anim_pose(m, i);
            float since, back = anim_scatter(m, i, &since);
            if (back >= 0.0f)
                figure_add_scattered(s, &pose, fk, chest, pl->pos.x, pl->pos.z, f,
                                     pl->hit_at.x, pl->hit_at.z, pl->hit_facing,
                                     since, back, pl->hit_dir, (unsigned)i + 1u);
            else
                figure_add(s, &pose, fk, chest, pl->pos.x, pl->pos.z, f);
            continue;
        }
        tex_rotated(r->player_px[i], r->flag_body[pl->team], pl->rot);
        int mat = add_tex_mat(s, r->player_px[i], SPHERE_TEX_W, SPHERE_TEX_H, 1.0f, 0.0f);
        scene_add_sphere(s, (scene_sphere){.center = pl->pos, .radius = pl->radius, .material = mat});
    }

    /* Rings on the grass: red under whoever has the ball (either side),
     * yellow under the human's player when that's someone else. When your
     * side wins the ball control jumps to the carrier, so the red ring is
     * then also "you". */
    float pulse = 0.04f * sinf(m->time * 6.0f);
    int carrier = m->ball.state != BALL_FREE ? m->ball.carrier : -1;
    if (carrier >= 0) {
        const player *c = &m->pl[carrier];
        scene_add_torus(s, (scene_torus){
            .center = {c->pos.x, 0.05f, c->pos.z}, .axis = {0, 1, 0},
            .major_radius = c->radius + 0.45f + pulse, .minor_radius = 0.12f, .material = m_ball_ring,
        });
    }
    for (int t = 0; t < 2; t++) {
        if (!m->team[t].human) continue;
        int pid = match_pid(m, t, m->team[t].active);
        if (pid == carrier) continue;
        const player *a = &m->pl[pid];
        scene_add_torus(s, (scene_torus){
            .center = {a->pos.x, 0.05f, a->pos.z}, .axis = {0, 1, 0},
            .major_radius = a->radius + 0.35f + pulse, .minor_radius = 0.07f, .material = m_ring,
        });
    }

    tex_ball(r->ball_px, m->ball.rot);
    int m_ball = add_tex_mat(s, r->ball_px, SPHERE_TEX_W, SPHERE_TEX_H, 1.0f, 0.0f);
    scene_add_sphere(s, (scene_sphere){.center = m->ball.pos, .radius = BALL_RADIUS, .material = m_ball});
}

/* ------------------------------------------------------------- Camera */

/* Who the follow camera chases. Live: the human's selected player, else
 * (demo) whoever has or last touched the ball. In a replay: the play, so
 * the carrier, or with the ball loose whoever is nearest it; the current
 * target is kept unless someone else is clearly nearer, so a pass hands
 * over once instead of flickering. */
#define FOLLOW_HANDOVER 2.0f   /* m nearer the ball before a replay cam switches */
static int follow_target(const match *m, int replay, int current) {
    if (replay) {
        if (m->ball.carrier >= 0) return m->ball.carrier;
        int best = -1;
        float best_d = 1e9f, cur_d = 1e9f;
        for (int i = 0; i < 2 * m->n_per_team; i++) {
            if (m->pl[i].absent) continue;
            float dx = m->pl[i].pos.x - m->ball.pos.x, dz = m->pl[i].pos.z - m->ball.pos.z;
            float d = sqrtf(dx * dx + dz * dz);
            if (d < best_d) { best_d = d; best = i; }
            if (i == current) cur_d = d;
        }
        if (current >= 0 && !m->pl[current].absent && cur_d < best_d + FOLLOW_HANDOVER) return current;
        return best >= 0 ? best : 0;
    }
    for (int t = 0; t < 2; t++)
        if (m->team[t].human) return match_pid(m, t, m->team[t].active);
    if (m->ball.carrier >= 0) return m->ball.carrier;
    if (m->ball.last_touch >= 0) return m->ball.last_touch;
    return 0;
}

/* Third person: behind and above the player, looking past it along its
 * smoothed running direction. The heading only turns while the player is
 * really moving, so stopping or dribbling in circles doesn't whip it round. */
static void follow_camera(render_ctx *r, scene_camera *cam, const match *m, float dt) {
    const pitch *p = &m->p;
    /* Cut only when entering the mode or going in / out of a replay;
     * switching players glides. */
    int snap = !r->cam_init || dt <= 0.0f || r->cam_follow < 0 || r->cam_replay != r->replay;
    int id = follow_target(m, r->replay, snap ? -1 : r->cam_follow);
    const player *pl = &m->pl[id];
    const float back = 7.5f, up = 3.4f, ahead = 5.0f;

    float vx = pl->vel.x, vz = pl->vel.z;
    float speed = sqrtf(vx * vx + vz * vz);
    float attack = team_dir(pl->team) > 0.0f ? 0.0f : (float)M_PI;
    float goal_h = speed > 1.5f && m->phase == PHASE_PLAY ? atan2f(vz, vx) : attack;
    if (snap) {
        r->cam_heading = goal_h;
    } else if (speed > 1.5f || m->phase != PHASE_PLAY) {
        /* Turn with the run; line up behind the attack at restarts. */
        float d = goal_h - r->cam_heading;
        while (d > (float)M_PI) d -= 2.0f * (float)M_PI;
        while (d < -(float)M_PI) d += 2.0f * (float)M_PI;
        float rate = m->phase != PHASE_PLAY ? 2.5f : 1.6f * fminf(speed / 6.0f, 1.0f);
        r->cam_heading += d * (1.0f - expf(-dt * rate));
    }
    vector h = {cosf(r->cam_heading), 0.0f, sinf(r->cam_heading)};
    vector want = {pl->pos.x - h.x * back, up, pl->pos.z - h.z * back};
    /* Stay in front of the goal lines (or we'd film through the net) and
     * inside the boards (the stands are solid); climb by whatever distance
     * that costs, so the player stays in view below. */
    float ex = p->half_len - 0.3f, ez = p->half_wid + p->margin - 0.4f;
    want.x = fmaxf(-ex, fminf(ex, want.x));
    want.z = fmaxf(-ez, fminf(ez, want.z));
    float dx = want.x - pl->pos.x, dz = want.z - pl->pos.z;
    float reach = sqrtf(dx * dx + dz * dz) / back;      /* 1 = unclamped */
    want.y += 0.6f * back * (1.0f - reach);
    /* Look nearer the player when pulled in, so they stay in frame. */
    float fwd = ahead * (0.25f + 0.75f * reach);

    if (snap) r->cam_pos = want;
    else r->cam_pos = vector_add(r->cam_pos, vector_scale(vector_sub(want, r->cam_pos), 1.0f - expf(-dt * 6.0f)));
    r->cam_follow = id;
    r->cam_replay = r->replay;
    r->cam_init = 1;

    vector look = {pl->pos.x + h.x * fwd, 0.6f, pl->pos.z + h.z * fwd};
    r->cam_target = look;
    scene_camera_place(cam, r->cam_pos, vector_normalize(vector_sub(look, r->cam_pos)));
}

void render_camera(render_ctx *r, scene_camera *cam, const match *m, float dt) {
    if (r->cam == CAM_FOLLOW) { follow_camera(r, cam, m, dt); return; }
    r->cam_follow = -1;
    const pitch *p = &m->p;
    vector ball = m->ball.pos;
    vector want;
    float dist, height;
    if (r->cam == CAM_TACTICAL) {
        /* High and wide: most of the pitch in view. */
        want = (vector){ball.x * 0.35f, 0.0f, ball.z * 0.2f};
        dist = p->half_wid * 1.1f + 10.0f;
        height = dist * 1.35f;
    } else {
        /* Broadcast: from the main stand, panning with the ball. */
        float lim = fmaxf(p->half_len - 10.0f, 0.0f);
        want = (vector){fmaxf(-lim, fminf(lim, ball.x)), 0.0f, ball.z * 0.45f};
        dist = fminf(p->half_wid * 0.9f + 12.0f, 34.0f);
        height = dist * 0.72f;
    }
    if (!r->cam_init || dt <= 0.0f) {
        r->cam_target = want;
        r->cam_init = 1;
    } else {
        float k = 1.0f - expf(-dt * 3.0f);
        r->cam_target = vector_add(r->cam_target, vector_scale(vector_sub(want, r->cam_target), k));
    }
    vector look = r->cam_target;
    vector pos = {look.x, height, look.z - dist};
    scene_camera_place(cam, pos, vector_normalize(vector_sub(look, pos)));
}

void render_replay_camera(render_ctx *r, scene_camera *cam, const match *m, int side, float dt) {
    const pitch *p = &m->p;
    float s = side < 0 ? -1.0f : 1.0f;
    /* Follow the ball, but never look nearer than a few metres out from
     * the goal line: the goal stays in the bottom of the frame. */
    vector ball = m->ball.pos;
    float near = p->half_len - fmaxf(p->box_depth * 0.6f, 6.0f);
    float bx = s > 0.0f ? fminf(ball.x, near) : fmaxf(ball.x, -near);
    vector want = {bx, 0.5f * ball.y, ball.z * 0.8f};
    if (!r->cam_init || dt <= 0.0f) {
        r->cam_target = want;
        r->cam_init = 1;
    } else {
        float k = 1.0f - expf(-dt * 4.0f);
        r->cam_target = vector_add(r->cam_target, vector_scale(vector_sub(want, r->cam_target), k));
    }
    r->cam_follow = -1;
    /* High in the end stand, over its top tier (8 m behind the boards,
     * 4.6 m up), drifting a little across with the play. */
    vector pos = {s * (p->half_len + p->margin + 7.0f), 12.0f, r->cam_target.z * 0.35f};
    scene_camera_place(cam, pos, vector_normalize(vector_sub(r->cam_target, pos)));
}

/* ---------------------------------------------------------------- HUD */

static uint32_t argb(uint32_t rgb) { return 0xFF000000u | rgb; }

/* "9 SILVEIRA" */
static void player_label(char *buf, size_t cap, const match *m, int pid) {
    const player *p = &m->pl[pid];
    const squad *sq = roster_get(m->team[p->team].country);
    snprintf(buf, cap, "%d %s", p->number, sq->p[p->squad].name);
}

/* A name tag in a bottom corner (right = 1): a bar in the team's colour,
 * then the text. */
static void name_tag(hud_target t, int sc, int right, int y, const char *text, uint32_t team_rgb) {
    int tw = hud_text_width(text, sc), bw = tw + 9 * sc;
    int x = right ? t.w - 4 * sc - bw : 4 * sc;
    hud_blend_rect(t, x, y, bw, 11 * sc, 0x000000, 0.55f);
    hud_rect(t, x, y, 2 * sc, 11 * sc, argb(team_rgb));
    hud_text(t, x + 5 * sc, y + 2 * sc, text, sc, 0xFFFFFFFF);
}

void render_hud(const render_ctx *r, const match *m, uint32_t *px, int w, int h,
                int flags) {
    (void)r;
    hud_target t = {px, w, h};
    int sc = w >= 900 ? 3 : (w >= 480 ? 2 : 1);
    const country *home = country_get(m->team[0].country);
    const country *away = country_get(m->team[1].country);

    char buf[64];
    int clock = (int)m->clock;
    if (m->cfg.practice) {
        /* Practice: [home] PRACTICE  GOALS n   mm:ss */
        snprintf(buf, sizeof buf, "%s PRACTICE  GOALS %d  %02d:%02d", home->code,
                 m->team[0].score, clock / 60, clock % 60);
        int bw = hud_text_width(buf, sc) + 4 * sc;
        hud_blend_rect(t, 4 * sc, 4 * sc, bw + 6 * sc, 11 * sc, 0x000000, 0.55f);
        hud_rect(t, 4 * sc, 4 * sc, 2 * sc, 11 * sc, argb(home->hud_rgb));
        int x = 9 * sc;
        snprintf(buf, sizeof buf, "%s ", home->code);
        hud_text(t, x, 6 * sc, buf, sc, argb(home->hud_rgb));
        x += hud_text_width(buf, sc);
        snprintf(buf, sizeof buf, "PRACTICE  GOALS %d  %02d:%02d", m->team[0].score, clock / 60, clock % 60);
        hud_text(t, x, 6 * sc, buf, sc, 0xFFFFFFFF);
    } else {
        /* Scoreboard: [home] 1 - 0 [away]   mm:ss */
        snprintf(buf, sizeof buf, "%s %d - %d %s", home->code, m->team[0].score,
                 m->team[1].score, away->code);
        int bw = hud_text_width(buf, sc) + hud_text_width("  00:00", sc) + 10 * sc;
        hud_blend_rect(t, 4 * sc, 4 * sc, bw + 6 * sc, 11 * sc, 0x000000, 0.55f);
        hud_rect(t, 4 * sc, 4 * sc, 2 * sc, 11 * sc, argb(home->hud_rgb));
        hud_rect(t, 8 * sc + bw, 4 * sc, 2 * sc, 11 * sc, argb(away->hud_rgb));
        int x = 9 * sc;
        snprintf(buf, sizeof buf, "%s ", home->code);
        hud_text(t, x, 6 * sc, buf, sc, argb(home->hud_rgb));
        x += hud_text_width(buf, sc);
        snprintf(buf, sizeof buf, "%d - %d ", m->team[0].score, m->team[1].score);
        hud_text(t, x, 6 * sc, buf, sc, 0xFFFFFFFF);
        x += hud_text_width(buf, sc);
        hud_text(t, x, 6 * sc, away->code, sc, argb(away->hud_rgb));
        x += hud_text_width(away->code, sc);
        snprintf(buf, sizeof buf, "  %02d:%02d", clock / 60, clock % 60);
        hud_text(t, x, 6 * sc, buf, sc, 0xFFD0D0D0);
    }

    if (flags & HUD_REPLAY) {
        /* Top right: a blinking dot and REPLAY. */
        int tw = hud_text_width("REPLAY", sc * 2);
        int bx = w - tw - 18 * sc, by = 4 * sc;
        hud_blend_rect(t, bx - 4 * sc, by, tw + 18 * sc, 18 * sc, 0x000000, 0.55f);
        if (fmodf(m->time, 1.0f) < 0.6f) hud_circle(t, bx + 2 * sc, by + 9 * sc, 3 * sc, 0xFFE8302A, 1);
        hud_text(t, bx + 8 * sc, by + 2 * sc, "REPLAY", sc * 2, 0xFFFFFFFF);
        if (flags & HUD_REPLAY_SKIP) {
            const char *hint = "C CAMERA  SPACE SKIP";
            int s1 = sc > 1 ? sc - 1 : 1;
            hud_text(t, w - hud_text_width(hint, s1) - 6 * sc, by + 21 * sc, hint, s1, 0xFFD0D0D0);
        }
    }

    if (flags & (HUD_NO_BANNERS | HUD_REPLAY)) {
        /* a menu covers the middle of the screen, or it's a replay */
    } else if (m->phase == PHASE_GOAL) {
        int big = sc * 3;
        if (m->cfg.practice && m->last_scorer_team == 1) {
            hud_text_center(t, h / 3, "OWN GOAL", big, 0xFFFFFFFF);
        } else {
            const country *c = country_get(m->team[m->last_scorer_team].country);
            hud_text_center(t, h / 3, "GOAL!", big, 0xFFFFFFFF);
            hud_text_center(t, h / 3 + 10 * big, c->name, sc * 2, argb(c->hud_rgb));
            int who = m->last_scorer;
            if (who >= 0) {
                char lab[48];
                player_label(lab, sizeof lab, m, who);
                if (m->pl[who].team != m->last_scorer_team)
                    snprintf(buf, sizeof buf, "OWN GOAL  %s", lab);
                else
                    snprintf(buf, sizeof buf, "%s", lab);
                hud_text_center(t, h / 3 + 10 * big + 20 * sc, buf, sc, 0xFFFFFFFF);
            }
        }
    } else if (m->phase == PHASE_OUT ||
               (m->phase == PHASE_RESTART && m->phase_time < 1.2f)) {
        static const char *const NAMES[] = {"", "THROW-IN", "CORNER", "GOAL KICK", "FREE KICK"};
        const country *c = country_get(m->team[m->restart_team].country);
        const char *title = m->restart_penalty ? "PENALTY"
                          : m->phase == PHASE_OUT && m->restart_offside ? "OFFSIDE"
                          : m->phase == PHASE_OUT && m->restart_foul ? "FOUL" : NAMES[m->restart];
        hud_text_center(t, h / 4, title, sc * 2, 0xFFFFFFFF);
        hud_text_center(t, h / 4 + 20 * sc, c->name, sc, argb(c->hud_rgb));
    } else if (m->phase == PHASE_KICKOFF && m->clock < 0.01f) {
        if (m->cfg.practice) snprintf(buf, sizeof buf, "%s PRACTICE", home->name);
        else snprintf(buf, sizeof buf, "%s V %s", home->name, away->name);
        hud_text_center(t, h / 4, buf, sc * 2, 0xFFFFFFFF);
    } else if (m->phase == PHASE_FULLTIME) {
        hud_tint(t, 0x000000, 0.35f);
        hud_text_center(t, h / 3, "FULL TIME", sc * 3, 0xFFFFFFFF);
        snprintf(buf, sizeof buf, "%s %d - %d %s", home->code, m->team[0].score,
                 m->team[1].score, away->code);
        hud_text_center(t, h / 3 + 30 * sc, buf, sc * 2, 0xFFFFFFFF);
    }
    /* Dead ball: the play that led to it can be seen again (under the
     * restart banner while that shows). */
    if ((flags & HUD_REPLAY_OFFER) && !(flags & HUD_NO_BANNERS))
        hud_text_center(t, h / 4 + 34 * sc, "B  REPLAY", sc, 0xFFFFD84A);

    /* Names, bottom corners: left the player you control, right whoever
     * has the ball (when that's someone else). Above the help strip. */
    if (m->phase != PHASE_FULLTIME) {
        int s1 = sc > 1 ? sc - 1 : 1;
        int y = h - 15 * sc - ((flags & HUD_HELP) ? 22 * s1 : 0);
        int you = -1;
        for (int tm = 0; tm < 2; tm++)
            if (m->team[tm].human) you = match_pid(m, tm, m->team[tm].active);
        if (you >= 0 && !m->pl[you].absent) {
            player_label(buf, sizeof buf, m, you);
            name_tag(t, sc, 0, y, buf, country_get(m->team[m->pl[you].team].country)->hud_rgb);
        }
        int car = m->ball.state != BALL_FREE ? m->ball.carrier : -1;
        if (car >= 0 && car != you) {
            player_label(buf, sizeof buf, m, car);
            name_tag(t, sc, 1, y, buf, country_get(m->team[m->pl[car].team].country)->hud_rgb);
        }
    }

    /* Shot power. */
    if (m->charge > 0.0f && !(flags & HUD_REPLAY)) {
        int bw2 = 60 * sc, bh = 4 * sc, bx = (w - bw2) / 2, by = h - 14 * sc;
        hud_blend_rect(t, bx - sc, by - sc, bw2 + 2 * sc, bh + 2 * sc, 0x000000, 0.6f);
        /* Red from 2/3: fast enough (13 + 21 * charge m/s) that the keeper
         * can only parry it (KEEPER_CATCH in match.c). */
        uint32_t col = m->charge < 0.67f ? 0xFFFFE23C : 0xFFFF5030;
        hud_rect(t, bx, by, (int)(bw2 * m->charge), bh, col);
    }

    if (flags & HUD_HELP) {
        const char *l1 = "WASD MOVE  SHIFT SPRINT  J PASS  K HOLD SHOOT  SPACE SLIDE  L SWITCH";
        const char *l2 = "ESC MENU  C CAMERA  B REPLAY  F FIGURES  G SHADOWS  N NIGHT  M PRACTICE  R RESTART  H HELP  TAB CPU/GPU  - = RES";
        int s1 = sc > 1 ? sc - 1 : 1;
        hud_blend_rect(t, 0, h - 22 * s1, w, 22 * s1, 0x000000, 0.45f);
        hud_text_center(t, h - 19 * s1, l1, s1, 0xFFFFFFFF);
        hud_text_center(t, h - 10 * s1, l2, s1, 0xFFD0D0D0);
    }
}
