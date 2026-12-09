/* The windowed game: an SDL window with a GL blit of the raytraced frame,
 * and the screens around the match (title over an AI-vs-AI match, play,
 * pause, options, full time) with their input. Menus are drawn by menu.c
 * over the finished frame; ui.c holds their contents. */

#include "app.h"
#include "flags.h"
#include "hud.h"
#include "menu.h"
#include "replay.h"
#include "ui.h"

#include "renderer.h"
#include "viewport.h"
#include "scene.h"

#include <SDL2/SDL.h>
#define GL_GLEXT_PROTOTYPES 1
#include "gl_compat.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

/* Hybrid laptops (an integrated GPU plus an NVIDIA / AMD discrete one)
 * give a program the integrated GPU unless the executable asks for the
 * fast one. These exported symbols are how it asks on Windows; on Linux
 * the driver decides (PRIME offload: prime-run, or
 * __NV_PRIME_RENDER_OFFLOAD=1 __GLX_VENDOR_LIBRARY_NAME=nvidia). */
#ifdef _WIN32
__declspec(dllexport) unsigned long NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
#endif

#define INIT_WINDOW_W 1280
#define INIT_WINDOW_H 720
#define FOV (M_PI / 3.4f)
#define RENDER_SCALE_MIN 1
#define RENDER_SCALE_MAX 4
#define HELP_SECONDS 10.0f
#define FULLTIME_MENU_DELAY 2.5f   /* let FULL TIME sink in before the menu */
#define ATTRACT_MINUTES 2.0f       /* the match behind the title screen */
#define ATTRACT_NEXT 4.0f          /* seconds after its full time: kick off again */
#define REPLAY_SECONDS 12.0f       /* how much play is kept for replays */
#define GOAL_REPLAY_DELAY 1.2f     /* celebrate a moment, then show the goal again */
#define INSTANT_REPLAY 6.0f        /* B: the last seconds again */

typedef struct {
    SDL_Window   *window;
    SDL_GLContext gl_ctx;
    char          gpu[96];         /* GL_RENDERER, shown in the title bar */
    int           window_w, window_h;
    rt_renderer  *cpu_rnd, *gpu_rnd, *active;
    int           gpu_avail;       /* OpenGL backend built and not failed;
                                    * gpu_rnd is created on first use */
    GLuint        tex, fbo;
    uint32_t     *pixels;
    int           render_scale, render_w, render_h;
    rt_viewport   viewport;

    match        *m;
    render_ctx    rc;
    scene        *s;
    scene_camera *camera;

    screen_id     screen;
    screen_id     options_from;    /* where BACK returns from OPTIONS */
    int           attract;         /* AI vs AI behind the title screen */
    float         over_t;          /* seconds since full time */
    float         help_t;          /* seconds since kickoff (help strip) */
    float         ui_t;            /* menu pulse clock */
    match_input   in;
    int           shoot_state;     /* see read_held_keys */
    replay        rp;
    long          goal_frame;      /* replay frame of the last goal, -1 none pending */
    int           goal_side;
    int           replay_cam;      /* the replay's own camera: a cam_mode, or
                                    * -1 behind the goal (goal replays) */
    match_phase   prev_phase;
    int           quit;
} app;

/* ------------------------------------------------------------ Display */

static void display_pixels(const app *a) {
    glBindTexture(GL_TEXTURE_2D, a->tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, a->render_w, a->render_h,
                    GL_BGRA, GL_UNSIGNED_BYTE, a->pixels);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, a->fbo);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, a->tex, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, a->render_w, a->render_h, 0, a->window_h, a->window_w, 0,
                      GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
}

/* (Re)size the render buffer to window / render_scale. */
static int app_resize(app *a) {
    a->render_w = a->window_w / a->render_scale;
    a->render_h = a->window_h / a->render_scale;
    free(a->pixels);
    a->pixels = calloc((size_t)a->render_w * a->render_h, sizeof(uint32_t));
    if (!a->pixels) return 0;
    a->viewport = (rt_viewport){a->render_w, a->render_h, FOV};
    glBindTexture(GL_TEXTURE_2D, a->tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, a->render_w, a->render_h, 0, GL_BGRA,
                 GL_UNSIGNED_BYTE, NULL);
    return 1;
}

static void app_set_fullscreen(app *a, int on) {
    ui.fullscreen = on;
    SDL_SetWindowFullscreen(a->window, on ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    SDL_GetWindowSize(a->window, &a->window_w, &a->window_h);
    app_resize(a);
}

/* dir > 0 = sharper (smaller scale). */
static void app_step_res(app *a, int dir) {
    int s = a->render_scale - dir;
    if (s < RENDER_SCALE_MIN || s > RENDER_SCALE_MAX) return;
    a->render_scale = s;
    app_resize(a);
}

/* Create the OpenGL renderer the first time it's wanted. Its constructor
 * compiles one big compute shader, which some drivers (NVIDIA) take
 * minutes over on a first run, before their disk cache has it; doing it
 * lazily keeps that off the way to the title screen, and a notice on the
 * last frame says why the window froze. */
static int ensure_gpu(app *a) {
    if (a->gpu_rnd) return 1;
    if (!a->gpu_avail) return 0;
    hud_target t = {a->pixels, a->render_w, a->render_h};
    int sc = a->render_h / 150 > 0 ? a->render_h / 150 : 1;
    hud_tint(t, 0x04140Au, 0.7f);
    hud_text_center(t, a->render_h / 2 - 8 * sc, "PREPARING THE GPU RENDERER", 2 * sc, 0xFFF4F7F0u);
    hud_text_center(t, a->render_h / 2 + 12 * sc, "THE FIRST RUN ON A NEW DRIVER CAN TAKE A WHILE", sc, 0xFF9DBBA4u);
    display_pixels(a);
    SDL_GL_SwapWindow(a->window);
    SDL_PumpEvents();
    fprintf(stderr, "Compiling the OpenGL renderer...\n");
    Uint32 t0 = SDL_GetTicks();
    a->gpu_rnd = rt_renderer_create(RT_BACKEND_OPENGL);
    fprintf(stderr, "  %s after %.1f s\n", a->gpu_rnd ? "ready" : "failed",
            (SDL_GetTicks() - t0) / 1000.0f);
    if (!a->gpu_rnd) a->gpu_avail = 0;
    return a->gpu_rnd != NULL;
}

static void app_toggle_backend(app *a) {
    if (a->active == a->cpu_rnd && ensure_gpu(a)) a->active = a->gpu_rnd;
    else if (a->cpu_rnd) a->active = a->cpu_rnd;
    fprintf(stderr, "Renderer: %s\n", rt_renderer_name(a->active));
}

/* ------------------------------------------------------------- Screens */

/* Swap in a fresh match; the old one stays if creation fails. */
static void set_match(app *a, const match_config *c) {
    match *nm = match_create(c);
    if (!nm) return;
    match_destroy(a->m);
    a->m = nm;
    render_sync(&a->rc, a->m);
    replay_clear(&a->rp);
    a->goal_frame = -1;
    a->prev_phase = a->m->phase;
    a->rc.cam_init = 0;
    a->over_t = 0.0f;
    a->help_t = 0.0f;
}

static void clear_input(app *a) {
    a->in = (match_input){0};
    a->shoot_state = 1;   /* a K held through the menu doesn't shoot */
}

/* The title screen's background: the chosen teams, AI vs AI. */
static void start_attract(app *a) {
    match_config c = ui_match_config((uint32_t)time(NULL));
    c.practice = 0;
    c.human_team = -1;
    c.minutes = ATTRACT_MINUTES;
    if (c.team_size < TEAM_MIN) c.team_size = TEAM_MIN;
    set_match(a, &c);
}

static void enter_title(app *a) {
    a->attract = 1;
    start_attract(a);
    a->screen = SCREEN_TITLE;
    title_menu.sel = T_START;
}

static void start_game(app *a) {
    match_config c = ui_match_config((uint32_t)time(NULL));
    a->attract = 0;
    set_match(a, &c);
    a->screen = SCREEN_PLAY;
    clear_input(a);
}

static void pause_game(app *a) {
    a->screen = SCREEN_PAUSE;
    pause_menu.sel = P_RESUME;
}

static void resume_game(app *a) {
    a->screen = SCREEN_PLAY;
    clear_input(a);
}

static void open_options(app *a) {
    a->options_from = a->screen;
    a->screen = SCREEN_OPTIONS;
    options_menu.sel = O_CAMERA;
}

static menu *current_menu(const app *a) {
    switch (a->screen) {
    case SCREEN_TITLE:    return &title_menu;
    case SCREEN_PAUSE:    return &pause_menu;
    case SCREEN_OPTIONS:  return &options_menu;
    case SCREEN_FULLTIME: return &fulltime_menu;
    default:              return NULL;
    }
}

static void on_menu_event(app *a, menu_event ev) {
    switch (a->screen) {
    case SCREEN_TITLE:
        if (ev.kind == MENU_BACK) title_menu.sel = T_QUIT;   /* ESC again + Enter quits */
        if (ev.kind == MENU_CHANGED) {
            switch (ev.item) {
            case T_HOME: case T_AWAY: ui_step_country(ev.item, ev.dir); break;
            case T_MODE: ui_mode_changed(); break;
            default: break;
            }
            /* The match behind the menu follows the teams and size. */
            if (ev.item == T_HOME || ev.item == T_AWAY || ev.item == T_PLAYERS ||
                ev.item == T_MODE)
                start_attract(a);
            break;
        }
        if (ev.kind != MENU_ACTIVATE) break;
        if (ev.item == T_START) start_game(a);
        else if (ev.item == T_OPTIONS) open_options(a);
        else if (ev.item == T_QUIT) a->quit = 1;
        break;
    case SCREEN_PAUSE:
        if (ev.kind == MENU_BACK) { resume_game(a); break; }
        if (ev.kind != MENU_ACTIVATE) break;
        switch (ev.item) {
        case P_RESUME:  resume_game(a); break;
        case P_RESTART: start_game(a); break;
        case P_OPTIONS: open_options(a); break;
        case P_TITLE:   enter_title(a); break;
        case P_QUIT:    a->quit = 1; break;
        }
        break;
    case SCREEN_OPTIONS:
        if (ev.kind == MENU_BACK || (ev.kind == MENU_ACTIVATE && ev.item == O_BACK)) {
            a->screen = a->options_from;
            break;
        }
        if (ev.kind != MENU_CHANGED) break;
        switch (ev.item) {
        case O_RENDERER:   app_toggle_backend(a); break;
        case O_RES:        app_step_res(a, ev.dir); break;
        case O_FULLSCREEN: app_set_fullscreen(a, ui.fullscreen); break;
        default: break;   /* camera: the new value is enough */
        }
        break;
    case SCREEN_FULLTIME:
        if (ev.kind == MENU_BACK) { enter_title(a); break; }
        if (ev.kind != MENU_ACTIVATE) break;
        if (ev.item == F_AGAIN) start_game(a);
        else if (ev.item == F_TITLE) enter_title(a);
        else a->quit = 1;
        break;
    default:
        break;
    }
}

/* --------------------------------------------------------------- Input */

static void menu_input(app *a, menu *m, const SDL_Event *e) {
    menu_event ev = {MENU_NONE, -1, 0};
    /* Window pixels -> render-buffer pixels (the blit stretches). */
    int mx = 0, my = 0;
    if (e->type == SDL_MOUSEMOTION) { mx = e->motion.x; my = e->motion.y; }
    else if (e->type == SDL_MOUSEBUTTONDOWN) { mx = e->button.x; my = e->button.y; }
    else if (e->type == SDL_MOUSEWHEEL) SDL_GetMouseState(&mx, &my);
    mx = a->window_w > 0 ? mx * a->render_w / a->window_w : 0;
    my = a->window_h > 0 ? my * a->render_h / a->window_h : 0;

    if (e->type == SDL_KEYDOWN) {
        switch (e->key.keysym.sym) {
        case SDLK_UP:    case SDLK_w: ev = menu_on_key(m, MENU_KEY_UP); break;
        case SDLK_DOWN:  case SDLK_s: ev = menu_on_key(m, MENU_KEY_DOWN); break;
        case SDLK_LEFT:  case SDLK_a: ev = menu_on_key(m, MENU_KEY_LEFT); break;
        case SDLK_RIGHT: case SDLK_d: ev = menu_on_key(m, MENU_KEY_RIGHT); break;
        case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE:
            if (!e->key.repeat) ev = menu_on_key(m, MENU_KEY_OK);
            break;
        case SDLK_ESCAPE: case SDLK_BACKSPACE:
            if (!e->key.repeat) ev = menu_on_key(m, MENU_KEY_BACK);
            break;
        case SDLK_p:   /* P pauses, so it resumes too */
            if (!e->key.repeat && a->screen == SCREEN_PAUSE) resume_game(a);
            break;
        default: break;
        }
    } else if (e->type == SDL_MOUSEMOTION) {
        ev = menu_on_motion(m, mx, my);
    } else if (e->type == SDL_MOUSEBUTTONDOWN) {
        int b = e->button.button == SDL_BUTTON_LEFT ? 1 : e->button.button == SDL_BUTTON_RIGHT ? 3 : 0;
        ev = menu_on_click(m, mx, my, b);
    } else if (e->type == SDL_MOUSEWHEEL) {
        ev = menu_on_wheel(m, mx, my, e->wheel.y);
    }
    if (ev.kind != MENU_NONE) on_menu_event(a, ev);
}

/* Keys while playing. */
static void end_replay(app *a) {
    replay_stop(&a->rp);
    a->rc.cam_init = 0;     /* cut straight back to the live camera */
    a->shoot_state = 1;     /* a K that skipped it doesn't also shoot */
}

static void play_key(app *a, SDL_Keycode key) {
    if (a->rp.active) {
        /* During a replay most keys skip it. */
        switch (key) {
        case SDLK_ESCAPE: case SDLK_p: pause_game(a); return;
        case SDLK_c:
            /* Cycle the replay's camera (behind the goal first, for a
             * goal), leaving the live one alone. */
            a->replay_cam++;
            if (a->replay_cam >= CAM_COUNT) a->replay_cam = a->rp.goal_side ? -1 : 0;
            a->rc.cam_init = 0;
            return;
        case SDLK_SPACE: case SDLK_j: case SDLK_k: case SDLK_b:
        case SDLK_RETURN: case SDLK_KP_ENTER:
            end_replay(a);
            return;
        default: return;
        }
    }
    switch (key) {
    case SDLK_b:
        /* At a dead ball, the play that led to it; otherwise the last
         * few seconds. */
        if ((a->m->phase == PHASE_OUT || a->m->phase == PHASE_RESTART) && replay_start_play(&a->rp)) {
            a->replay_cam = ui.camera;
            a->rc.cam_init = 0;
        } else if (a->m->phase != PHASE_FULLTIME && replay_start_last(&a->rp, INSTANT_REPLAY)) {
            a->replay_cam = ui.camera;
            a->rc.cam_init = 0;
        }
        break;
    case SDLK_ESCAPE: case SDLK_p: pause_game(a); break;
    case SDLK_j: a->in.pass = 1; break;
    case SDLK_SPACE: a->in.slide = 1; break;
    case SDLK_l: case SDLK_q: a->in.switch_player = 1; break;
    case SDLK_r:
        match_restart(a->m);
        replay_clear(&a->rp);
        a->goal_frame = -1;
        a->rc.cam_init = 0;
        a->over_t = 0.0f;
        break;
    case SDLK_c: ui.camera = (ui.camera + 1) % CAM_COUNT; break;
    case SDLK_g: a->rc.shadows = !a->rc.shadows; break;
    case SDLK_n: a->rc.night = !a->rc.night; break;
    case SDLK_f: a->rc.figures = !a->rc.figures; break;
    case SDLK_m:
        /* Practice <-> match: a fresh match with the other setting. */
        ui.practice = !ui.practice;
        ui_mode_changed();
        start_game(a);
        break;
    case SDLK_h: a->help_t = a->help_t < HELP_SECONDS ? HELP_SECONDS : 0.0f; break;
    default: break;
    }
}

/* Held keys, mapped through the camera so "up" is always away from the
 * viewer. */
static void read_held_keys(app *a) {
    const Uint8 *k = SDL_GetKeyboardState(NULL);
    float ix = (float)((k[SDL_SCANCODE_D] || k[SDL_SCANCODE_RIGHT]) - (k[SDL_SCANCODE_A] || k[SDL_SCANCODE_LEFT]));
    float iy = (float)((k[SDL_SCANCODE_W] || k[SDL_SCANCODE_UP]) - (k[SDL_SCANCODE_S] || k[SDL_SCANCODE_DOWN]));
    vector fwd = vector_normalize((vector){a->camera->forward.x, 0, a->camera->forward.z});
    vector right = vector_normalize((vector){a->camera->right.x, 0, a->camera->right.z});
    vector mv = vector_add(vector_scale(right, ix), vector_scale(fwd, iy));
    float ml = vector_magnitude(mv);
    a->in.move = ml > 1.0f ? vector_scale(mv, 1.0f / ml) : mv;
    a->in.sprint = k[SDL_SCANCODE_LSHIFT] || k[SDL_SCANCODE_RSHIFT];
    /* shoot_state: 0 up, 1 held since a menu closed (ignored until let
     * go), 2 charging. */
    int down = k[SDL_SCANCODE_K] != 0;
    if (down && a->shoot_state == 0) a->shoot_state = 2;
    a->in.shoot_held = down && a->shoot_state == 2;
    a->in.shoot_released = !down && a->shoot_state == 2;
    if (!down) a->shoot_state = 0;
}

/* ---------------------------------------------------------------- Loop */

static void advance(app *a, float dt, float *accum) {
    int human = a->screen == SCREEN_PLAY && a->m->cfg.human_team >= 0;
    int running = a->screen == SCREEN_PLAY || a->attract;
    if (a->rp.active) {
        /* The match waits while a replay shows. */
        *accum = 0.0f;
        a->in.pass = a->in.switch_player = a->in.shoot_released = a->in.slide = 0;
        if (running && !replay_step(&a->rp, dt)) end_replay(a);
        return;
    }
    if (running) {
        *accum += dt;
        while (*accum >= SIM_DT) {
            match_tick(a->m, human ? &a->in : NULL);
            replay_record(&a->rp, a->m);
            if (a->m->phase == PHASE_GOAL && a->prev_phase != PHASE_GOAL) {
                a->goal_frame = a->rp.total - 1;
                a->goal_side = a->m->ball.pos.x >= 0.0f ? 1 : -1;
            }
            a->prev_phase = a->m->phase;
            /* Edges are consumed by the first tick that sees them. */
            a->in.pass = a->in.switch_player = a->in.shoot_released = a->in.slide = 0;
            *accum -= SIM_DT;
        }
        if (a->goal_frame >= 0 && a->m->phase == PHASE_GOAL &&
            a->m->phase_time >= GOAL_REPLAY_DELAY) {
            if (replay_start_goal(&a->rp, a->goal_frame, a->goal_side)) {
                a->replay_cam = -1;
                a->rc.cam_init = 0;
            }
            a->goal_frame = -1;
            if (a->rp.active) return;
        }
    } else {
        *accum = 0.0f;
        a->in.pass = a->in.switch_player = a->in.shoot_released = a->in.slide = 0;
    }
    if (a->screen == SCREEN_PLAY) a->help_t += dt;

    if (a->m->phase != PHASE_FULLTIME) return;
    a->over_t += dt;
    if (a->attract && a->over_t > ATTRACT_NEXT) {
        start_attract(a);
    } else if (a->screen == SCREEN_PLAY && a->over_t > FULLTIME_MENU_DELAY) {
        ui_set_fulltime(a->m);
        a->screen = SCREEN_FULLTIME;
        fulltime_menu.sel = F_AGAIN;
    }
}

static void draw(app *a, float dt) {
    menu *mn = current_menu(a);
    a->rc.cam = (cam_mode)(a->rp.active && a->replay_cam >= 0 ? a->replay_cam : ui.camera);
    /* A replay draws a recorded copy of the match instead of the live one. */
    const match *view = a->rp.active ? replay_frame(&a->rp) : a->m;
    a->rc.replay = a->rp.active;
    if (a->rp.active && a->replay_cam < 0)
        render_replay_camera(&a->rc, a->camera, view, a->rp.goal_side, dt);
    else
        render_camera(&a->rc, a->camera, view, dt);
    render_build(&a->rc, a->s, view);
    rt_renderer_render(a->active, a->s, a->camera, &a->viewport, a->pixels, NULL);
    int flags = 0;
    if (a->screen == SCREEN_PLAY && a->help_t < HELP_SECONDS && !a->rp.active) flags |= HUD_HELP;
    if (mn) flags |= HUD_NO_BANNERS;
    if (a->rp.active) flags |= HUD_REPLAY | (a->screen == SCREEN_PLAY ? HUD_REPLAY_SKIP : 0);
    else if (a->screen == SCREEN_PLAY && !mn && replay_play_available(&a->rp) &&
             (a->m->phase == PHASE_OUT || a->m->phase == PHASE_RESTART))
        flags |= HUD_REPLAY_OFFER;
    render_hud(&a->rc, view, a->pixels, a->render_w, a->render_h, flags);
    if (mn) {
        ui_refresh(a->active == a->gpu_rnd, a->cpu_rnd && (a->gpu_rnd || a->gpu_avail),
                   a->render_h);
        menu_draw(mn, (hud_target){a->pixels, a->render_w, a->render_h}, a->ui_t);
    }
    display_pixels(a);
}

static int open_window(app *a) {
    a->window_w = INIT_WINDOW_W;
    a->window_h = INIT_WINDOW_H;
    SDL_GLContext gl_ctx = NULL;
    /* GL 4.3 for the compute backend; 4.1 core (macOS) or 3.3 is enough
     * for the CPU backend's blit. */
    static const int GL_VERSIONS[][2] = {{4, 3}, {4, 1}, {3, 3}};
    for (int v = 0; v < 3 && !gl_ctx; v++) {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, GL_VERSIONS[v][0]);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, GL_VERSIONS[v][1]);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        if (a->window) SDL_DestroyWindow(a->window);
        a->window = SDL_CreateWindow("Sphere Soccer", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                     a->window_w, a->window_h,
                                     SDL_WINDOW_OPENGL | (ui.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
        if (!a->window) break;
        gl_ctx = SDL_GL_CreateContext(a->window);
    }
    if (!a->window || !gl_ctx) {
        fprintf(stderr, "Window/GL context: %s\n", SDL_GetError());
        return 0;
    }
    a->gl_ctx = gl_ctx;
    SDL_GetWindowSize(a->window, &a->window_w, &a->window_h);
    SDL_GL_SetSwapInterval(1);
    gl_compat_init((gl_compat_loader_fn)SDL_GL_GetProcAddress);
    /* Which GPU the context (and so the OpenGL backend) really runs on. */
    const char *gpu = (const char *)glGetString(GL_RENDERER);
    snprintf(a->gpu, sizeof a->gpu, "%s", gpu ? gpu : "unknown GPU");
    fprintf(stderr, "GL: %s (%s)\n", a->gpu, (const char *)glGetString(GL_VERSION));
    return 1;
}

int run_app(const app_options *o) {
    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
        fprintf(stderr, "SDL init failed: %s\n", SDL_GetError());
        return 1;
    }
    ui = (ui_settings){
        .practice = o->mc.practice, .home = o->mc.home, .away = o->mc.away,
        .players = o->mc.team_size, .minutes = (int)lroundf(o->mc.minutes),
        .control = o->mc.human_team < 0 ? CONTROL_WATCH : o->mc.human_team,
        .camera = o->cam, .fullscreen = o->fullscreen,
    };
    ui_init();

    app a = {.render_scale = 2};
    if (!open_window(&a)) {
        if (a.window) SDL_DestroyWindow(a.window);
        SDL_Quit();
        return 1;
    }
    a.cpu_rnd = rt_renderer_available(RT_BACKEND_CPU) ? rt_renderer_create(RT_BACKEND_CPU) : NULL;
    a.gpu_avail = rt_renderer_available(RT_BACKEND_OPENGL);
    if (!a.cpu_rnd && !a.gpu_avail) {
        fprintf(stderr, "No renderers available\n");
        SDL_Quit();
        return 1;
    }
    a.active = a.cpu_rnd;   /* the GPU one, if wanted, once the window shows */

    a.m = match_create(&o->mc);
    if (!a.m || !render_init(&a.rc, a.m) || !replay_init(&a.rp, REPLAY_SECONDS)) {
        fprintf(stderr, "match setup failed\n");
        SDL_Quit();
        return 1;
    }
    a.rc.shadows = o->shadows;
    a.rc.night = o->night;
    a.rc.figures = o->figures;
    a.goal_frame = -1;
    a.s = scene_create();
    a.camera = scene_camera_create((vector){0, 10, -20}, (vector){0, -0.5f, 1});
    glGenTextures(1, &a.tex);
    glBindTexture(GL_TEXTURE_2D, a.tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &a.fbo);
    if (!a.s || !a.camera || !app_resize(&a)) {
        fprintf(stderr, "renderer setup failed\n");
        SDL_Quit();
        return 1;
    }

    if (o->no_menu) start_game(&a);
    else enter_title(&a);
    if ((o->prefer_gpu || !a.cpu_rnd) && ensure_gpu(&a)) a.active = a.gpu_rnd;
    if (!a.active) {
        fprintf(stderr, "No renderers available\n");
        SDL_Quit();
        return 1;
    }
    fprintf(stderr, "Renderer: %s\n", rt_renderer_name(a.active));

    float accum = 0.0f;
    Uint32 last = SDL_GetTicks(), fps_last = last;
    int fps_frames = 0;
    double render_ms = 0.0;
    char title[256];

    while (!a.quit) {
        Uint32 now = SDL_GetTicks();
        float dt = (float)(now - last) / 1000.0f;
        if (dt > 0.1f) dt = 0.1f;
        last = now;
        a.ui_t += dt;

        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { a.quit = 1; break; }
            /* Global keys, on every screen. */
            if (e.type == SDL_KEYDOWN && !e.key.repeat) {
                SDL_Keycode key = e.key.keysym.sym;
                if (key == SDLK_F11) { app_set_fullscreen(&a, !ui.fullscreen); continue; }
                if (key == SDLK_TAB) { app_toggle_backend(&a); continue; }
                if (key == SDLK_MINUS || key == SDLK_KP_MINUS) { app_step_res(&a, -1); continue; }
                if (key == SDLK_EQUALS || key == SDLK_KP_PLUS) { app_step_res(&a, +1); continue; }
            }
            menu *mn = current_menu(&a);
            if (mn) menu_input(&a, mn, &e);
            else if (e.type == SDL_KEYDOWN && !e.key.repeat) play_key(&a, e.key.keysym.sym);
        }

        if (a.screen == SCREEN_PLAY) read_held_keys(&a);
        advance(&a, dt, &accum);

        Uint64 t0 = SDL_GetPerformanceCounter();
        draw(&a, dt);
        render_ms += (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 /
                     (double)SDL_GetPerformanceFrequency();
        SDL_GL_SwapWindow(a.window);

        fps_frames++;
        if (now - fps_last >= 1000) {
            const match *m = a.m;
            snprintf(title, sizeof title, "Sphere Soccer  %s %d - %d %s | %s%s%s %d FPS (%.1f ms, %dx%d)",
                     country_get(m->team[0].country)->code, m->team[0].score,
                     m->team[1].score, country_get(m->team[1].country)->code,
                     rt_renderer_name(a.active), a.gpu_rnd && a.active == a.gpu_rnd ? " on " : "",
                     a.gpu_rnd && a.active == a.gpu_rnd ? a.gpu : "", fps_frames,
                     fps_frames ? render_ms / fps_frames : 0.0, a.render_w, a.render_h);
            SDL_SetWindowTitle(a.window, title);
            fps_frames = 0;
            render_ms = 0.0;
            fps_last = now;
        }
    }

    glDeleteFramebuffers(1, &a.fbo);
    glDeleteTextures(1, &a.tex);
    if (a.cpu_rnd) rt_renderer_destroy(a.cpu_rnd);
    if (a.gpu_rnd) rt_renderer_destroy(a.gpu_rnd);
    free(a.pixels);
    render_dispose(&a.rc);
    replay_free(&a.rp);
    match_destroy(a.m);
    scene_camera_destroy(a.camera);
    scene_destroy(a.s);
    SDL_GL_DeleteContext(a.gl_ctx);
    SDL_DestroyWindow(a.window);
    SDL_Quit();
    return 0;
}
