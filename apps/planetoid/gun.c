#include "gun.h"

#include <math.h>
#include <string.h>

static float rnd(uint32_t *s) {
    uint32_t x = *s ? *s : 0x2545F491u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    *s = x;
    return (float)(x >> 8) / 16777216.0f;
}

static void add_hit(gun *g, int victim, int shooter, float damage) {
    if (g->n_hits < MAX_HITS) g->hits[g->n_hits++] = (gun_hit){victim, shooter, damage};
}

/* Every contact: count real bounces (a rolling ball touches the ground
 * every substep); a ball into a body faster than HIT_MIN_SPEED hurts it
 * and shoves it. */
static void on_contact(void *user, physics_world *pw, const physics_contact *c) {
    gun *g = user;
    if (c->speed > SETTLE_SPEED) g->bounces++;
    int touched = c->body < MAX_BODY_IDS ? g->ball_of_id[c->body] : -1;
    if (touched >= 0) g->air_t[touched] = 0.0f;
    if (c->kind != PHYSICS_CONTACT_BODY || !g->cur) return;
    int victim = c->other < MAX_BODY_IDS ? g->agent_of_id[c->other] : -1;
    int k = c->body < MAX_BODY_IDS ? g->ball_of_id[c->body] : -1;
    if (victim < 0 || k < 0 || c->speed < HIT_MIN_SPEED) return;
    int shooter = g->shooter[k];
    if (shooter == victim && physics_world_body(pw, c->body).age < SELF_SAFE_AGE) return;
    agent *a = &g->cur->ag[victim];
    if (!a->alive) return;
    float dmg = HIT_DAMAGE * c->speed;
    a->hp -= dmg;
    a->hurt_t = 0.0f;
    /* The ball got `impulse` along normal (body -> ball); the body gets
     * the opposite. */
    a->v = vector_sub(a->v, vector_scale(c->normal, c->impulse * KNOCKBACK));
    g->hit_count++;
    add_hit(g, victim, shooter, dmg);
}

int gun_init(gun *g, const world *w) {
    memset(g, 0, sizeof *g);
    g->mag = MAG_SIZE;
    g->rng = 0x1234567u;
    g->n_balls = MAG_SIZE * w->n_agents;

    physics_planet pl[MAX_PLANETS];
    int n = 0;
    for (int i = 0; i < w->n_planets; i++) {
        const planet *p = &w->planets[i];
        if (p->capture <= 0.0f) continue;   /* scenery: no pull on the balls either */
        pl[n++] = (physics_planet){p->c, p->r, p->g, PLANET_REST};
    }

    int n_static = 0;
    for (int i = 0; i < w->n_props; i++) {
        if (w->props[i].kind == PROP_BOULDER) n_static++;
        if (w->props[i].kind == PROP_BEACON) n_static += 1 + (int)(w->props[i].h / (w->props[i].r * 1.6f));
    }

    physics_config c = physics_default_config();
    c.max_bodies = g->n_balls + n_static + 2 * w->n_agents;
    if (c.max_bodies > MAX_BODY_IDS) return -1;
    c.num_threads = 1;
    c.gravity = 0.0f;              /* no mutual gravity: deterministic, single thread */
    c.merge_on_contact = 0;
    c.collisions = 1;
    c.ground_settle_speed = SETTLE_SPEED;
    c.ground_grip = 0.7f;
    c.roll_friction = 1.2f;
    c.roll_resistance = 0.15f;     /* beats the other planets' sideways tug */
    c.sleep_speed = 0.12f;
    c.planets = pl;
    c.planet_count = n;
    c.max_substep_dist = 0.08f;
    c.min_substeps = 1;
    c.max_substeps = 64;
    c.on_contact = on_contact;
    c.contact_user = g;
    g->phys = physics_world_create(&c);
    if (!g->phys) return -1;
    for (int i = 0; i < MAX_BODY_IDS; i++) g->ball_of_id[i] = g->agent_of_id[i] = -1;

    for (int k = 0; k < g->n_balls; k++) {
        physics_body_desc d = {.type = PHYSICS_DYNAMIC, .mass = 1.0f, .radius = BALL_R,
                               .restitution = BALL_REST};
        g->ball[k] = physics_world_add(g->phys, &d);
        g->ball_of_id[g->ball[k]] = k;
    }
    /* Props the balls bounce off: kinematic (mass 0 = immovable). A
     * beacon's column is a stack of spheres, as it's drawn. */
    for (int i = 0; i < w->n_props; i++) {
        const prop *p = &w->props[i];
        physics_body_desc d = {.type = PHYSICS_KINEMATIC, .mass = 0.0f, .restitution = 0.5f};
        if (p->kind == PROP_BOULDER) {
            d.position = p->p;
            d.radius = p->r;
            physics_world_add(g->phys, &d);
        } else if (p->kind == PROP_BEACON) {
            int beads = (int)(p->h / (p->r * 1.6f)) + 1;
            for (int k = 0; k < beads; k++) {
                d.position = vector_add(p->p, vector_scale(p->n, p->h * ((float)k + 0.5f) / (float)beads));
                d.radius = p->r;
                physics_world_add(g->phys, &d);
            }
        }
    }
    /* Bodies and heads: kinematic too, moved to their agents every frame. */
    for (int i = 0; i < w->n_agents; i++) {
        physics_body_desc d = {.type = PHYSICS_KINEMATIC, .mass = 0.0f, .radius = BODY_R,
                               .restitution = 0.3f, .position = agent_body(w, i)};
        g->body[i] = physics_world_add(g->phys, &d);
        g->agent_of_id[g->body[i]] = i;
        d.radius = HEAD_R;
        d.position = agent_head(w, i);
        g->head[i] = physics_world_add(g->phys, &d);
        g->agent_of_id[g->head[i]] = i;
    }
    gun_reset(g);
    return 0;
}

void gun_free(gun *g) {
    physics_world_destroy(g->phys);
    g->phys = NULL;
}

void gun_reset(gun *g) {
    for (int k = 0; k < g->n_balls; k++) {
        physics_world_set_enabled(g->phys, g->ball[k], 0);
        g->shooter[k] = -1;
    }
    for (int i = 0; i < MAX_AGENTS; i++) {
        g->ammo[i] = g->n_balls / MAG_SIZE > i ? g->mag : 0;
        g->cooldown[i] = 0.0f;
    }
}

static vector muzzle_for(const world *w, int i, vector look) {
    vector up = agent_view_up(w, i);
    vector right = vector_normalize(vector_cross(up, look));
    vector cam_up = vector_cross(look, right);
    return vector_add(agent_eye(w, i), vector_add(vector_scale(look, 0.5f),
                      vector_add(vector_scale(right, 0.18f), vector_scale(cam_up, -0.2f))));
}

vector gun_muzzle_agent(const world *w, int i) { return muzzle_for(w, i, agent_look(w, i)); }

void gun_shot(const world *w, int i, vector look, vector *pos, vector *vel) {
    *pos = muzzle_for(w, i, look);
    vector aim = vector_add(agent_eye(w, i), vector_scale(look, CONVERGE));
    *vel = vector_scale(vector_normalize(vector_sub(aim, *pos)), SHOT_SPEED);
}

vector gun_muzzle(const world *w) { return gun_muzzle_agent(w, 0); }

static int free_ball(const gun *g) {
    for (int k = 0; k < g->n_balls; k++)
        if (!physics_world_body(g->phys, g->ball[k]).enabled) return k;
    return -1;
}

static void fire_one(gun *g, const world *w, int i) {
    int k = free_ball(g);
    if (k < 0) return;
    vector pos, vel;
    gun_shot(w, i, agent_look(w, i), &pos, &vel);
    /* A small random cone around it. */
    vector d = vector_normalize(vel);
    vector a = vector_normalize(vector_cross(d, fabsf(d.y) < 0.9f ? (vector){0, 1, 0} : (vector){1, 0, 0}));
    vector b = vector_cross(d, a);
    float ang = 6.2831853f * rnd(&g->rng), off = SPREAD * sqrtf(rnd(&g->rng));
    vector dir = vector_normalize(vector_add(d, vector_add(vector_scale(a, cosf(ang) * off),
                                                           vector_scale(b, sinf(ang) * off))));
    physics_world_set_enabled(g->phys, g->ball[k], 1);
    physics_world_set_position(g->phys, g->ball[k], pos);
    physics_world_set_velocity(g->phys, g->ball[k], vector_scale(dir, SHOT_SPEED));
    g->shooter[k] = i;
    g->air_t[k] = 0.0f;
    g->ammo[i]--;
    g->shots++;
}

void gun_drop_all(gun *g, const world *w, int i) {
    vector at = agent_body(w, i), up = agent_up(w, i);
    while (g->ammo[i] > 0) {
        int k = free_ball(g);
        if (k < 0) break;
        vector d = vector_normalize((vector){rnd(&g->rng) - 0.5f, rnd(&g->rng) - 0.5f, rnd(&g->rng) - 0.5f});
        physics_world_set_enabled(g->phys, g->ball[k], 1);
        physics_world_set_position(g->phys, g->ball[k], vector_add(at, vector_scale(d, 0.3f)));
        physics_world_set_velocity(g->phys, g->ball[k],
                                   vector_add(vector_scale(d, 2.0f), vector_scale(up, 1.5f)));
        g->shooter[k] = -1;
        g->air_t[k] = 0.0f;
        g->ammo[i]--;
    }
}

void gun_update(gun *g, world *w, const int *fire, float dt) {
    g->t += dt;
    g->n_hits = 0;
    for (int i = 0; i < w->n_agents; i++) {
        g->cooldown[i] -= dt;
        if (w->ag[i].alive && fire[i] && g->ammo[i] > 0 && g->cooldown[i] <= 0.0f) {
            fire_one(g, w, i);
            g->cooldown[i] = FIRE_COOLDOWN;
        }
        /* Bodies follow their agents; the dead aren't there to hit. */
        physics_world_set_enabled(g->phys, g->body[i], w->ag[i].alive);
        physics_world_set_position(g->phys, g->body[i], agent_body(w, i));
        physics_world_set_velocity(g->phys, g->body[i], w->ag[i].v);
        physics_world_set_enabled(g->phys, g->head[i], w->ag[i].alive);
        physics_world_set_position(g->phys, g->head[i], agent_head(w, i));
        physics_world_set_velocity(g->phys, g->head[i], w->ag[i].v);
    }
    g->cur = w;
    physics_world_advance(g->phys, dt);
    g->cur = NULL;

    const planet *home = &w->planets[0];
    for (int k = 0; k < g->n_balls; k++) {
        physics_body b = physics_world_body(g->phys, g->ball[k]);
        if (!b.enabled) continue;
        if (!b.sleeping) g->air_t[k] += dt;
        if (g->air_t[k] > BALL_AIR_MAX) {
            /* Looping round the planets for good: let it down onto the
             * nearest one, right under where it is. */
            int near = -1;
            float best = 1e9f;
            for (int p = 0; p < w->n_planets; p++) {
                if (w->planets[p].capture <= 0.0f) continue;
                float d = vector_magnitude(vector_sub(b.position, w->planets[p].c)) - w->planets[p].r;
                if (d < best) { best = d; near = p; }
            }
            const planet *P = &w->planets[near];
            vector n = vector_normalize(vector_sub(b.position, P->c));
            physics_world_set_position(g->phys, g->ball[k], vector_add(P->c, vector_scale(n, P->r + 2.0f)));
            physics_world_set_velocity(g->phys, g->ball[k], (vector){0, 0, 0});
            g->shooter[k] = -1;
            g->air_t[k] = 0.0f;
            g->grounded_out++;
            continue;
        }
        if (vector_magnitude(vector_sub(b.position, home->c)) > LOST_DIST) {
            /* Lost in space: it drifts back down onto home somewhere. */
            vector d = vector_normalize((vector){rnd(&g->rng) - 0.5f, rnd(&g->rng) - 0.5f, rnd(&g->rng) - 0.5f});
            physics_world_set_position(g->phys, g->ball[k], vector_add(home->c, vector_scale(d, home->r + 3.0f)));
            physics_world_set_velocity(g->phys, g->ball[k], (vector){0, 0, 0});
            g->shooter[k] = -1;
            g->air_t[k] = 0.0f;
            g->recycled++;
            continue;
        }
        /* Slow (in the world, or next to you: you can catch one you fly
         * alongside) and within reach: the nearest live agent takes it. */
        float own_speed = vector_magnitude(b.velocity);
        int best = -1;
        float best_d = PICKUP_R;
        for (int i = 0; i < w->n_agents; i++) {
            if (!w->ag[i].alive) continue;
            if (g->shooter[k] == i && b.age < SELF_SAFE_AGE) continue;
            float d = vector_magnitude(vector_sub(b.position, agent_body(w, i)));
            float rel = vector_magnitude(vector_sub(b.velocity, w->ag[i].v));
            if (d < best_d && (rel < PICKUP_SPEED || own_speed < PICKUP_SPEED)) { best = i; best_d = d; }
        }
        if (best >= 0) {
            physics_world_set_enabled(g->phys, g->ball[k], 0);
            g->shooter[k] = -1;
            g->ammo[best]++;
            g->pickups++;
        }
    }
}

void gun_update1(gun *g, world *w, int fire, float dt) {
    int f[MAX_AGENTS] = {0};
    f[0] = fire;
    gun_update(g, w, f, dt);
}

int gun_ball(const gun *g, int k, vector *p, int *resting, int *shooter) {
    physics_body b = physics_world_body(g->phys, g->ball[k]);
    if (!b.enabled) return 0;
    *p = b.position;
    *resting = b.sleeping;
    if (shooter) *shooter = g->shooter[k];
    return 1;
}
