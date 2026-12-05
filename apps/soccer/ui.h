#ifndef SOCCER_UI_H
#define SOCCER_UI_H

/* The menus' contents (title, pause, options, full time) and the match
 * settings they edit. menu.c is the generic widget (a copy of
 * ricochet's); app.c decides what each item does. */

#include "match.h"
#include "menu.h"
#include "render.h"

typedef enum { SCREEN_PLAY, SCREEN_TITLE, SCREEN_PAUSE, SCREEN_OPTIONS, SCREEN_FULLTIME } screen_id;

enum { T_START, T_MODE, T_HOME, T_AWAY, T_PLAYERS, T_MINUTES, T_CONTROL, T_OPTIONS, T_QUIT };
enum { P_RESUME, P_RESTART, P_OPTIONS, P_TITLE, P_QUIT };
enum { O_CAMERA, O_RENDERER, O_RES, O_FULLSCREEN, O_BACK };
enum { F_AGAIN, F_TITLE, F_QUIT };

enum { CONTROL_HOME, CONTROL_AWAY, CONTROL_WATCH };

/* What the title menu sets up, seeded from the command line. */
typedef struct {
    int practice;      /* MODE: 0 match, 1 practice */
    int home, away;    /* country indices, never equal */
    int players;       /* per side incl. keeper: 3..11, practice 1..11 */
    int minutes;       /* 0 = endless */
    int control;       /* CONTROL_* (practice: always the home side) */
    int camera;        /* cam_mode */
    int fullscreen;
} ui_settings;

extern ui_settings ui;
extern menu title_menu, pause_menu, options_menu, fulltime_menu;

/* Fill the static texts and ranges once, after `ui` is seeded. */
void ui_init(void);
/* Texts and ranges that follow `ui` and live state. */
void ui_refresh(int gpu_active, int can_switch, int render_h);
/* HOME or AWAY stepped by dir: wraps, skips the other side's country. */
void ui_step_country(int item, int dir);
/* MODE stepped: player and minute ranges follow. */
void ui_mode_changed(void);
/* The match the settings describe (seed and minutes included). */
match_config ui_match_config(uint32_t seed);
/* Full-time menu footer: the final score. */
void ui_set_fulltime(const match *m);

#endif
