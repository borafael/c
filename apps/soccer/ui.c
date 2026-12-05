#include "ui.h"
#include "flags.h"

#include <stdio.h>

/* The screens around the game: a title screen over a quiet AI-vs-AI match
 * with the chosen teams, pause, options and full time. menu.c draws them
 * and handles keys and the mouse; what each item does is in
 * on_menu_event in app.c. */

#define COUNT(a) ((int)(sizeof (a) / sizeof (a)[0]))
#define MAX_MINUTES 15

ui_settings ui;

static const char *const MODE_NAMES[]   = {"MATCH", "PRACTICE"};
static const char *const CAMERA_NAMES[] = {"BROADCAST", "TACTICAL", "FOLLOW"};
static const char *const OFF_ON[]       = {"OFF", "ON"};
static char minute_buf[MAX_MINUTES + 1][8];
static const char *minute_names[MAX_MINUTES + 1];
static char control_buf[3][12];
static const char *control_names[3] = {control_buf[0], control_buf[1], control_buf[2]};
static char title_footer[64], fulltime_footer[48];

static menu_item title_items[] = {
    [T_START]   = {.kind = MENU_ACTION, .label = "START"},
    [T_MODE]    = {.kind = MENU_VALUE,  .label = "MODE", .value = &ui.practice,
                   .min = 0, .max = 1, .step = 1, .names = MODE_NAMES},
    [T_HOME]    = {.kind = MENU_VALUE,  .label = "HOME"},
    [T_AWAY]    = {.kind = MENU_VALUE,  .label = "AWAY"},
    [T_PLAYERS] = {.kind = MENU_VALUE,  .label = "PLAYERS", .value = &ui.players,
                   .min = TEAM_MIN, .max = TEAM_MAX, .step = 1},
    [T_MINUTES] = {.kind = MENU_VALUE,  .label = "MINUTES", .value = &ui.minutes,
                   .min = 0, .max = MAX_MINUTES, .step = 1, .names = minute_names},
    [T_CONTROL] = {.kind = MENU_VALUE,  .label = "YOU PLAY", .value = &ui.control,
                   .min = 0, .max = 2, .step = 1, .names = control_names},
    [T_OPTIONS] = {.kind = MENU_ACTION, .label = "OPTIONS"},
    [T_QUIT]    = {.kind = MENU_ACTION, .label = "QUIT"},
};
menu title_menu = {.title = "SPHERE SOCCER", .items = title_items,
                   .count = COUNT(title_items), .footer = title_footer, .centered = 1};

static menu_item pause_items[] = {
    [P_RESUME]  = {.kind = MENU_ACTION, .label = "RESUME"},
    [P_RESTART] = {.kind = MENU_ACTION, .label = "RESTART"},
    [P_OPTIONS] = {.kind = MENU_ACTION, .label = "OPTIONS"},
    [P_TITLE]   = {.kind = MENU_ACTION, .label = "MAIN MENU"},
    [P_QUIT]    = {.kind = MENU_ACTION, .label = "QUIT"},
};
menu pause_menu = {.title = "PAUSED", .items = pause_items, .count = COUNT(pause_items)};

static menu_item option_items[] = {
    [O_CAMERA]     = {.kind = MENU_VALUE, .label = "CAMERA", .value = &ui.camera,
                      .min = 0, .max = CAM_COUNT - 1, .step = 1, .names = CAMERA_NAMES},
    [O_RENDERER]   = {.kind = MENU_VALUE, .label = "RENDERER"},
    [O_RES]        = {.kind = MENU_VALUE, .label = "RESOLUTION"},
    [O_FULLSCREEN] = {.kind = MENU_VALUE, .label = "FULLSCREEN", .value = &ui.fullscreen,
                      .min = 0, .max = 1, .step = 1, .names = OFF_ON},
    [O_BACK]       = {.kind = MENU_ACTION, .label = "BACK"},
};
menu options_menu = {.title = "OPTIONS", .items = option_items,
                     .count = COUNT(option_items), .footer = "ESC BACK"};

static menu_item fulltime_items[] = {
    [F_AGAIN] = {.kind = MENU_ACTION, .label = "PLAY AGAIN"},
    [F_TITLE] = {.kind = MENU_ACTION, .label = "MAIN MENU"},
    [F_QUIT]  = {.kind = MENU_ACTION, .label = "QUIT"},
};
menu fulltime_menu = {.title = "FULL TIME", .items = fulltime_items,
                      .count = COUNT(fulltime_items), .footer = fulltime_footer};

/* A match needs TEAM_MIN a side; practice works down to one player. */
static void player_range(void) {
    menu_item *pl = &title_items[T_PLAYERS];
    pl->min = ui.practice ? 1 : TEAM_MIN;
    if (ui.players < pl->min) ui.players = pl->min;
    if (ui.players > TEAM_MAX) ui.players = TEAM_MAX;
}

void ui_init(void) {
    snprintf(minute_buf[0], sizeof minute_buf[0], "ENDLESS");
    for (int i = 0; i <= MAX_MINUTES; i++) {
        if (i > 0) snprintf(minute_buf[i], sizeof minute_buf[i], "%d", i);
        minute_names[i] = minute_buf[i];
    }
    if (ui.minutes < 0) ui.minutes = 0;
    if (ui.minutes > MAX_MINUTES) ui.minutes = MAX_MINUTES;
    player_range();
}

void ui_refresh(int gpu_active, int can_switch, int render_h) {
    const country *h = country_get(ui.home), *a = country_get(ui.away);
    snprintf(title_items[T_HOME].text, sizeof title_items[T_HOME].text, "%s", h->code);
    snprintf(title_items[T_AWAY].text, sizeof title_items[T_AWAY].text, "%s", a->code);
    snprintf(control_buf[CONTROL_HOME], sizeof control_buf[0], "%s", h->code);
    snprintf(control_buf[CONTROL_AWAY], sizeof control_buf[0], "%s", a->code);
    snprintf(control_buf[CONTROL_WATCH], sizeof control_buf[0], "NOBODY");
    title_items[T_AWAY].disabled = ui.practice;
    title_items[T_CONTROL].disabled = ui.practice;
    if (ui.practice) snprintf(title_footer, sizeof title_footer, "%s - NO OPPONENTS", h->name);
    else snprintf(title_footer, sizeof title_footer, "%s V %s", h->name, a->name);

    snprintf(option_items[O_RENDERER].text, sizeof option_items[O_RENDERER].text,
             "%s", gpu_active ? "GPU" : "CPU");
    option_items[O_RENDERER].disabled = !can_switch;
    snprintf(option_items[O_RES].text, sizeof option_items[O_RES].text, "%dP", render_h);
}

void ui_step_country(int item, int dir) {
    int *v = item == T_HOME ? &ui.home : &ui.away;
    int other = item == T_HOME ? ui.away : ui.home;
    int n = country_count();
    do *v = ((*v + dir) % n + n) % n; while (*v == other);
}

void ui_mode_changed(void) {
    player_range();
    /* Practice is endless by default; a match needs a clock. */
    if (ui.practice) ui.minutes = 0;
    else if (ui.minutes == 0) ui.minutes = 4;
}

match_config ui_match_config(uint32_t seed) {
    return (match_config){
        .team_size = ui.players, .home = ui.home, .away = ui.away,
        .human_team = ui.practice ? 0 : (ui.control == CONTROL_WATCH ? -1 : ui.control),
        .minutes = (float)ui.minutes, .practice = ui.practice, .seed = seed,
    };
}

void ui_set_fulltime(const match *m) {
    const country *a = country_get(m->team[0].country), *b = country_get(m->team[1].country);
    snprintf(fulltime_footer, sizeof fulltime_footer, "%s %d - %d %s", a->code,
             m->team[0].score, m->team[1].score, b->code);
}
