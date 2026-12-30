#include "game.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define SPAWN_INDEX 6
/* A respawn needs this many samples of road before a speed check (the
 * loop, a jump) to get back up to speed. */
#define RUN_UP 150

static void place_at(game *g, int idx) {
    course *c = g->c;
    idx = ((idx % c->n) + c->n) % c->n;
    vector pos = c->pos[idx];
    pos.y += 1.2f;
    hover_place(&g->ship, pos, c->tangent[idx]);
    g->progress = idx;
    g->accum = 0;
    g->upset_time = 0;
    g->off_time = 0;
}

static int speed_check(const course *c, int i) {
    i = ((i % c->n) + c->n) % c->n;
    return c->in_loop[i] || c->gap[i];
}

/* Where to respawn: the last road you were on, moved back far enough to
 * build speed for a loop or jump just ahead, but never back across the
 * line (that would count a lap). */
static int respawn_point(const game *g) {
    const course *c = g->c;
    int idx = g->last_road;
    for (int k = 0; k < RUN_UP; k++) {
        if (!speed_check(c, idx + k)) continue;
        int back = idx + k - RUN_UP;
        if (idx >= SPAWN_INDEX && back < SPAWN_INDEX) back = SPAWN_INDEX;
        if (back < 0) return idx;
        while (back > SPAWN_INDEX && speed_check(c, back)) back--;
        return back < idx ? back : idx;
    }
    return idx;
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
    place_at(g, respawn_point(g));
    g->respawns++;
    snprintf(g->message, sizeof(g->message), "RESPAWN");
    g->message_time = 1.0f;
}

static void track_progress(game *g) {
    course *c = g->c;
    int prev = g->progress;
    int now = course_nearest(c, g->ship.pos, prev, 25);
    g->progress = now;
    /* Respawn only onto flat road: never onto the loop's ceiling. */
    if (g->ship.on_road >= 2 && !c->in_loop[now] && c->up[now].y > 0.95f) g->last_road = now;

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
    /* (Upside down at speed is just the loop.) */
    int slow = vector_magnitude(s->vel) < 6.0f;
    int upset = slow && ((s->up.y < 0.2f && s->air_time == 0.0f) || s->up.y < -0.2f);
    int stuck = fabsf(in.throttle) > 0.5f && vector_magnitude(s->vel) < 1.0f;
    if (upset || stuck) g->upset_time += frame_dt;
    else g->upset_time = 0;
    if (g->upset_time > (upset ? 1.5f : 3.0f) || s->pos.y < -20.0f) game_respawn(g);

    if (g->c->water) {
        /* Into the sea: splash, back on the road. */
        if (s->pos.y < 0.4f) {
            g->splashes++;
            game_respawn(g);
            snprintf(g->message, sizeof(g->message), "SPLASH");
            g->message_time = 1.2f;
            g->flash = 0.2f;
            return;
        }
        /* Landed on an island under the road: no way back up, so after
         * a moment put the ship back on it. */
        int below = s->contacts > 0 && s->on_road == 0 &&
                    s->pos.y < g->c->pos[g->progress].y - 2.5f;
        g->off_time = below ? g->off_time + frame_dt : 0;
        if (g->off_time > 2.0f) game_respawn(g);
    }
}

hover_input game_bot_input(const game *g) {
    const course *c = g->c;
    const hover_ship *s = &g->ship;
    float speed = vector_magnitude(s->vel);
    int look = 10 + (int)(speed * 0.45f);
    int ti = (g->progress + look) % c->n;
    hover_input in = {1.0f, 0.0f};
    if (c->in_loop[g->progress]) {
        /* In the loop: hold the centre of the road. Sideways offset and
         * heading error both measured against the road's own frame. */
        int p = g->progress;
        vector rr = vector_normalize(vector_cross(c->up[p], c->tangent[p]));
        float e = vector_dot(vector_sub(s->pos, c->pos[p]), rr);
        float h = vector_dot(s->fwd, rr);
        float st = -(0.12f * e + 3.0f * h);
        in.steer = st > 1 ? 1 : (st < -1 ? -1 : st);
        return in;
    }
    /* Work in the ship's own plane (the loop turns "flat" on its side). */
    vector up = s->up;
    vector to = vector_sub(c->pos[ti], s->pos);
    to = vector_sub(to, vector_scale(up, vector_dot(to, up)));
    if (vector_magnitude(to) < 1e-3f) return in;
    to = vector_normalize(to);
    vector f = s->fwd;
    /* Angle from heading to target, positive = target to the right
     * (right = up x fwd, so cross(f, to) . up > 0 means right). */
    float ang = atan2f(vector_dot(vector_cross(f, to), up), vector_dot(f, to));
    /* Counter-steer against sideways slide. */
    float vlat = vector_dot(s->vel, s->right);
    float steer = ang * 2.8f - vlat * 0.04f;
    if (steer > 1) steer = 1;
    if (steer < -1) steer = -1;
    in.steer = steer;
    /* Never lift near or in the loop or a jump: they need the speed. */
    int check_ahead = 0;
    for (int k = 0; k <= 60; k += 5) check_ahead |= speed_check(c, g->progress + k);
    if (check_ahead) return in;
    if (fabsf(ang) > 0.6f && speed > 20.0f) in.throttle = -0.3f;
    else if (fabsf(ang) > 0.35f) in.throttle = 0.5f;
    return in;
}
