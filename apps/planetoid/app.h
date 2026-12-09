#ifndef PLANETOID_APP_H
#define PLANETOID_APP_H

#include "renderer.h"
#include "game.h"

#define INIT_WINDOW_W 960
#define INIT_WINDOW_H 600

typedef struct {
    rt_backend preferred;   /* OpenGL falls back to CPU */
    int fullscreen;
    uint32_t seed;          /* R restarts with these */
    int enemies, bot;
} app_config;

/* Open the window and run until the player quits. Returns the exit code. */
int app_run(game *gm, const app_config *cfg);

#endif
