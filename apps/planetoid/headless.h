#ifndef PLANETOID_HEADLESS_H
#define PLANETOID_HEADLESS_H

#include "game.h"

/* Play a script for sim_seconds, render one frame on the CPU tracer to a
 * PPM and print what happened. Scripts:
 *   walk  forward, turning slowly, hopping now and then
 *   hop   after half a second, plan a launch to the next planet (FROST),
 *         turn to it, charge, release and fly
 *   shoot spray the whole magazine while turning, then walk ahead
 *         collecting whatever comes down
 *   fight you're a bot too: everyone fights for sim_seconds
 * The enemies (bots) play whatever the script; --enemies 0 for none.
 * Returns the exit code. */
int run_shot(game *gm, const char *path, const char *script, float sim_seconds,
             int width, int height);

/* Time `frames` CPU renders: of the spawn view, or (fight_seconds > 0)
 * after everyone has fought that long, with balls out. */
int run_bench(game *gm, int width, int height, int frames, float fight_seconds);

#endif
