#include "game.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define SPAWN_INDEX 6

static void place_at(game *g, int idx) {
    course *c = g->c;
    idx = ((idx % c->n) + c->n) % c->n;
    vector pos = c->pos[idx];
    pos.y += 1.2f;
    hover_place(&g->ship, pos, c->tangent[idx]);
    g->progress = idx;
    g->accum = 0;
    g->upset_time = 0;
}

void game_init(game *g, course *c) {
    memset(g, 0, sizeof(*g));
    g->c = c;
    g->p = hover_params_default();
    g->lap = 1;
    g->best_lap = -1;
    g->last_lap = -1;
    place_at(g, SPAWN_INDEX);
    g->last_road = SPAWN_INDEX;
    g->cp_mask = 1;      /* starting just past the line */
}

void game_respawn(game *g) {
    place_at(g, g->last_road);
    g->respawns++;
    snprintf(g->message, sizeof(g->message), "RESPAWN");
    g->message_time = 1.0f;
}

static void track_progress(game *g) {
    course *c = g->c;
    int prev = g->progress;
    int now = course_nearest(c, g->ship.pos, prev, 25);
    g->progress = now;
    if (g->ship.on_road >= 2) g->last_road = now;

    int quarter = c->n / GAME_CHECKPOINTS;
    for (int k = 1; k < GAME_CHECKPOINTS; k++) {
        int d = course_delta(c, k * quarter, now);
        if (d >= 0 && d < 40) g->cp_mask |= 1u << k;
    }
    /* Crossing the line forwards with every checkpoint behind you. */
    int d_prev = course_delta(c, 0, prev), d_now = course_delta(c, 0, now);
    if (d_prev < 0 && d_now >= 0 && d_now < 40) {
        unsigned all = (1u << GAME_CHECKPOINTS) - 1;
        if (g->cp_mask == all) {
            g->last_lap = g->lap_time;
            if (g->best_lap < 0 || g->lap_time < g->best_lap) g->best_lap = g->lap_time;
            snprintf(g->message, sizeof(g->message), "LAP %.2f", g->lap_time);
            g->message_time = 2.5f;
            g->lap++;
            g->lap_time = 0;
        }
        g->cp_mask = 1;
    }

    float along = vector_dot(g->ship.vel, c->tangent[now]);
    float facing = vector_dot(g->ship.fwd, c->tangent[now]);
    g->wrong_way = along < -4.0f && facing < -0.3f;
}

void game_update(game *g, hover_input in, float frame_dt) {
    hover_ship *s = &g->ship;
    hover_advance(s, &g->p, g->c, in, frame_dt, &g->accum);
    g->race_time += frame_dt;
    g->lap_time += frame_dt;
    if (g->message_time > 0) g->message_time -= frame_dt;
    if (g->flash > 0) g->flash -= frame_dt;
    if (s->air_time > g->max_air) g->max_air = s->air_time;
    if (s->hit_wall && !g->wall_prev) {
        g->walls++;
        if (s->impact > 8.0f) g->flash = 0.15f;
    }
    g->wall_prev = s->hit_wall;

    track_progress(g);

    /* Upside down, or stuck (throttle on, not moving), for a while: put
     * the ship back on the road. Falling off the map does it at once. */
    int upset = s->up.y < 0.2f && s->air_time == 0.0f;
    upset |= s->up.y < -0.2f;
    int stuck = fabsf(in.throttle) > 0.5f && vector_magnitude(s->vel) < 1.0f;
    if (upset || stuck) g->upset_time += frame_dt;
    else g->upset_time = 0;
    if (g->upset_time > (upset ? 1.5f : 3.0f) || s->pos.y < -20.0f) game_respawn(g);
}

hover_input game_bot_input(const game *g) {
    const course *c = g->c;
    const hover_ship *s = &g->ship;
    float speed = vector_magnitude(s->vel);
    int look = 10 + (int)(speed * 0.45f);
    int ti = (g->progress + look) % c->n;
    vector to = vector_sub(c->pos[ti], s->pos);
    to.y = 0;
    vector f = s->fwd;
    f.y = 0;
    hover_input in = {1.0f, 0.0f};
    if (vector_magnitude(to) < 1e-3f || vector_magnitude(f) < 1e-3f) return in;
    to = vector_normalize(to);
    f = vector_normalize(f);
    /* Angle from heading to target, positive = target to the right
     * (right = up x fwd, so cross(f, to).y > 0 means right). */
    float ang = atan2f(vector_cross(f, to).y, vector_dot(f, to));
    /* Counter-steer against sideways slide. */
    float vlat = vector_dot(s->vel, s->right);
    float steer = ang * 2.8f - vlat * 0.04f;
    if (steer > 1) steer = 1;
    if (steer < -1) steer = -1;
    in.steer = steer;
    if (fabsf(ang) > 0.6f && speed > 20.0f) in.throttle = -0.3f;
    else if (fabsf(ang) > 0.35f) in.throttle = 0.5f;
    return in;
}
