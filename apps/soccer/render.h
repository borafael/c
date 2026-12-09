#ifndef SOCCER_RENDER_H
#define SOCCER_RENDER_H

#include <stdint.h>
#include "scene.h"
#include "match.h"

/* Turns a match into a raytracer scene each frame and draws the HUD on
 * the finished framebuffer. Owns every texture the scene borrows. */

typedef enum { CAM_BROADCAST, CAM_TACTICAL, CAM_FOLLOW, CAM_COUNT } cam_mode;

typedef struct {
    uint32_t *pitch_px;
    int       pitch_size;
    float     pitch_span;
    uint32_t *flag_body[2];                     /* per team, body space */
    uint32_t *player_px[2 * TEAM_MAX];          /* per player, world space */
    uint32_t *kit_body[2 * TEAM_MAX];           /* figures' chest per player, body space */
    int       kit_baked[2 * TEAM_MAX];          /* what kit_body holds (number, keeper), -1 none */
    uint32_t *ball_px;
    int       home, away, team_size;            /* what the textures were built for */
    /* Smoothed camera target. */
    vector    cam_target;
    int       cam_init;
    vector    cam_pos;                          /* follow cam: smoothed eye */
    float     cam_heading;                      /* follow cam: smoothed yaw */
    int       cam_follow;                       /* follow cam: who, -1 none */
    int       replay;                           /* drawing a replay (set by the caller) */
    int       cam_replay;                       /* follow cam: `replay` it was last placed for */
    cam_mode  cam;
    int       shadows;                          /* the lights cast shadows (shadow rays) */
    int       night;                            /* no sun: four corner floodlights */
    int       figures;                          /* players as sphere skeletons (figure.c) */
} render_ctx;

int  render_init(render_ctx *r, const match *m);
void render_dispose(render_ctx *r);
/* Rebuild textures if the teams or pitch size changed. */
void render_sync(render_ctx *r, const match *m);

void render_build(render_ctx *r, scene *s, const match *m);
/* Ease the camera toward the action; dt <= 0 snaps. */
void render_camera(render_ctx *r, scene_camera *cam, const match *m, float dt);
/* Replay of a goal: high behind the goal at x = side * half_len, from
 * the crowd, following the ball. dt <= 0 snaps. */
void render_replay_camera(render_ctx *r, scene_camera *cam, const match *m, int side, float dt);
enum {
    HUD_HELP       = 1,   /* the controls strip at the bottom */
    HUD_NO_BANNERS = 2,   /* a menu is open: skip GOAL / kickoff / FULL TIME */
    HUD_REPLAY     = 4,   /* showing a recorded frame: REPLAY tag, no banners */
    HUD_REPLAY_SKIP = 8,  /* ... and how to skip it */
    HUD_REPLAY_OFFER = 16, /* dead ball: "B REPLAY" (the play that just ended) */
};
void render_hud(const render_ctx *r, const match *m, uint32_t *px, int w, int h,
                int flags);

#endif
