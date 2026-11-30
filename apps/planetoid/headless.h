#ifndef PLANETOID_HEADLESS_H
#define PLANETOID_HEADLESS_H

#include "world.h"

/* Play a script for sim_seconds, render one frame on the CPU tracer to a
 * PPM and print what happened. Scripts:
 *   walk  forward, turning slowly, hopping now and then
 *   hop   after half a second, plan a launch to the next planet (FROST),
 *         turn to it, charge, release and fly
 * Returns the exit code. */
int run_shot(world *w, const char *path, const char *script, float sim_seconds,
             int width, int height);

/* Time `frames` CPU renders of the spawn view. */
int run_bench(world *w, int width, int height, int frames);

#endif
