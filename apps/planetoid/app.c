/* The interactive game: window, GL display, resolution ladder, input and
 * the main loop. Everything that decides what happens is in world.c. */

#include "app.h"
#include "render.h"

#include <SDL2/SDL.h>

#define GL_GLEXT_PROTOTYPES 1
#include "gl_compat.h"
#include "sdl_display.h"

#include <stdio.h>
#include <stdlib.h>

#define MOUSE_SENS 0.0025f   /* radians per mouse pixel */
#define LOOK_SPEED 2.2f      /* arrow-key look, radians per second */

/* Render-resolution ladder, by height; the width follows the window's
 * aspect. 0 = native. V cycles, - / = step. */
static const int RES_HEIGHTS[] = {150, 200, 240, 300, 400, 600, 0};
#define RES_N           ((int)(sizeof RES_HEIGHTS / sizeof RES_HEIGHTS[0]))
#define RES_DEFAULT_IDX 2

typedef struct {
    SDL_Window *window;
    int window_w, window_h, fullscreen;
    rt_renderer *cpu, *gpu, *active;
    int res_idx, render_w, render_h;
    uint32_t *pixels;
    GLuint tex, fbo;
    fx_state fx;
    int mouse_captured;
    int fire_block;   /* the click that grabbed the mouse doesn't shoot */
    int quit;
} app;

static int res_usable(int idx, int window_h) {
    return RES_HEIGHTS[idx] == 0 || RES_HEIGHTS[idx] < window_h;
}

static int res_step(int idx, int dir, int wrap, int window_h) {
    for (int k = 0; k < RES_N; k++) {
        int n = idx + dir;
        if (n < 0 || n >= RES_N) {
            if (!wrap) return idx;
            n = (n + RES_N) % RES_N;
        }
        idx = n;
        if (res_usable(idx, window_h)) return idx;
    }
    return idx;
}

static void app_resize(app *a) {
    if (!res_usable(a->res_idx, a->window_h)) a->res_idx = res_step(a->res_idx, -1, 0, a->window_h);
    int rh = RES_HEIGHTS[a->res_idx];
    if (rh == 0 || rh > a->window_h) rh = a->window_h;
    int rw = (int)((float)rh * (float)a->window_w / (float)a->window_h + 0.5f);
    a->render_w = rw < 1 ? 1 : rw;
    a->render_h = rh < 1 ? 1 : rh;
    free(a->pixels);
    a->pixels = calloc((size_t)a->render_w * (size_t)a->render_h, sizeof(uint32_t));
    glBindTexture(GL_TEXTURE_2D, a->tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, a->render_w, a->render_h, 0,
                 GL_BGRA, GL_UNSIGNED_BYTE, NULL);
    if (a->fx.bloom) postfx_bloom_destroy(a->fx.bloom);
    a->fx.bloom = postfx_bloom_create(a->render_w, a->render_h);
    fprintf(stderr, "Render resolution: %dx%d\n", a->render_w, a->render_h);
}

static void app_step_res(app *a, int dir, int wrap) {
    a->res_idx = res_step(a->res_idx, dir, wrap, a->window_h);
    app_resize(a);
}

static void app_set_fullscreen(app *a, int on) {
    a->fullscreen = on;
    SDL_SetWindowFullscreen(a->window, on ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    SDL_GetWindowSize(a->window, &a->window_w, &a->window_h);
    app_resize(a);
}

static void app_capture_mouse(app *a, int on) {
    if (on && !a->mouse_captured) a->fire_block = 1;
    a->mouse_captured = on;
    SDL_SetRelativeMouseMode(on ? SDL_TRUE : SDL_FALSE);
}

static void app_toggle_backend(app *a) {
    if (a->active == a->cpu && a->gpu) a->active = a->gpu;
    else if (a->active == a->gpu && a->cpu) a->active = a->cpu;
    else { sdl_display_note_single_backend(rt_renderer_name(a->active)); return; }
    fprintf(stderr, "Active: %s\n", rt_renderer_name(a->active));
}

static void display_pixels(const app *a) {
    glBindTexture(GL_TEXTURE_2D, a->tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, a->render_w, a->render_h, GL_BGRA,
                    GL_UNSIGNED_BYTE, a->pixels);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, a->fbo);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, a->tex, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    /* The window is in points; the drawable may be bigger (Retina). */
    int dw, dh;
    SDL_GL_GetDrawableSize(a->window, &dw, &dh);
    glBlitFramebuffer(0, 0, a->render_w, a->render_h, 0, dh, dw, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
}

static void on_event(app *a, game *gm, const app_config *cfg, const SDL_Event *e, input *in) {
    switch (e->type) {
    case SDL_QUIT: a->quit = 1; break;
    case SDL_WINDOWEVENT:
        if (e->window.event == SDL_WINDOWEVENT_FOCUS_LOST) app_capture_mouse(a, 0);
        if (e->window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
            SDL_GetWindowSize(a->window, &a->window_w, &a->window_h);
            app_resize(a);
        }
        break;
    case SDL_MOUSEMOTION:
        if (a->mouse_captured) {
            in->look_dx += (float)e->motion.xrel * MOUSE_SENS;
            in->look_dy -= (float)e->motion.yrel * MOUSE_SENS;
        }
        break;
    case SDL_MOUSEBUTTONDOWN:
        if (!a->mouse_captured) app_capture_mouse(a, 1);
        break;
    case SDL_KEYDOWN:
        if (e->key.repeat) break;
        switch (e->key.keysym.sym) {
        case SDLK_SPACE: in->jump = 1; break;   /* also cancels a charging launch */
        case SDLK_q: in->cancel = 1; break;
        case SDLK_ESCAPE:
            if (a->mouse_captured) app_capture_mouse(a, 0);   /* again quits */
            else a->quit = 1;
            break;
        case SDLK_r:   /* start over */
            game_free(gm);
            if (game_init(gm, cfg->seed, cfg->enemies, cfg->bot) != 0) a->quit = 1;
            break;
        case SDLK_b: a->fx.bloom_on = !a->fx.bloom_on; break;
        case SDLK_F3: a->fx.debug = !a->fx.debug; break;
        case SDLK_m: app_capture_mouse(a, !a->mouse_captured); break;
        case SDLK_TAB: app_toggle_backend(a); break;
        case SDLK_F11: app_set_fullscreen(a, !a->fullscreen); break;
        case SDLK_v: app_step_res(a, +1, 1); break;
        case SDLK_MINUS: case SDLK_KP_MINUS: app_step_res(a, -1, 0); break;
        case SDLK_EQUALS: case SDLK_KP_PLUS: app_step_res(a, +1, 0); break;
        default: break;
        }
        break;
    default: break;
    }
}

/* Held keys / buttons for this frame. Returns whether the trigger is held. */
static int held_controls(app *a, input *in, float dt) {
    int mouse_captured = a->mouse_captured;
    const Uint8 *k = SDL_GetKeyboardState(NULL);
    in->move_f = (float)(k[SDL_SCANCODE_W] - k[SDL_SCANCODE_S]);
    in->move_s = (float)(k[SDL_SCANCODE_D] - k[SDL_SCANCODE_A]);
    in->sprint = k[SDL_SCANCODE_LSHIFT] || k[SDL_SCANCODE_RSHIFT];
    /* Launch: hold right mouse button or E to charge, release to fly. */
    int rmb = (SDL_GetMouseState(NULL, NULL) & SDL_BUTTON_RMASK) != 0;
    in->launch = (mouse_captured && rmb) || k[SDL_SCANCODE_E];
    int lmb = (SDL_GetMouseState(NULL, NULL) & SDL_BUTTON_LMASK) != 0;
    if (a->fire_block && !lmb) a->fire_block = 0;
    in->look_dx += (float)(k[SDL_SCANCODE_RIGHT] - k[SDL_SCANCODE_LEFT]) * LOOK_SPEED * dt;
    in->look_dy += (float)(k[SDL_SCANCODE_UP] - k[SDL_SCANCODE_DOWN]) * LOOK_SPEED * dt;
    return mouse_captured && lmb && !a->fire_block;
}

int app_run(game *gm, const app_config *cfg) {
    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
        fprintf(stderr, "SDL init failed: %s\n", SDL_GetError());
        return 1;
    }
    static app a;
    a.window_w = INIT_WINDOW_W;
    a.window_h = INIT_WINDOW_H;
    a.fullscreen = cfg->fullscreen;

    sdl_display_request_context();
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    a.window = SDL_CreateWindow("Planetoid", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                a.window_w, a.window_h,
                                SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI |
                                    (a.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
    SDL_GLContext gl_ctx = a.window ? SDL_GL_CreateContext(a.window) : NULL;
    if (!a.window || !gl_ctx) {
        fprintf(stderr, "Window/GL context: %s\n", SDL_GetError());
        if (a.window) SDL_DestroyWindow(a.window);
        SDL_Quit();
        return 1;
    }
    SDL_GL_SetSwapInterval(1);
    gl_compat_init((gl_compat_loader_fn)SDL_GL_GetProcAddress);
    SDL_GetWindowSize(a.window, &a.window_w, &a.window_h);

    a.cpu = rt_renderer_available(RT_BACKEND_CPU) ? rt_renderer_create(RT_BACKEND_CPU) : NULL;
    a.gpu = rt_renderer_available(RT_BACKEND_OPENGL) ? rt_renderer_create(RT_BACKEND_OPENGL) : NULL;
    if (!a.cpu && !a.gpu) {
        fprintf(stderr, "No renderers available\n");
        SDL_GL_DeleteContext(gl_ctx);
        SDL_DestroyWindow(a.window);
        SDL_Quit();
        return 1;
    }
    a.active = (cfg->preferred == RT_BACKEND_OPENGL && a.gpu) ? a.gpu : (a.cpu ? a.cpu : a.gpu);
    fprintf(stderr, "Active: %s\n", rt_renderer_name(a.active));

    render_init();
    scene *s = scene_create();
    scene_camera *cam = scene_camera_create((vector){0, 0, 0}, (vector){0, 0, 1});

    a.res_idx = RES_DEFAULT_IDX;
    a.fx.bloom_on = 1;
    glGenTextures(1, &a.tex);
    glBindTexture(GL_TEXTURE_2D, a.tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &a.fbo);
    app_resize(&a);
    app_capture_mouse(&a, 1);

    Uint32 last = SDL_GetTicks(), fps_last = last, render_ms = 0;
    int fps_frames = 0;
    while (!a.quit) {
        Uint32 now = SDL_GetTicks();
        float dt = (float)(now - last) / 1000.0f;
        if (dt > 0.05f) dt = 0.05f;
        last = now;

        input in = {0};
        SDL_Event e;
        while (SDL_PollEvent(&e)) on_event(&a, gm, cfg, &e, &in);
        if (a.quit) break;
        int fire = held_controls(&a, &in, dt);
        game_update(gm, &in, fire, dt);

        Uint32 r0 = SDL_GetTicks();
        render_frame(gm, a.active, s, cam, a.pixels, a.render_w, a.render_h, &a.fx);
        render_ms += SDL_GetTicks() - r0;
        display_pixels(&a);
        SDL_GL_SwapWindow(a.window);

        fps_frames++;
        if (now - fps_last >= 1000) {
            char title[160];
            const world *w = &gm->w;
            snprintf(title, sizeof title, "Planetoid  %s  kills %d deaths %d | %s %d FPS (%.1f ms, %dx%d)",
                     w->planets[w->pl.owner].name, w->pl.kills, w->pl.deaths, rt_renderer_name(a.active), fps_frames,
                     fps_frames ? (float)render_ms / (float)fps_frames : 0.0f,
                     a.render_w, a.render_h);
            SDL_SetWindowTitle(a.window, title);
            fps_frames = 0;
            render_ms = 0;
            fps_last = now;
        }
    }

    glDeleteFramebuffers(1, &a.fbo);
    glDeleteTextures(1, &a.tex);
    if (a.cpu) rt_renderer_destroy(a.cpu);
    if (a.gpu) rt_renderer_destroy(a.gpu);
    postfx_bloom_destroy(a.fx.bloom);
    free(a.pixels);
    scene_camera_destroy(cam);
    scene_destroy(s);
    SDL_GL_DeleteContext(gl_ctx);
    SDL_DestroyWindow(a.window);
    SDL_Quit();
    return 0;
}
