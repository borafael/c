#include "world.h"

#include <math.h>
#include <string.h>

/* ------------------------------------------------------------ Vectors */

vector vec_rotate(vector v, vector k, float a) {
    float c = cosf(a), s = sinf(a);
    return vector_add(vector_add(vector_scale(v, c), vector_scale(vector_cross(k, v), s)),
                      vector_scale(k, vector_dot(k, v) * (1.0f - c)));
}

vector vec_transport(vector v, vector from, vector to) {
    vector axis = vector_cross(from, to);
    float s = vector_magnitude(axis), c = vector_dot(from, to);
    if (s < 1e-9f) return v;   /* same direction (opposite never happens in one step) */
    vector k = vector_scale(axis, 1.0f / s);
    return vector_add(vector_add(vector_scale(v, c), vector_scale(vector_cross(k, v), s)),
                      vector_scale(k, vector_dot(k, v) * (1.0f - c)));
}

/* Unit vector in the plane perpendicular to unit n, as close to v as can
 * be; any perpendicular if v is along n. */
static vector tangent(vector v, vector n) {
    vector t = vector_sub(v, vector_scale(n, vector_dot(v, n)));
    float m = vector_magnitude(t);
    if (m > 1e-6f) return vector_scale(t, 1.0f / m);
    vector a = fabsf(n.x) < 0.9f ? (vector){1, 0, 0} : (vector){0, 0, 1};
    return vector_normalize(vector_cross(n, a));
}

/* Move a toward b by at most d. */
static vector approach(vector a, vector b, float d) {
    vector diff = vector_sub(b, a);
    float m = vector_magnitude(diff);
    if (m <= d) return b;
    return vector_add(a, vector_scale(diff, d / m));
}

static float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }

/* ------------------------------------------------------------- Queries */

vector planet_gravity(const planet *pl, vector x) {
    vector d = vector_sub(pl->c, x);
    float m = vector_magnitude(d);
    if (m < 1e-6f) return (vector){0, 0, 0};
    float k = pl->r / m;
    return vector_scale(d, pl->g * k * k / m);   /* g (r/d)^2, toward the centre */
}

static float pull(const planet *pl, vector x) {
    float d = vector_magnitude(vector_sub(x, pl->c));
    float k = pl->r / (d > 1e-6f ? d : 1e-6f);
    return pl->g * k * k;
}

vector agent_up(const world *w, int i) {
    const agent *a = &w->ag[i];
    return vector_normalize(vector_sub(a->p, w->planets[a->owner].c));
}

vector agent_view_up(const world *w, int i) { return w->ag[i].up_frame; }

vector agent_eye(const world *w, int i) {
    return vector_add(w->ag[i].p, vector_scale(w->ag[i].up_frame, EYE_H));
}

vector agent_look(const world *w, int i) {
    const agent *a = &w->ag[i];
    return vector_add(vector_scale(a->fwd, cosf(a->pitch)), vector_scale(a->up_frame, sinf(a->pitch)));
}

float agent_altitude(const world *w, int i) {
    const planet *P = &w->planets[w->ag[i].owner];
    return vector_magnitude(vector_sub(w->ag[i].p, P->c)) - P->r;
}

vector agent_body(const world *w, int i) {
    return vector_add(w->ag[i].p, vector_scale(w->ag[i].up_frame, BODY_R));
}

vector agent_head(const world *w, int i) {
    return vector_add(w->ag[i].p, vector_scale(w->ag[i].up_frame, HEAD_H));
}

vector player_up(const world *w) { return agent_up(w, 0); }
vector player_view_up(const world *w) { return agent_view_up(w, 0); }
vector player_eye(const world *w) { return agent_eye(w, 0); }
vector player_look(const world *w) { return agent_look(w, 0); }
float  player_altitude(const world *w) { return agent_altitude(w, 0); }

float agent_launch_speed(const world *w, int i, float charge) {
    const planet *P = &w->planets[w->ag[i].owner];
    float k = clampf(charge / LAUNCH_CHARGE, 0.0f, 1.0f);
    float s = LAUNCH_MIN + (LAUNCH_MAX - LAUNCH_MIN) * k;
    float cap = ESCAPE_CAP * sqrtf(2.0f * P->g * P->r);
    return s < cap ? s : cap;
}

/* Along the view, lofted, and never flatter than LAUNCH_MIN_UP. */
vector agent_launch_velocity(const world *w, int i, float charge) {
    vector up = agent_up(w, i);
    vector d = vector_normalize(vector_add(agent_look(w, i), vector_scale(up, LAUNCH_LOFT)));
    if (vector_dot(d, up) < LAUNCH_MIN_UP) {
        float side = sqrtf(1.0f - LAUNCH_MIN_UP * LAUNCH_MIN_UP);
        d = vector_add(vector_scale(tangent(d, up), side), vector_scale(up, LAUNCH_MIN_UP));
    }
    return vector_scale(d, agent_launch_speed(w, i, charge));
}

float  launch_speed(const world *w, float charge) { return agent_launch_speed(w, 0, charge); }
vector launch_velocity(const world *w, float charge) { return agent_launch_velocity(w, 0, charge); }

/* --------------------------------------------------------------- Setup */

static uint32_t rng_next(uint32_t *s) {
    uint32_t x = *s ? *s : 0x9E3779B9u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return *s = x;
}

static float rng_f(uint32_t *s) { return (float)(rng_next(s) >> 8) / 16777216.0f; }

void world_place_agent(world *w, int i, int planet_i, vector up, vector fwd) {
    const planet *P = &w->planets[planet_i];
    agent *a = &w->ag[i];
    up = vector_normalize(up);
    agent keep = *a;
    memset(a, 0, sizeof *a);
    a->jumps = keep.jumps;            /* counters survive a respawn */
    a->launches = keep.launches;
    a->landings = keep.landings;
    a->handoffs = keep.handoffs;
    a->bursts = keep.bursts;
    a->lost = keep.lost;
    a->cancels = keep.cancels;
    a->kills = keep.kills;
    a->deaths = keep.deaths;
    a->alive = 1;
    a->hp = AGENT_HP;
    a->hurt_t = 99.0f;
    a->owner = planet_i;
    a->p = vector_add(P->c, vector_scale(up, P->r));
    a->up_frame = up;
    a->fwd = tangent(fwd, up);
    a->grounded = 1;
    a->burst = 1;
    a->captured_t = 99.0f;
}

int world_add_agent(world *w, int planet_i, vector up, vector fwd) {
    if (w->n_agents >= MAX_AGENTS) return -1;
    int i = w->n_agents++;
    memset(&w->ag[i], 0, sizeof w->ag[i]);
    world_place_agent(w, i, planet_i, up, fwd);
    return i;
}

void world_init_bare(world *w, vector c, float r, float g, vector up, vector fwd) {
    memset(w, 0, sizeof *w);
    world_add_planet(w, c, r, g);
    w->planets[0].look = LOOK_MOSS;
    world_add_agent(w, 0, up, fwd);
}

int world_add_planet(world *w, vector c, float r, float g) {
    if (w->n_planets >= MAX_PLANETS) return -1;
    w->planets[w->n_planets] = (planet){c, r, g, LOOK_ROCK, 0, CAPTURE_K * r, "PLANET"};
    return w->n_planets++;
}

static void add_prop(world *w, prop p) {
    if (w->n_props < MAX_PROPS) w->props[w->n_props++] = p;
}

/* Boulders and crystals scattered evenly over planet i (Fibonacci
 * sphere, jittered), keeping clear of the directions in `keep_clear`. */
static void scatter_props(world *w, int i, uint32_t *rng, const vector *keep_clear, int n_clear) {
    const planet *P = &w->planets[i];
    const int N = (int)(0.36f * P->r * P->r);
    for (int k = 0; k < N && w->n_props < MAX_PROPS; k++) {
        float y = 1.0f - 2.0f * ((float)k + 0.5f) / (float)N;
        float rr = sqrtf(1.0f - y * y);
        float a = 2.39996323f * (float)k + 0.6f * (rng_f(rng) - 0.5f);
        vector n = vector_normalize((vector){cosf(a) * rr, y, sinf(a) * rr});
        int clear = 1;
        for (int c = 0; c < n_clear; c++) clear &= vector_dot(n, keep_clear[c]) < 0.94f;
        if (!clear) continue;
        vector base = vector_add(P->c, vector_scale(n, P->r));
        if (rng_f(rng) < 0.45f) {
            /* Smaller planets, smaller boulders; sunk a little into the ground. */
            float r = (0.5f + 0.9f * rng_f(rng)) * fminf(1.0f, P->r / 12.0f);
            add_prop(w, (prop){PROP_BOULDER, i, vector_add(base, vector_scale(n, r * 0.35f)), n, r, 0});
        } else {
            add_prop(w, (prop){PROP_CRYSTAL, i, base, n, 0.12f + 0.16f * rng_f(rng),
                               0.7f + 1.6f * rng_f(rng)});
        }
    }
}

static void add_beacon(world *w, int i, vector n) {
    const planet *P = &w->planets[i];
    n = vector_normalize(n);
    add_prop(w, (prop){PROP_BEACON, i, vector_add(P->c, vector_scale(n, P->r)), n, 0.35f,
                       fminf(6.0f, P->r * 0.45f)});
}

void world_init(world *w, uint32_t seed) {
    memset(w, 0, sizeof *w);
    uint32_t rng = seed * 2654435761u + 1u;

    /* Home: small enough that the horizon is a few strides away. Frost
     * (icy, light) and Rust (rocky) float within launch range of it; the
     * gas giant and the far rock are scenery. */
    w->planets[w->n_planets++] = (planet){{0, 0, 0}, 14.0f, 12.0f, LOOK_MOSS, 0, CAPTURE_K * 14.0f, "HOME"};
    w->planets[w->n_planets++] = (planet){{0, 25, 20}, 7.0f, 9.0f, LOOK_ICE, 0, CAPTURE_K * 7.0f, "FROST"};
    w->planets[w->n_planets++] = (planet){{-26, 19, -17}, 10.0f, 11.0f, LOOK_ROCK, 0, CAPTURE_K * 10.0f, "RUST"};
    w->planets[w->n_planets++] = (planet){{-150, 70, 210}, 70.0f, 10.0f, LOOK_GAS, 1, 0.0f, "GIANT"};
    w->planets[w->n_planets++] = (planet){{30, -60, -95}, 22.0f, 12.0f, LOOK_ROCK, 0, 0.0f, "FAR"};

    vector spawn_up = {0, 1, 0};
    /* Beacons: home's on its far side, the others facing away from home. */
    vector away[3] = {{0, -1, 0}, {0, 0, 0}, {0, 0, 0}};
    for (int i = 1; i < 3; i++) away[i] = vector_normalize(vector_sub(w->planets[i].c, w->planets[0].c));
    for (int i = 0; i < 3; i++) add_beacon(w, i, away[i]);
    vector home_clear[2] = {spawn_up, away[0]};
    scatter_props(w, 0, &rng, home_clear, 2);
    for (int i = 1; i < 3; i++) scatter_props(w, i, &rng, &away[i], 1);

    world_add_agent(w, 0, spawn_up, (vector){0, 0, 1});
}

/* ---------------------------------------------------------- Simulation */

/* Push agent a out of the props that block, sideways along the ground so
 * they slide around rather than climb. */
static void collide_props(world *w, agent *a, vector up) {
    vector body = vector_add(a->p, vector_scale(up, PLAYER_R));
    for (int i = 0; i < w->n_props; i++) {
        const prop *pr = &w->props[i];
        if (pr->planet != a->owner || pr->kind == PROP_CRYSTAL) continue;
        vector off;
        if (pr->kind == PROP_BOULDER) {
            off = vector_sub(body, pr->p);
        } else {   /* beacon: a column along its normal */
            vector rel = vector_sub(body, pr->p);
            float along = vector_dot(rel, pr->n);
            if (along < -PLAYER_R || along > pr->h) continue;   /* only its length */
            off = vector_sub(rel, vector_scale(pr->n, along));
        }
        float reach = pr->r + PLAYER_R;
        float d = vector_magnitude(off);
        if (d >= reach) continue;
        /* off = side * push + vert * up. Slide along push until
         * |off| = reach: (side + x)^2 + vert^2 = reach^2. */
        vector push = tangent(off, up);
        float vert = vector_dot(off, up);
        float side = vector_dot(off, push);
        float x = sqrtf(fmaxf(reach * reach - vert * vert, 0.0f)) - side;
        if (x <= 0.0f) continue;
        a->p = vector_add(a->p, vector_scale(push, x));
        float vn = vector_dot(a->v, push);
        if (vn < 0.0f) a->v = vector_sub(a->v, vector_scale(push, vn));
        body = vector_add(a->p, vector_scale(up, PLAYER_R));
    }
}

static void take_over(agent *a, int j) {
    a->owner = j;
    a->handoffs++;
    a->captured_t = 0.0f;
}

static void land_on(world *w, agent *a, int j) {
    if (j != a->owner) take_over(a, j);
    const planet *P = &w->planets[j];
    vector n = vector_normalize(vector_sub(a->p, P->c));
    a->p = vector_add(P->c, vector_scale(n, P->r));
    float vn = vector_dot(a->v, n);
    if (vn < 0.0f) a->v = vector_sub(a->v, vector_scale(n, vn));
    if (!a->grounded) {
        a->grounded = 1;
        a->air_t = 0.0f;
        a->burst = 1;
        a->landings++;
    }
}

/* In the air: does another planet's shell hold us now, and pull harder? */
static void check_handoff(world *w, agent *a) {
    float own = pull(&w->planets[a->owner], a->p);
    int best = -1;
    float best_pull = own * HANDOFF_MARGIN;
    for (int j = 0; j < w->n_planets; j++) {
        const planet *P = &w->planets[j];
        if (j == a->owner || P->capture <= 0.0f) continue;
        if (vector_magnitude(vector_sub(a->p, P->c)) >= P->capture) continue;
        float g = pull(P, a->p);
        if (g > best_pull) { best = j; best_pull = g; }
    }
    if (best >= 0) take_over(a, best);
}

/* Keep the view frame with the physical up, in two parts:
 *  - ride along: when the ground under you turns (you moved over the
 *    curve of the same planet), the frame and heading turn with it, pitch
 *    unchanged: walking and hopping feel level;
 *  - catch up: any leftover mismatch (after a handoff the new up can be
 *    almost opposite) closes at a limited rate, keeping the look fixed in
 *    the world, turning about the eye while in the air.
 * On one planet the leftover is always zero. */
static void follow_frame(world *w, int i, float h, vector up_before, int same_owner) {
    agent *a = &w->ag[i];
    vector T = agent_up(w, i);
    if (same_owner) {
        a->up_frame = vector_normalize(vec_transport(a->up_frame, up_before, T));
        a->fwd = vec_transport(a->fwd, up_before, T);
    }
    vector U = a->up_frame;
    float ang = acosf(clampf(vector_dot(U, T), -1.0f, 1.0f));
    if (ang < ALIGN_SNAP) {
        a->fwd = tangent(vec_transport(a->fwd, U, T), T);
        a->up_frame = T;
        return;
    }
    vector look = agent_look(w, i), eye = agent_eye(w, i);
    float turn = (ALIGN_MIN_RATE + ALIGN_K * ang) * h;
    if (turn > ang) turn = ang;
    vector axis = vector_cross(U, T);
    float am = vector_magnitude(axis);
    /* Exactly opposite: turn head over heels, about the right hand. */
    axis = am > 1e-6f ? vector_scale(axis, 1.0f / am) : vector_normalize(vector_cross(U, a->fwd));
    vector U2 = vector_normalize(vec_rotate(U, axis, turn));
    vector lt = vector_sub(look, vector_scale(U2, vector_dot(look, U2)));
    a->fwd = vector_magnitude(lt) > 0.05f ? vector_normalize(lt)
                                          : tangent(vec_rotate(a->fwd, axis, turn), U2);
    a->pitch = clampf(asinf(clampf(vector_dot(look, U2), -1.0f, 1.0f)), -PITCH_LIMIT, PITCH_LIMIT);
    a->up_frame = U2;
    if (!a->grounded) a->p = vector_sub(eye, vector_scale(U2, EYE_H));
}

static void step(world *w, int i, const input *in, float h) {
    agent *a = &w->ag[i];
    const planet *P = &w->planets[a->owner];
    int owner = a->owner;
    vector up = agent_up(w, i);
    vector fwd = tangent(a->fwd, up);
    vector right = vector_cross(up, fwd);

    vector wish = vector_add(vector_scale(fwd, in->move_f), vector_scale(right, in->move_s));
    float wm = vector_magnitude(wish);
    if (wm > 1.0f) wish = vector_scale(wish, 1.0f / wm);
    float speed = in->sprint ? SPRINT_SPEED : WALK_SPEED;
    if (a->charging) speed *= CHARGE_MOVE;
    wish = vector_scale(wish, speed);

    float vr = vector_dot(a->v, up);
    vector vt = vector_sub(a->v, vector_scale(up, vr));
    if (a->grounded) {
        a->v = approach(vt, wish, GROUND_ACCEL * h);
    } else {
        /* Steer, never brake: letting go of the keys keeps your jump. */
        if (wm > 0.01f) vt = approach(vt, wish, AIR_ACCEL * h);
        a->v = vector_add(vector_add(vt, vector_scale(up, vr)),
                          vector_scale(planet_gravity(P, a->p), h));
        a->air_t += h;
    }

    vector np = vector_add(a->p, vector_scale(a->v, h));
    if (a->grounded) {   /* follow the curve */
        vector nup = vector_normalize(vector_sub(np, P->c));
        a->v = vec_transport(a->v, up, nup);
        a->p = vector_add(P->c, vector_scale(nup, P->r));
    } else {
        a->p = np;
        for (int j = 0; j < w->n_planets; j++) {
            const planet *Q = &w->planets[j];
            if (Q->capture <= 0.0f) continue;
            if (vector_magnitude(vector_sub(a->p, Q->c)) < Q->r) { land_on(w, a, j); break; }
        }
        if (!a->grounded) check_handoff(w, a);
    }

    collide_props(w, a, agent_up(w, i));
    if (a->grounded) {   /* a prop push leaves us slightly off the sphere */
        const planet *O = &w->planets[a->owner];
        a->p = vector_add(O->c, vector_scale(agent_up(w, i), O->r));
    }
    follow_frame(w, i, h, up, owner == a->owner);
    a->fwd = tangent(a->fwd, a->up_frame);
}

static void launch(world *w, int i, float charge) {
    agent *a = &w->ag[i];
    a->v = agent_launch_velocity(w, i, charge);
    a->grounded = 0;
    a->air_t = 0.0f;
    a->burst = 1;
    a->launches++;
}

/* One agent, one frame. */
static void update_agent(world *w, int i, const input *in, float dt) {
    agent *a = &w->ag[i];
    if (!a->alive) return;
    vector U = a->up_frame;
    a->fwd = vec_rotate(tangent(a->fwd, U), U, in->look_dx);
    a->pitch = clampf(a->pitch + in->look_dy, -PITCH_LIMIT, PITCH_LIMIT);

    if (a->charging && (in->cancel || in->jump)) {   /* changed my mind */
        a->charging = 0;
        a->charge = 0.0f;
        a->launch_block = 1;
        a->cancels++;
    } else if (in->jump) {
        if (a->grounded && !a->charging) {
            a->v = vector_add(a->v, vector_scale(agent_up(w, i), JUMP_SPEED));
            a->grounded = 0;
            a->air_t = 0.0f;
            a->burst = 1;
            a->jumps++;
        } else if (!a->grounded && a->burst) {
            a->v = vector_add(a->v, vector_scale(agent_look(w, i), BURST_SPEED));
            a->burst = 0;
            a->bursts++;
        }
    }
    if (!in->launch) a->launch_block = 0;
    if (a->grounded && in->launch && !a->launch_block) {
        a->charging = 1;
        a->charge += dt;
    } else if (a->charging) {   /* released (or knocked off the ground) */
        if (a->grounded && a->prev_launch) launch(w, i, a->charge);
        a->charging = 0;
        a->charge = 0.0f;
    }
    a->prev_launch = in->launch;

    int n = (int)ceilf(dt / MAX_SUBSTEP);
    if (n < 1) n = 1;
    if (n > 64) n = 64;
    float h = dt / (float)n;
    for (int k = 0; k < n; k++) step(w, i, in, h);
    a->captured_t += dt;
    a->hurt_t += dt;

    /* Adrift too long (a burst past escape speed): bring them home. */
    if (!a->grounded && a->air_t > LOST_TIME) {
        world_place_agent(w, i, 0, (vector){0, 1, 0}, (vector){0, 0, 1});
        a->lost++;
    }
}

void world_update_agents(world *w, const input *ins, float dt) {
    for (int i = 0; i < w->n_agents; i++) update_agent(w, i, &ins[i], dt);
    w->t += dt;
}

void world_update(world *w, const input *in, float dt) {
    input ins[MAX_AGENTS] = {{0}};
    ins[0] = *in;
    world_update_agents(w, ins, dt);
}

/* ------------------------------------------------------------ Planning */

int world_predict_agent(const world *w, int i, float charge, float dt, vector *pts, int max,
                        int *landed) {
    world c = *w;
    agent *a = &c.ag[i];
    a->charging = 0;
    a->charge = 0.0f;
    a->prev_launch = 0;
    launch(&c, i, charge);
    input none = {0};
    int n = 0;
    *landed = -1;
    while (n < max) {
        update_agent(&c, i, &none, dt);   /* nobody else moves */
        pts[n++] = a->p;
        if (a->grounded) { *landed = a->owner; break; }
        if (!a->alive) break;
    }
    return n;
}

int world_predict(const world *w, float charge, float dt, vector *pts, int max, int *landed) {
    return world_predict_agent(w, 0, charge, dt, pts, max, landed);
}

/* The plan is a grid search over yaw offsets, charge and pitch, flying
 * each candidate with world_predict. A launch that only just lands on the
 * target is useless (a hair off and you miss), so among the hits for a yaw
 * pick the one with the most hits around it in the grid, then the least
 * charge. The coarse grid (for bots, during play) is ~20x cheaper. */
#define PLAN_NC 10
#define PLAN_NP 33
int world_plan_launch_agent(const world *w, int i, int target, int coarse,
                            float *yaw, float *pitch, float *charge) {
    const agent *a = &w->ag[i];
    if (!a->alive || !a->grounded || target < 0 || target >= w->n_planets) return 0;
    vector up = a->up_frame;
    vector to = tangent(vector_sub(w->planets[target].c, a->p), up);
    float base = atan2f(vector_dot(vector_cross(a->fwd, to), up), vector_dot(a->fwd, to));
    static const float DYAW[] = {0.0f, 0.12f, -0.12f, 0.25f, -0.25f, 0.4f, -0.4f};
    int n_yaw = coarse ? 1 : (int)(sizeof DYAW / sizeof DYAW[0]);
    int cstep = coarse ? 2 : 1, pstep = coarse ? 3 : 1;
    float dt = coarse ? 1.0f / 30.0f : 1.0f / 60.0f;
    static vector pts[900];
    static unsigned char hit[PLAN_NC][PLAN_NP];
    world c = *w;
    for (int ya = 0; ya < n_yaw; ya++) {
        c.ag[i].fwd = vec_rotate(a->fwd, up, base + DYAW[ya]);
        int any = 0;
        memset(hit, 0, sizeof hit);
        for (int ci = cstep - 1; ci < PLAN_NC; ci += cstep) {
            for (int pi = 0; pi < PLAN_NP; pi += pstep) {
                c.ag[i].pitch = 1.3f - 0.05f * (float)pi;
                int landed;
                world_predict_agent(&c, i, 0.1f * (float)(ci + 1), dt, pts, 900, &landed);
                hit[ci][pi] = landed == target;
                any |= hit[ci][pi];
            }
        }
        if (!any) continue;
        int best_n = -1, bc = 0, bp = 0;
        for (int ci = 0; ci < PLAN_NC; ci++) {
            for (int pi = 0; pi < PLAN_NP; pi++) {
                if (!hit[ci][pi]) continue;
                int n = 0;
                for (int dc = -cstep; dc <= cstep; dc += cstep)
                    for (int dp = -pstep; dp <= pstep; dp += pstep) {
                        int c2 = ci + dc, p2 = pi + dp;
                        n += c2 >= 0 && c2 < PLAN_NC && p2 >= 0 && p2 < PLAN_NP && hit[c2][p2];
                    }
                if (n > best_n) { best_n = n; bc = ci; bp = pi; }
            }
        }
        *yaw = base + DYAW[ya];
        *pitch = 1.3f - 0.05f * (float)bp;
        *charge = 0.1f * (float)(bc + 1);
        return 1;
    }
    return 0;
}

int world_plan_launch(const world *w, int target, float *yaw, float *pitch, float *charge) {
    return world_plan_launch_agent(w, 0, target, 0, yaw, pitch, charge);
}
