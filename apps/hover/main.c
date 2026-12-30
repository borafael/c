/* hover: hovercraft racing in a world with real gravity.
 *
 * Ground everywhere, a road on it. The ship floats on four ray-cast
 * springs into the same primitives the raytracer draws, so crests,
 * ramps and bridge edges throw you into the air and you fall for real;
 * leaving the road only costs time (rough ground is slow).
 *
 * Levels:   --level field (default) | islands (road over the sea, a jump)
 * Window:   ./hover [--bot] [--shadows] [--cpu]
 * Headless: ./hover --sim SECONDS          bot laps, prints a summary
 *           ./hover --shot out.ppm [--at SECONDS] [--size WxH] [--overview]
 *           ./hover --bench FRAMES         CPU render timing (320x240, or --size)
 *
 * Keys: W/S or UP/DOWN thrust / brake-reverse, A/D or LEFT/RIGHT steer,
 * R respawn, O next level, B bot, K/L grip -/+, N/M gravity -/+, G shadows, P postfx,
 * I interlace, 1..6 resolution, Z zoom, TAB backend, H help, F11, ESC. */

#include "game.h"
#include "render.h"
#include "renderer.h"
#include "viewport.h"
#include "postfx.h"

#include <SDL2/SDL.h>
#define GL_GLEXT_PROTOTYPES 1
#include "gl_compat.h"
#include "sdl_display.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#define setenv(k, v, ow) _putenv_s((k), (v))
#endif

#define FOV (M_PI / 3.0f)

typedef struct { int w, h; } preset;
static const preset PRESETS[] = {
    {160, 120}, {240, 180}, {320, 240}, {480, 360}, {640, 480}, {960, 720},
};
#define PRESET_COUNT ((int)(sizeof(PRESETS) / sizeof(PRESETS[0])))

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static int write_ppm(const char *path, const uint32_t *px, int w, int h) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        uint8_t rgb[3] = {(uint8_t)(px[i] >> 16), (uint8_t)(px[i] >> 8), (uint8_t)px[i]};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    return 0;
}

/* ------------------------------ headless ------------------------------ */

static int run_sim(course *c, float seconds) {
    game g;
    game_init(&g, c);
    const float dt = 1.0f / 60.0f;
    float top = 0;
    int frames = (int)(seconds * 60.0f);
    for (int f = 0; f < frames; f++) {
        game_update(&g, game_bot_input(&g), dt);
        float v = vector_magnitude(g.ship.vel);
        if (v > top) top = v;
    }
    printf("course     %s, %.0f m, %d solids\n", course_level_name(c->level), c->length,
           c->solid_count);
    printf("laps       %d in %.0f s\n", g.lap - 1, seconds);
    printf("best_lap   %.2f s\n", g.best_lap);
    printf("top_speed  %.0f km/h\n", top * 3.6f);
    printf("max_air    %.2f s\n", g.max_air);
    printf("walls      %d\n", g.walls);
    printf("respawns   %d\n", g.respawns);
    if (c->water) printf("splashes   %d\n", g.splashes);
    return 0;
}

static void overview_camera(render_state *r, const course *c) {
    float span = fmaxf(c->map_max.x - c->map_min.x, c->map_max.z - c->map_min.z);
    float k = span / 280.0f;
    scene_camera_place(r->cam, (vector){0, 210 * k, -190 * k},
                       vector_normalize((vector){0, -1.0f, 0.9f}));
}

static int run_shot(course *c, const char *path, float at, int w, int h, int shadows,
                    int overview) {
    game g;
    game_init(&g, c);
    render_state r;
    if (!render_init(&r, c)) return 1;
    render_set_shadows(&r, shadows);
    const float dt = 1.0f / 60.0f;
    hover_input in = {0, 0};
    int frames = (int)(at * 60.0f);
    for (int f = 0; f < frames; f++) {
        in = game_bot_input(&g);
        game_update(&g, in, dt);
        render_update(&r, &g, in, dt);
    }
    render_update(&r, &g, in, frames ? dt : 0);
    if (overview) overview_camera(&r, c);

    rt_renderer *rnd = rt_renderer_create(RT_BACKEND_CPU);
    uint32_t *px = calloc((size_t)w * h, sizeof(uint32_t));
    rt_viewport vp = { w, h, FOV };
    rt_scene_prepare(r.s);
    rt_renderer_render(rnd, r.s, r.cam, &vp, px, NULL);
    if (!overview) render_hud(&r, &g, px, w, h, 0, NULL);
    int rc = write_ppm(path, px, w, h);
    fprintf(stderr, "wrote %s (%dx%d) t=%.1fs lap %d speed %.0f km/h\n", path, w, h, at,
            g.lap, vector_magnitude(g.ship.vel) * 3.6f);
    free(px);
    rt_renderer_destroy(rnd);
    render_free(&r);
    return rc ? 1 : 0;
}

static int run_bench(course *c, int frames, int shadows, int w, int h) {
    game g;
    game_init(&g, c);
    render_state r;
    if (!render_init(&r, c)) return 1;
    render_set_shadows(&r, shadows);
    rt_renderer *rnd = rt_renderer_create(RT_BACKEND_CPU);
    uint32_t *px = calloc((size_t)w * h, sizeof(uint32_t));
    rt_viewport vp = { w, h, FOV };
    double total = 0, worst = 0;
    for (int f = 0; f < frames; f++) {
        /* Spread frames round the lap: 10 sim frames between renders. */
        hover_input in = {0, 0};
        for (int k = 0; k < 10; k++) {
            in = game_bot_input(&g);
            game_update(&g, in, 1.0f / 60.0f);
            render_update(&r, &g, in, 1.0f / 60.0f);
        }
        double t0 = now_s();
        rt_renderer_render(rnd, r.s, r.cam, &vp, px, NULL);
        double dtf = now_s() - t0;
        total += dtf;
        if (dtf > worst) worst = dtf;
    }
    printf("%dx%d %s shadows: avg %.1f ms (%.0f fps), worst %.1f ms over %d frames\n",
           w, h, shadows ? "with" : "without", total / frames * 1000.0, frames / total,
           worst * 1000.0, frames);
    free(px);
    rt_renderer_destroy(rnd);
    render_free(&r);
    return 0;
}

/* ------------------------------- window ------------------------------- */

static void display_pixels(GLuint tex, GLuint fbo, const uint32_t *px, int rw, int rh,
                           int ww, int wh) {
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, rw, rh, GL_BGRA, GL_UNSIGNED_BYTE, px);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, rw, rh, 0, wh, ww, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
}

static int run_window(course *c, int bot, int shadows, int force_cpu) {
    setenv("RT_CPU_INTERLACE", "0", 1);
    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
        fprintf(stderr, "SDL init failed: %s\n", SDL_GetError());
        return 1;
    }
    sdl_display_request_context();
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    int ww = 960, wh = 720, fullscreen = 0;
    SDL_Window *win = SDL_CreateWindow("Hover", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       ww, wh, SDL_WINDOW_OPENGL | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!win) { fprintf(stderr, "window: %s\n", SDL_GetError()); SDL_Quit(); return 1; }
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!ctx) { fprintf(stderr, "GL: %s\n", SDL_GetError()); SDL_DestroyWindow(win); SDL_Quit(); return 1; }
    SDL_GL_SetSwapInterval(0);
    gl_compat_init((gl_compat_loader_fn)SDL_GL_GetProcAddress);
    SDL_GL_GetDrawableSize(win, &ww, &wh);

    rt_renderer *cpu = rt_renderer_create(RT_BACKEND_CPU);
    rt_renderer *gpu = (!force_cpu && rt_renderer_available(RT_BACKEND_OPENGL))
                     ? rt_renderer_create(RT_BACKEND_OPENGL) : NULL;
    rt_renderer *active = gpu ? gpu : cpu;

    game g;
    game_init(&g, c);
    render_state r;
    if (!render_init(&r, c)) return 1;
    render_set_shadows(&r, shadows);

    int pi = 2, rw = PRESETS[pi].w, rh = PRESETS[pi].h;
    uint32_t *px = calloc((size_t)rw * rh, sizeof(uint32_t));
    rt_viewport vp = { rw, rh, FOV };
    postfx_chromatic chrom_cfg = { .enabled = 1, .shift_pixels = 1 };
    postfx_vignette  vig_cfg   = { .enabled = 1, .intensity = 0.45f, .softness = 0.45f };
    postfx_grain     grain_cfg = { .enabled = 1, .strength = 0.10f, .seed = 0 };
    postfx_chromatic_ctx *chrom = postfx_chromatic_create(rw, rh);

    GLuint tex, fbo;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, rw, rh, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &fbo);

    int running = 1, interlace = 1, postfx = 1, help = 1;
    float help_time = 6.0f, tune_time = 0;
    char tune[40] = "";
    static const float ZOOMS[] = {1.0f, 1.4f, 0.75f};
    int zoom = 0;
    double last = now_s(), fps_t = last;
    int fps_n = 0;
    double rt_acc = 0;

    while (running) {
        double t = now_s();
        float dt = (float)(t - last);
        if (dt > 0.1f) dt = 0.1f;
        last = t;

        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = 0;
            if (e.type != SDL_KEYDOWN) continue;
            SDL_Keycode k = e.key.keysym.sym;
            if (k == SDLK_ESCAPE) running = 0;
            else if (k == SDLK_r) game_respawn(&g);
            else if (k == SDLK_o) {
                /* Next level: rebuild the course, the race and the scene. */
                course_level next = (course_level)((c->level + 1) % COURSE_LEVELS);
                render_free(&r);
                course_free(c);
                if (!course_build(c, next) || !render_init(&r, c)) {
                    fprintf(stderr, "level: out of memory\n");
                    running = 0;
                    break;
                }
                render_set_shadows(&r, shadows);
                game_init(&g, c);
                snprintf(g.message, sizeof(g.message), "%s", course_level_name(next));
                for (char *ch = g.message; *ch; ch++) if (*ch >= 'a' && *ch <= 'z') *ch -= 32;
                g.message_time = 2.0f;
            }
            else if (k == SDLK_b) bot = !bot;
            else if (k == SDLK_h) { help = !help; help_time = 0; }
            else if (k == SDLK_g) { shadows = !r.shadows; render_set_shadows(&r, shadows); }
            else if (k == SDLK_p) postfx = !postfx;
            else if (k == SDLK_z) { zoom = (zoom + 1) % 3; r.cam_zoom = ZOOMS[zoom]; }
            else if (k == SDLK_i) {
                interlace = !interlace;
                rt_renderer_set_interlace(cpu, interlace ? 0 : -1);
                memset(px, 0, sizeof(uint32_t) * (size_t)rw * rh);
            } else if (k == SDLK_k || k == SDLK_l) {
                float d = k == SDLK_l ? 0.5f : -0.5f;
                g.p.grip = fmaxf(0.5f, g.p.grip + d);
                g.p.rough_grip = fmaxf(0.5f, g.p.rough_grip + d * 0.7f);
                snprintf(tune, sizeof(tune), "GRIP %.1f", g.p.grip);
                tune_time = 2.0f;
            } else if (k == SDLK_n || k == SDLK_m) {
                g.p.gravity = fmaxf(3.0f, g.p.gravity + (k == SDLK_m ? 1.0f : -1.0f));
                snprintf(tune, sizeof(tune), "GRAVITY %.0f", g.p.gravity);
                tune_time = 2.0f;
            } else if (k == SDLK_TAB) {
                if (gpu) active = active == cpu ? gpu : cpu;
                else sdl_display_note_single_backend(rt_renderer_name(active));
            } else if (k == SDLK_F11) {
                fullscreen = !fullscreen;
                SDL_SetWindowFullscreen(win, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                SDL_GL_GetDrawableSize(win, &ww, &wh);
            } else if (k >= SDLK_1 && k <= SDLK_6 && k - SDLK_1 != pi) {
                pi = k - SDLK_1;
                rw = PRESETS[pi].w; rh = PRESETS[pi].h;
                free(px);
                px = calloc((size_t)rw * rh, sizeof(uint32_t));
                vp = (rt_viewport){ rw, rh, FOV };
                postfx_chromatic_destroy(chrom);
                chrom = postfx_chromatic_create(rw, rh);
                glBindTexture(GL_TEXTURE_2D, tex);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, rw, rh, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
            }
        }

        hover_input in = {0, 0};
        if (bot) {
            in = game_bot_input(&g);
        } else {
            const Uint8 *ks = SDL_GetKeyboardState(NULL);
            if (ks[SDL_SCANCODE_W] || ks[SDL_SCANCODE_UP]) in.throttle += 1.0f;
            if (ks[SDL_SCANCODE_S] || ks[SDL_SCANCODE_DOWN]) in.throttle -= 1.0f;
            if (ks[SDL_SCANCODE_D] || ks[SDL_SCANCODE_RIGHT]) in.steer += 1.0f;
            if (ks[SDL_SCANCODE_A] || ks[SDL_SCANCODE_LEFT]) in.steer -= 1.0f;
        }
        game_update(&g, in, dt);
        render_update(&r, &g, in, dt);

        double r0 = now_s();
        rt_renderer_render(active, r.s, r.cam, &vp, px, NULL);
        rt_acc += now_s() - r0;
        if (interlace && active == cpu)
            for (int y = 1; y < rh; y += 2) memset(&px[y * rw], 0, sizeof(uint32_t) * (size_t)rw);
        if (postfx) {
            postfx_chromatic_apply(chrom, px, rw, rh, &chrom_cfg);
            postfx_vignette_apply(px, rw, rh, &vig_cfg);
            grain_cfg.seed = (uint32_t)(t * 1000.0);
            postfx_grain_apply(px, rw, rh, &grain_cfg);
        }
        if (help_time > 0) { help_time -= dt; if (help_time <= 0) help = 0; }
        if (tune_time > 0) { tune_time -= dt; if (tune_time <= 0) tune[0] = 0; }
        render_hud(&r, &g, px, rw, rh, help, bot ? "BOT DRIVING - B TO TAKE OVER" : tune);

        display_pixels(tex, fbo, px, rw, rh, ww, wh);
        SDL_GL_SwapWindow(win);

        fps_n++;
        if (t - fps_t >= 1.0) {
            char title[160];
            snprintf(title, sizeof(title), "Hover - %s %dx%d %d FPS (rt %.1f ms)%s",
                     rt_renderer_name(active), rw, rh, fps_n, rt_acc / fps_n * 1000.0,
                     r.shadows ? " shadows" : "");
            SDL_SetWindowTitle(win, title);
            fps_n = 0; rt_acc = 0; fps_t = t;
        }
    }

    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &tex);
    postfx_chromatic_destroy(chrom);
    free(px);
    render_free(&r);
    rt_renderer_destroy(cpu);
    if (gpu) rt_renderer_destroy(gpu);
    SDL_GL_DeleteContext(ctx);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}

int main(int argc, char **argv) {
    const char *shot = NULL;
    float sim = 0, at = 4.0f;
    int level = COURSE_FIELD;
    int sized = 0, bench = 0, bot = 0, shadows = 1, cpu_only = 0, overview = 0, w = 640, h = 480;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        int more = i + 1 < argc;
        if (!strcmp(a, "--shot") && more) shot = argv[++i];
        else if (!strcmp(a, "--at") && more) at = (float)atof(argv[++i]);
        else if (!strcmp(a, "--sim") && more) sim = (float)atof(argv[++i]);
        else if (!strcmp(a, "--bench") && more) bench = atoi(argv[++i]);
        else if (!strcmp(a, "--size") && more) sized = sscanf(argv[++i], "%dx%d", &w, &h) == 2;
        else if (!strcmp(a, "--bot")) bot = 1;
        else if (!strcmp(a, "--shadows")) shadows = 1;
        else if (!strcmp(a, "--no-shadows")) shadows = 0;
        else if (!strcmp(a, "--cpu")) cpu_only = 1;
        else if (!strcmp(a, "--overview")) overview = 1;
        else if (!strcmp(a, "--level") && more) {
            level = course_level_parse(argv[++i]);
            if (level < 0) { fprintf(stderr, "unknown level %s (field, islands)\n", argv[i]); return 2; }
        }
        else {
            fprintf(stderr,
                    "usage: %s [--level field|islands] [--bot] [--no-shadows] [--cpu]\n"
                    "       %s --sim SECONDS | --bench FRAMES [--no-shadows]\n"
                    "       %s --shot out.ppm [--at SECONDS] [--size WxH] [--overview]\n",
                    argv[0], argv[0], argv[0]);
            return 2;
        }
    }

    static course c;
    if (!course_build(&c, (course_level)level)) { fprintf(stderr, "course: out of memory\n"); return 1; }
    int rc;
    if (sim > 0) rc = run_sim(&c, sim);
    else if (bench > 0) rc = run_bench(&c, bench, shadows, sized ? w : 320, sized ? h : 240);
    else if (shot) rc = run_shot(&c, shot, at, w, h, shadows, overview);
    else rc = run_window(&c, bot, shadows, cpu_only);
    course_free(&c);
    return rc;
}
