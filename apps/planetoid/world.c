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
    if (s < 1e-9f) return v;   /* same direction (or exactly opposite: never in a step) */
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

/* ------------------------------------------------------------- Queries */

vector planet_gravity(const planet *pl, vector x) {
    vector d = vector_sub(pl->c, x);
    float m = vector_magnitude(d);
    if (m < 1e-6f) return (vector){0, 0, 0};
    float k = pl->r / m;
    return vector_scale(d, pl->g * k * k / m);   /* g (r/d)^2, toward the centre */
}

vector player_up(const world *w) {
    return vector_normalize(vector_sub(w->pl.p, w->planets[w->pl.owner].c));
}

vector player_eye(const world *w) {
    return vector_add(w->pl.p, vector_scale(player_up(w), EYE_H));
}

vector player_look(const world *w) {
    vector up = player_up(w);
    return vector_add(vector_scale(w->pl.fwd, cosf(w->pl.pitch)),
                      vector_scale(up, sinf(w->pl.pitch)));
}

float player_altitude(const world *w) {
    const planet *P = &w->planets[w->pl.owner];
    return vector_magnitude(vector_sub(w->pl.p, P->c)) - P->r;
}

/* --------------------------------------------------------------- Setup */

static uint32_t rng_next(uint32_t *s) {
    uint32_t x = *s ? *s : 0x9E3779B9u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return *s = x;
}

static float rng_f(uint32_t *s) { return (float)(rng_next(s) >> 8) / 16777216.0f; }

static void place_player(world *w, int planet_i, vector up, vector fwd) {
    const planet *P = &w->planets[planet_i];
    up = vector_normalize(up);
    memset(&w->pl, 0, sizeof w->pl);
    w->pl.owner = planet_i;
    w->pl.p = vector_add(P->c, vector_scale(up, P->r));
    w->pl.fwd = tangent(fwd, up);
    w->pl.grounded = 1;
}

void world_init_bare(world *w, vector c, float r, float g, vector up, vector fwd) {
    memset(w, 0, sizeof *w);
    w->planets[0] = (planet){c, r, g, LOOK_MOSS, 0};
    w->n_planets = 1;
    place_player(w, 0, up, fwd);
}

static void add_prop(world *w, prop p) {
    if (w->n_props < MAX_PROPS) w->props[w->n_props++] = p;
}

void world_init(world *w, uint32_t seed) {
    memset(w, 0, sizeof *w);
    uint32_t rng = seed * 2654435761u + 1u;

    /* Home: small enough that the horizon is a few strides away. */
    w->planets[w->n_planets++] = (planet){{0, 0, 0}, 14.0f, 12.0f, LOOK_MOSS, 0};
    /* The sky: a ringed gas giant, an icy moon, a rocky neighbour. Out of
     * reach for now; they become destinations once transfers exist. */
    w->planets[w->n_planets++] = (planet){{-150, 70, 210}, 70.0f, 10.0f, LOOK_GAS, 1};
    w->planets[w->n_planets++] = (planet){{48, 26, 40}, 7.0f, 9.0f, LOOK_ICE, 0};
    w->planets[w->n_planets++] = (planet){{30, -60, -95}, 22.0f, 12.0f, LOOK_ROCK, 0};

    vector spawn_up = {0, 1, 0};
    const planet *H = &w->planets[0];

    /* A beacon on the far side: something to walk to. */
    vector bn = vector_scale(spawn_up, -1.0f);
    add_prop(w, (prop){PROP_BEACON, 0, vector_add(H->c, vector_scale(bn, H->r)), bn, 0.35f, 6.0f});

    /* Boulders and crystals scattered evenly (Fibonacci sphere, jittered),
     * keeping the spawn point clear. */
    const int N = 70;
    for (int i = 0; i < N && w->n_props < MAX_PROPS; i++) {
        float y = 1.0f - 2.0f * ((float)i + 0.5f) / (float)N;
        float rr = sqrtf(1.0f - y * y);
        float a = 2.39996323f * (float)i + 0.6f * (rng_f(&rng) - 0.5f);
        vector n = vector_normalize((vector){cosf(a) * rr, y, sinf(a) * rr});
        if (vector_dot(n, spawn_up) > 0.94f || vector_dot(n, bn) > 0.98f) continue;
        vector base = vector_add(H->c, vector_scale(n, H->r));
        if (rng_f(&rng) < 0.45f) {
            float r = 0.5f + 0.9f * rng_f(&rng);
            /* Sunk a little into the ground. */
            add_prop(w, (prop){PROP_BOULDER, 0, vector_add(base, vector_scale(n, r * 0.35f)), n, r, 0});
        } else {
            add_prop(w, (prop){PROP_CRYSTAL, 0, base, n, 0.12f + 0.16f * rng_f(&rng),
                               0.7f + 1.6f * rng_f(&rng)});
        }
    }

    place_player(w, 0, spawn_up, (vector){0, 0, 1});
}

/* ---------------------------------------------------------- Simulation */

/* Push the player out of the props that block, sideways along the ground
 * so they slide around rather than climb. */
static void collide_props(world *w, vector up) {
    player *pl = &w->pl;
    vector body = vector_add(pl->p, vector_scale(up, PLAYER_R));
    for (int i = 0; i < w->n_props; i++) {
        const prop *pr = &w->props[i];
        if (pr->planet != pl->owner || pr->kind == PROP_CRYSTAL) continue;
        vector off;
        if (pr->kind == PROP_BOULDER) {
            off = vector_sub(body, pr->p);
        } else {   /* beacon: a column along its normal */
            vector rel = vector_sub(body, pr->p);
            float along = vector_dot(rel, pr->n);
            if (along > pr->h) continue;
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
        pl->p = vector_add(pl->p, vector_scale(push, x));
        float vn = vector_dot(pl->v, push);
        if (vn < 0.0f) pl->v = vector_sub(pl->v, vector_scale(push, vn));
        body = vector_add(pl->p, vector_scale(up, PLAYER_R));
    }
}

static void step(world *w, const input *in, float h) {
    player *pl = &w->pl;
    const planet *P = &w->planets[pl->owner];
    vector up = player_up(w);
    pl->fwd = tangent(pl->fwd, up);
    vector right = vector_cross(up, pl->fwd);

    vector wish = vector_add(vector_scale(pl->fwd, in->move_f), vector_scale(right, in->move_s));
    float wm = vector_magnitude(wish);
    if (wm > 1.0f) wish = vector_scale(wish, 1.0f / wm);
    wish = vector_scale(wish, in->sprint ? SPRINT_SPEED : WALK_SPEED);

    float vr = vector_dot(pl->v, up);
    vector vt = vector_sub(pl->v, vector_scale(up, vr));
    if (pl->grounded) {
        pl->v = approach(vt, wish, GROUND_ACCEL * h);
    } else {
        /* Steer, never brake: letting go of the keys keeps your jump. */
        if (wm > 0.01f) vt = approach(vt, wish, AIR_ACCEL * h);
        pl->v = vector_add(vector_add(vt, vector_scale(up, vr)),
                           vector_scale(planet_gravity(P, pl->p), h));
        pl->air_t += h;
    }

    vector np = vector_add(pl->p, vector_scale(pl->v, h));
    vector nup = vector_normalize(vector_sub(np, P->c));
    pl->fwd = vec_transport(pl->fwd, up, nup);
    if (pl->grounded) pl->v = vec_transport(pl->v, up, nup);   /* follow the curve */
    pl->p = np;

    float d = vector_magnitude(vector_sub(pl->p, P->c));
    if (pl->grounded || d < P->r) {
        pl->p = vector_add(P->c, vector_scale(nup, P->r));
        float vn = vector_dot(pl->v, nup);
        if (vn < 0.0f || pl->grounded) pl->v = vector_sub(pl->v, vector_scale(nup, vn));
        if (!pl->grounded) {
            pl->grounded = 1;
            pl->air_t = 0.0f;
            pl->landings++;
        }
    }
    collide_props(w, nup);
    if (pl->grounded) {   /* a prop push leaves us slightly off the sphere */
        nup = player_up(w);
        pl->p = vector_add(P->c, vector_scale(nup, P->r));
    }
    pl->fwd = tangent(pl->fwd, player_up(w));
}

void world_update(world *w, const input *in, float dt) {
    player *pl = &w->pl;
    vector up = player_up(w);
    pl->fwd = vec_rotate(tangent(pl->fwd, up), up, in->look_dx);
    pl->pitch += in->look_dy;
    if (pl->pitch > PITCH_LIMIT) pl->pitch = PITCH_LIMIT;
    if (pl->pitch < -PITCH_LIMIT) pl->pitch = -PITCH_LIMIT;

    if (in->jump && pl->grounded) {
        pl->v = vector_add(pl->v, vector_scale(up, JUMP_SPEED));
        pl->grounded = 0;
        pl->air_t = 0.0f;
        pl->jumps++;
    }

    int n = (int)ceilf(dt / MAX_SUBSTEP);
    if (n < 1) n = 1;
    if (n > 64) n = 64;
    float h = dt / (float)n;
    for (int i = 0; i < n; i++) step(w, in, h);
    w->t += dt;
}
