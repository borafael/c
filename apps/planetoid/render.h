#ifndef PLANETOID_RENDER_H
#define PLANETOID_RENDER_H

/* Turns the world into pixels: a starfield sky, the planets and what
 * stands on them, raytraced from the player's eye with the camera's up
 * taken from the planet under their feet; then bloom, vignette and HUD. */

#include "postfx.h"
#include "renderer.h"
#include "scene.h"
#include "game.h"

#include <stdint.h>

typedef struct {
    postfx_bloom_ctx *bloom;
    int bloom_on;
    int debug;            /* F3: altitude / speed / frame readout */
} fx_state;

/* Builds the star texture (once). */
void render_init(void);

/* The game from agent 0's eye: planets, props, agents, balls, HUD. */
void render_frame(const game *gm, rt_renderer *rnd, scene *s, scene_camera *cam,
                  uint32_t *px, int width, int height, fx_state *fx);

#endif
