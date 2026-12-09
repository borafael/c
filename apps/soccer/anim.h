#ifndef SOCCER_ANIM_H
#define SOCCER_ANIM_H

#include "figure.h"
#include "match.h"

/* Poses for the sphere figures. Everything is worked out from the match
 * state (velocity, facing, player.stride / action / action_t, the ball,
 * the phase), so a replay copy poses exactly like the live game:
 *   - running is a cycle on player.stride, with stride, knee lift, arm
 *     swing and lean growing with speed (standing still at 0);
 *   - one-off moves (kick, throw-in, slide, keeper dive) are short lists
 *     of keyframed poses, played from player.action_t and faded out;
 *   - a few states hold a pose: winding up a kick, a keeper holding the
 *     ball, the goal celebration. */

/* Run cycles (two steps) per metre at `speed` m/s: longer strides when
 * faster. match.c advances player.stride with it. */
static inline float anim_cycles_per_metre(float speed) {
    return 1.0f / (1.7f + 0.3f * speed);
}

figure_pose anim_pose(const match *m, int pid);

/* A fouled player lies in pieces through the dead-ball pause and the
 * restart's banner, then pulls itself together. -1 when it's whole;
 * otherwise 0..1 of the way back together, with *since = seconds since
 * the foul. */
float anim_scatter(const match *m, int pid, float *since);

#endif
