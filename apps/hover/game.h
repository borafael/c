#ifndef HOVER_GAME_H
#define HOVER_GAME_H

/* Race rules on top of the physics: progress round the centerline,
 * laps through ordered checkpoints, respawn, and a line-following bot.
 * Nothing here moves the ship except respawning it. */

#include "course.h"
#include "hover.h"

#define GAME_CHECKPOINTS 4   /* quarters of the lap; 0 is the line */

typedef struct {
    course      *c;
    hover_params p;
    hover_ship   ship;
    float        accum;

    int   progress;        /* nearest centerline sample */
    int   last_road;       /* progress when last over road: respawn point */
    unsigned cp_mask;      /* checkpoints passed this lap */
    int   lap;             /* 1-based */
    float lap_time, best_lap, last_lap, race_time;
    int   wrong_way;
    float upset_time;      /* upside down / stuck timer */
    float off_time;        /* on sand below the road (water levels) */
    int   splashes;        /* fell in the sea */
    int   respawns;
    int   walls;           /* wall hits (rising edges) */
    int   wall_prev;
    float max_air;         /* longest airborne stretch, s */
    float flash;           /* seconds of HUD flash left (impacts, laps) */
    char  message[32];
    float message_time;
} game;

void game_init(game *g, course *c);
void game_respawn(game *g);
void game_update(game *g, hover_input in, float frame_dt);

/* The bot's input for the current state. */
hover_input game_bot_input(const game *g);

#endif
