#ifndef PLANETOID_GAME_H
#define PLANETOID_GAME_H
/* The rules around the world and the gun: who's in play, who's a bot,
 * dying and coming back. Everyone plays by the same rules:
 *   - HP AGENT_HP; balls hurt (gun.c), your own too;
 *   - at 0 HP you drop every ball you carried where you stood, the last
 *     one to hit you gets the kill (not yourself), and you come back
 *     RESPAWN_TIME later, empty-handed, somewhere on a planet away from
 *     everyone else.
 * Agent 0 is you (or a bot with --bot); the enemies are bots. */

#include "bot.h"
#include "gun.h"
#include "world.h"

#define RESPAWN_TIME 4.0f
#define N_ENEMIES    3
#define FEED_N       4

typedef struct {
    char  text[48];
    float t;           /* seconds shown so far */
    int   about_you;   /* you killed or were killed */
} feed_line;

typedef struct {
    world     w;
    gun       g;
    bot_state bots[MAX_AGENTS];
    int       is_bot[MAX_AGENTS];
    float     respawn_t[MAX_AGENTS];  /* while dead: seconds left */
    int       last_hit_by[MAX_AGENTS];
    uint32_t  seed, rng;
    feed_line feed[FEED_N];
} game;

/* A world with you and n_enemies bots (one per reachable planet first).
 * player_bot: agent 0 is a bot too. Returns 0 on success. */
int  game_init(game *gm, uint32_t seed, int n_enemies, int player_bot);
void game_free(game *gm);

/* One frame. `in` / `fire` are agent 0's (ignored when it's a bot). */
void game_update(game *gm, const input *in, int fire, float dt);

const char *agent_name(int i);
/* Agent colours, for the renderer: body, then a darker one. */
void agent_colors(int i, uint8_t rgb[3], uint8_t dark[3]);

#endif
