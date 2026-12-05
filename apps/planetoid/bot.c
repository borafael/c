#include "bot.h"

#include <math.h>
#include <string.h>

static float rnd(uint32_t *s) {
    uint32_t x = *s ? *s : 0x51ED27u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    *s = x;
    return (float)(x >> 8) / 16777216.0f;
}

static float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }

float bot_skill = BOT_SKILL_DEFAULT;

/* From clumsy (skill 0) to sharp (skill 1). */
static float by_skill(float clumsy, float sharp) {
    float s = clampf(bot_skill, 0.0f, 1.0f);
    return clumsy + (sharp - clumsy) * s;
}
static float aim_noise(void)  { return by_skill(0.16f, 0.025f); }   /* rad */
static float turn_rate(void)  { return by_skill(1.2f, 2.6f); }      /* rad/s */
static float react_time(void) { return by_skill(1.2f, 0.15f); }     /* s */
static float burst_rest(void) { return by_skill(2.6f, 0.6f); }      /* s */
static int   burst_size(void) { return (int)(by_skill(1.0f, 3.0f) + 0.5f); }

/* Unit tangent at up closest to v (any if v is along up). */
static vector tangent_of(vector v, vector up) {
    vector t = vector_sub(v, vector_scale(up, vector_dot(v, up)));
    float m = vector_magnitude(t);
    if (m > 1e-6f) return vector_scale(t, 1.0f / m);
    vector a = fabsf(up.x) < 0.9f ? (vector){1, 0, 0} : (vector){0, 0, 1};
    return vector_normalize(vector_cross(up, a));
}

/* Signed angle from heading `from` to `to` about up (right positive). */
static float yaw_to(vector from, vector to, vector up) {
    return atan2f(vector_dot(vector_cross(from, to), up), vector_dot(from, to));
}

void bot_init(bot_state *b, uint32_t seed) {
    memset(b, 0, sizeof *b);
    b->rng = seed * 2654435761u + 7u;
    b->target = -1;
    b->strafe = 1.0f;
    b->think_t = 0.1f * (float)(seed % 5);   /* don't all think on one frame */
    b->last_target = -1;
}

float bot_shot_miss(const world *w, const gun *g, int i, vector fwd, float pitch,
                    vector target, vector target_v, float seconds) {
    vector up = agent_view_up(w, i);
    vector dir = vector_add(vector_scale(fwd, cosf(pitch)), vector_scale(up, sinf(pitch)));
    vector p, v;
    gun_shot(w, i, dir, &p, &v);   /* exactly the shot the gun would fire */
    const float h = 1.0f / 60.0f;
    float best = 1e9f;
    for (float t = 0.0f; t < seconds; t += h) {
        v = vector_add(v, vector_scale(physics_world_planet_gravity(g->phys, p), h));
        p = vector_add(p, vector_scale(v, h));
        vector at = vector_add(target, vector_scale(target_v, t));
        float d = vector_magnitude(vector_sub(p, at));
        if (d < best) best = d;
        for (int k = 0; k < w->n_planets; k++) {
            const planet *P = &w->planets[k];
            if (P->capture > 0.0f && vector_magnitude(vector_sub(p, P->c)) < P->r + BALL_R)
                return best;   /* into the ground: whatever it got close to on the way */
        }
        if (d > best + 8.0f) break;   /* going away for good */
    }
    return best;
}

/* Search yaw offsets around the target's bearing and pitches for the
 * shot that passes closest. Leads the target by its velocity. */
static float solve_aim(const world *w, const gun *g, int i, int target, vector *fwd_out, float *pitch_out) {
    vector up = agent_view_up(w, i);
    vector tp = agent_body(w, target), tv = w->ag[target].v;
    vector base = tangent_of(vector_sub(tp, agent_eye(w, i)), up);
    static const float DY[] = {0.0f, 0.04f, -0.04f, 0.1f, -0.1f, 0.2f, -0.2f};
    float best = 1e9f;
    for (unsigned a = 0; a < sizeof DY / sizeof DY[0]; a++) {
        vector f = tangent_of(vec_rotate(base, up, DY[a]), up);
        for (float p = -0.9f; p <= 1.3f; p += 0.035f) {
            float m = bot_shot_miss(w, g, i, f, p, tp, tv, 3.0f);
            if (m < best) { best = m; *fwd_out = f; *pitch_out = p; }
        }
        if (best < 0.3f) break;   /* good enough: don't bother with wider yaws */
    }
    return best;
}

static int nearest_enemy(const world *w, int i) {
    int side = i == 0, best = -1;
    float best_d = 1e9f;
    for (int j = 0; j < w->n_agents; j++) {
        if (j == i || !w->ag[j].alive || (j == 0) == side) continue;
        float d = vector_magnitude(vector_sub(w->ag[j].p, w->ag[i].p));
        if (d < best_d) { best_d = d; best = j; }
    }
    return best;
}

/* The nearest loose, slow ball on my planet (resting, or creeping where
 * another planet's tug keeps it from settling), or -1. */
static int nearest_ball(const world *w, const gun *g, int i, vector *at) {
    int best = -1;
    float best_d = 1e9f;
    const planet *P = &w->planets[w->ag[i].owner];
    for (int k = 0; k < g->n_balls; k++) {
        physics_body b = physics_world_body(g->phys, g->ball[k]);
        if (!b.enabled || vector_magnitude(b.velocity) > 1.0f) continue;
        vector p = b.position;
        if (vector_magnitude(vector_sub(p, P->c)) > P->r + 0.5f) continue;   /* another planet */
        float d = vector_magnitude(vector_sub(p, w->ag[i].p));
        if (d < best_d) { best_d = d; best = k; *at = p; }
    }
    return best;
}

/* Turn toward the wanted heading / pitch at the limited rate; returns how
 * far off we still are (radians, the bigger of the two). */
static float steer_view(const world *w, int i, vector fwd_goal, float pitch_goal, float dt, input *out) {
    const agent *a = &w->ag[i];
    vector up = a->up_frame;
    float dy = yaw_to(a->fwd, tangent_of(fwd_goal, up), up);
    float dp = pitch_goal - a->pitch;
    float lim = turn_rate() * dt;
    out->look_dx = clampf(dy, -lim, lim);
    out->look_dy = clampf(dp, -lim, lim);
    return fmaxf(fabsf(dy), fabsf(dp));
}

/* Walk toward a point on my planet (great circle: just keep it ahead). */
static void walk_to(const world *w, int i, vector at, input *out) {
    const agent *a = &w->ag[i];
    vector up = agent_up(w, i);
    vector to = tangent_of(vector_sub(at, a->p), up);
    vector fwd = tangent_of(a->fwd, up), right = vector_cross(up, fwd);
    out->move_f = vector_dot(to, fwd);
    out->move_s = vector_dot(to, right);
}

static void think(bot_state *b, const world *w, const gun *g, int i) {
    const agent *a = &w->ag[i];
    b->target = nearest_enemy(w, i);
    if (b->target != b->last_target) {   /* someone new: take it in first */
        b->react_t = react_time();
        b->last_target = b->target;
    }
    if (b->mode == BOT_TRAVEL_AIM || b->mode == BOT_TRAVEL_CHARGE) return;   /* committed */
    if (b->mode == BOT_FLY) {
        if (!a->grounded) return;
        b->mode = BOT_FIGHT;
    }
    /* Out of balls: gather, and keep at it until BOT_GATHER_TO (or
     * nothing loose is left on this planet), not just the first one. */
    vector at;
    int gathering = b->mode == BOT_GATHER && g->ammo[i] < BOT_GATHER_TO;
    if ((g->ammo[i] == 0 || gathering) && nearest_ball(w, g, i, &at) >= 0) {
        b->mode = BOT_GATHER;
        return;
    }
    b->mode = BOT_FIGHT;
    b->has_aim = 0;
    b->miss = 1e9f;
    if (b->target < 0) return;
    vector f;
    float p;
    b->miss = solve_aim(w, g, i, b->target, &f, &p);
    if (b->miss < BOT_HIT_RANGE) {
        b->has_aim = 1;
        b->aim_fwd = vec_rotate(f, a->up_frame, (rnd(&b->rng) - 0.5f) * 2.0f * aim_noise());
        b->aim_pitch = p + (rnd(&b->rng) - 0.5f) * 2.0f * aim_noise();
        return;
    }
    /* No shot from here. On another planet: go there. */
    int tp = w->ag[b->target].owner;
    if (tp != a->owner && a->grounded && b->travel_cool <= 0.0f) {
        float yaw, pitch, charge;
        b->plans++;
        b->travel_cool = 4.0f;
        if (world_plan_launch_agent(w, i, tp, 1, &yaw, &pitch, &charge)) {
            b->mode = BOT_TRAVEL_AIM;
            b->travel_to = tp;
            b->aim_fwd = vec_rotate(a->fwd, a->up_frame, yaw);
            b->aim_pitch = pitch;
            b->charge_goal = charge;
            b->charge_held = 0.0f;
        }
    }
}

/* Fire in bursts (1 shot at skill 0, 3 at 1; one per gun cooldown),
 * then a pause to look again. `want` is whether the aim is on right now. */
static int trigger(bot_state *b, const gun *g, int i, int want, float dt) {
    b->burst_rest -= dt;
    b->react_t -= dt;
    if (b->react_t > 0.0f || b->burst_rest > 0.0f || !want || g->ammo[i] == 0) return 0;
    if (b->burst_left <= 0) b->burst_left = burst_size();
    if (g->cooldown[i] <= 0.0f && --b->burst_left == 0) b->burst_rest = burst_rest();
    return 1;
}

void bot_think(bot_state *b, const world *w, const gun *g, int i, float dt, input *out, int *fire) {
    memset(out, 0, sizeof *out);
    *fire = 0;
    const agent *a = &w->ag[i];
    if (!a->alive) { b->mode = BOT_FIGHT; return; }
    b->travel_cool -= dt;
    b->think_t -= dt;
    if (b->think_t <= 0.0f) {
        b->think_t = BOT_THINK;
        think(b, w, g, i);
    }

    switch (b->mode) {
    case BOT_TRAVEL_AIM:
        if (!a->grounded) { b->mode = BOT_FLY; break; }
        if (steer_view(w, i, b->aim_fwd, b->aim_pitch, dt, out) < 0.01f) b->mode = BOT_TRAVEL_CHARGE;
        break;
    case BOT_TRAVEL_CHARGE:
        if (!a->grounded) { b->mode = BOT_FLY; break; }
        steer_view(w, i, b->aim_fwd, b->aim_pitch, dt, out);
        if (b->charge_held < b->charge_goal - 0.5f * dt) {
            out->launch = 1;   /* hold */
            b->charge_held += dt;
        } else {
            out->launch = 0;   /* release: go */
            b->mode = BOT_FLY;
            b->launches_tried++;
        }
        break;
    case BOT_FLY:
        /* Hands off, but keep shooting if there's a shot. */
        if (b->has_aim)
            *fire = trigger(b, g, i, steer_view(w, i, b->aim_fwd, b->aim_pitch, dt, out) < BOT_FIRE_TOL, dt);
        break;
    case BOT_GATHER: {
        vector at;
        if (nearest_ball(w, g, i, &at) < 0 || g->ammo[i] >= BOT_GATHER_TO) {
            b->mode = BOT_FIGHT;
            b->think_t = 0.0f;
            break;
        }
        walk_to(w, i, at, out);
        out->sprint = 1;
        /* Look where we're going. */
        steer_view(w, i, vector_sub(at, a->p), -0.2f, dt, out);
        break;
    }
    case BOT_FIGHT:
    default:
        b->strafe_t -= dt;
        if (b->strafe_t <= 0.0f) {
            b->strafe = rnd(&b->rng) < 0.5f ? -1.0f : 1.0f;
            b->strafe_t = 0.8f + 1.5f * rnd(&b->rng);
        }
        out->move_s = b->strafe;
        if (b->target >= 0) {
            const agent *t = &w->ag[b->target];
            float d = vector_magnitude(vector_sub(t->p, a->p));
            if (t->owner == a->owner) {   /* keep a fighting distance */
                if (d > 16.0f) walk_to(w, i, t->p, out);
                else if (d < 6.0f) { walk_to(w, i, t->p, out); out->move_f = -out->move_f; }
                out->move_s = b->strafe;
            }
            if (b->has_aim) {
                float off = steer_view(w, i, b->aim_fwd, b->aim_pitch, dt, out);
                *fire = trigger(b, g, i, off < BOT_FIRE_TOL && b->miss < BOT_HIT_RANGE * 0.6f, dt);
            } else {
                steer_view(w, i, vector_sub(t->p, a->p), 0.1f, dt, out);
            }
        }
        /* Hop now and then; more when just hurt. */
        float hop = a->hurt_t < 0.5f ? 1.5f : 0.15f;
        if (a->grounded && rnd(&b->rng) < hop * dt) out->jump = 1;
        break;
    }
}
