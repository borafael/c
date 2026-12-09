#ifndef SOCCER_APP_H
#define SOCCER_APP_H

#include "match.h"
#include "render.h"

/* The windowed game: title / play / pause / options / full-time screens
 * and their input. main.c parses the command line into this. */
typedef struct {
    match_config mc;
    cam_mode     cam;
    int          prefer_gpu;
    int          fullscreen;
    int          no_menu;      /* skip the title: straight into the match */
    int          shadows;      /* start with shadows on (G toggles) */
    int          night;        /* night match: corner floodlights (N toggles) */
    int          figures;      /* sphere-skeleton players (F toggles) */
} app_options;

int run_app(const app_options *o);

#endif
