#include "game.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static const char *NAMES[MAX_AGENTS] = {"YOU", "RED", "AMBER", "VIOLET", "TEAL", "PINK"};
static const uint8_t COLORS[MAX_AGENTS][3] = {
    {120, 200, 255}, {235, 70, 60}, {245, 170, 40}, {170, 90, 240}, {40, 200, 170}, {240, 110, 190}};

const char *agent_name(int i) { return i >= 0 && i < MAX_AGENTS ? NAMES[i] : "?"; }

void agent_colors(int i, uint8_t rgb[3], uint8_t dark[3]) {
    for (int k = 0; k < 3; k++) {
        rgb[k] = COLORS[i % MAX_AGENTS][k];
        dark[k] = (uint8_t)(COLORS[i % MAX_AGENTS][k] / 3);
    }
}

static float rnd(uint32_t *s) {
    uint32_t x = *s ? *s : 0xC0FFEEu;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    *s = x;
    return (float)(x >> 8) / 16777216.0f;
}

static void say(game *gm, int about_you, const char *fmt, const char *a, const char *b) {
    memmove(&gm->feed[1], &gm->feed[0], sizeof gm->feed[0] * (FEED_N - 1));
    snprintf(gm->feed[0].text, sizeof gm->feed[0].text, fmt, a, b);
    gm->feed[0].t = 0.0f;
    gm->feed[0].about_you = about_you;
}

/* Somewhere on a reachable planet at least `clear` metres from every live
 * agent (the best of a few tries). */
static void pick_spawn(game *gm, int self, int *planet_out, vector *up_out) {
    const world *w = &gm->w;
    float best = -1.0f;
    for (int tries = 0; tries < 24; tries++) {
        int p = (int)(rnd(&gm->rng) * (float)w->n_planets) % w->n_planets;
        if (w->planets[p].capture <= 0.0f) continue;
        vector up = vector_normalize((vector){rnd(&gm->rng) - 0.5f, rnd(&gm->rng) - 0.5f, rnd(&gm->rng) - 0.5f});
        vector at = vector_add(w->planets[p].c, vector_scale(up, w->planets[p].r));
        float nearest = 1e9f;
        for (int j = 0; j < w->n_agents; j++) {
            if (j == self || !w->ag[j].alive) continue;
            nearest = fminf(nearest, vector_magnitude(vector_sub(w->ag[j].p, at)));
        }
        if (nearest > best) { best = nearest; *planet_out = p; *up_out = up; }
        if (best > 15.0f) break;
    }
}

int game_init(game *gm, uint32_t seed, int n_enemies, int player_bot) {
    memset(gm, 0, sizeof *gm);
    gm->seed = seed;
    gm->rng = seed * 747796405u + 1u;
    world_init(&gm->w, seed);
    world *w = &gm->w;
    if (n_enemies > MAX_AGENTS - 1) n_enemies = MAX_AGENTS - 1;
    /* First enemies on the far side of each reachable planet from you,
     * then anywhere. */
    for (int e = 0; e < n_enemies; e++) {
        int p = e < 3 ? (e == 2 ? 0 : e + 1) : -1;
        vector up;
        if (p == 0) up = vector_normalize((vector){0.3f, -1.0f, 0.2f});            /* home's far side */
        else if (p > 0) up = vector_normalize(vector_sub(w->planets[p].c, w->planets[0].c));
        else pick_spawn(gm, -1, &p, &up);
        world_add_agent(w, p, up, (vector){1, 0, 0});
    }
    if (gun_init(&gm->g, w) != 0) return -1;
    for (int i = 0; i < w->n_agents; i++) {
        gm->is_bot[i] = i > 0 || player_bot;
        bot_init(&gm->bots[i], seed * 31u + (uint32_t)i);
        gm->last_hit_by[i] = -1;
    }
    return 0;
}

void game_free(game *gm) { gun_free(&gm->g); }

static void kill(game *gm, int i) {
    world *w = &gm->w;
    agent *a = &w->ag[i];
    int by = gm->last_hit_by[i];
    a->alive = 0;
    a->hp = 0.0f;
    a->deaths++;
    gun_drop_all(&gm->g, w, i);
    gm->respawn_t[i] = RESPAWN_TIME;
    if (by >= 0 && by != i) {
        w->ag[by].kills++;
        say(gm, by == 0 || i == 0, by == 0 ? "%s GOT %s" : "%s GOT %s", agent_name(by), agent_name(i));
    } else {
        say(gm, i == 0, "%s%s HIT THEMSELVES", agent_name(i), "");
    }
}

void game_update(game *gm, const input *in, int fire, float dt) {
    world *w = &gm->w;
    input ins[MAX_AGENTS] = {{0}};
    int fires[MAX_AGENTS] = {0};
    for (int i = 0; i < w->n_agents; i++) {
        if (gm->is_bot[i]) bot_think(&gm->bots[i], w, &gm->g, i, dt, &ins[i], &fires[i]);
        else if (i == 0) { ins[0] = *in; fires[0] = fire; }
    }
    world_update_agents(w, ins, dt);
    gun_update(&gm->g, w, fires, dt);

    for (int h = 0; h < gm->g.n_hits; h++) {
        const gun_hit *hit = &gm->g.hits[h];
        gm->last_hit_by[hit->victim] = hit->shooter;
    }
    for (int i = 0; i < w->n_agents; i++) {
        agent *a = &w->ag[i];
        if (a->alive && a->hp <= 0.0f) kill(gm, i);
        if (!a->alive) {
            gm->respawn_t[i] -= dt;
            if (gm->respawn_t[i] <= 0.0f) {
                int p = 0;
                vector up = {0, 1, 0};
                pick_spawn(gm, i, &p, &up);
                world_place_agent(w, i, p, up, (vector){1, 0, 0});
                gm->last_hit_by[i] = -1;
            }
        }
    }
    for (int k = 0; k < FEED_N; k++) gm->feed[k].t += dt;
}
