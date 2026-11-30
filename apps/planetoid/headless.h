#ifndef PLANETOID_HEADLESS_H
#define PLANETOID_HEADLESS_H

#include "world.h"

/* Walk a scripted route (forward, turning slowly, jumping now and then)
 * for sim_seconds, render one frame on the CPU tracer to a PPM and print
 * what the walk did: how far, how many jumps / landings, the worst
 * distance from the surface while grounded. Returns the exit code. */
int run_shot(world *w, const char *path, float sim_seconds, int width, int height);

/* Time `frames` CPU renders of the spawn view. */
int run_bench(world *w, int width, int height, int frames);

#endif
