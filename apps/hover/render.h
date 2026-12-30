#ifndef HOVER_RENDER_H
#define HOVER_RENDER_H

/* Scene for the course + ship, the chase camera, and the HUD.
 * The course's solids are added to the scene once; only the ship's
 * primitives and the camera change per frame. */

#include <stdint.h>

#include "game.h"
#include "scene.h"

typedef struct {
    scene        *s;
    scene_camera *cam;
    int           light;
    int           shadows;
    vector        cam_pos, cam_look, cam_up;
    int           cam_ready;
    float         cam_zoom;
    /* Ship rig: primitive indices into the scene. */
    int hull, nose, canopy, fin, wing_l, wing_r, eng_l, eng_r, glow_l, glow_r;
    int m_glow, m_glow_hot;
    uint32_t *sky_px;   /* baked sky + sun, the scene's background */
    int       m_sea;    /* the sea's material (ripples animate), -1 = none */
} render_state;

int  render_init(render_state *r, const course *c);
void render_free(render_state *r);
void render_set_shadows(render_state *r, int on);

/* Pose the ship, move the camera (dt smooths it; dt <= 0 snaps). */
void render_update(render_state *r, const game *g, hover_input in, float dt);

/* HUD after postfx. help: show the key legend. */
void render_hud(const render_state *r, const game *g, uint32_t *px, int w, int h,
                int help, const char *tune_msg);

#endif
