/* Sphere soccer on the raytracer.
 *
 * Every player is a sphere wearing its country's flag; the ball is a
 * real-looking (much smaller) ball. Touch a slow ball to capture it and
 * it orbits you until you pass or shoot; any other sphere that touches
 * the orbiting ball takes it — rivals and team-mates alike. See match.h
 * for the rules and what makes the goalkeeper different.
 *
 * Controls (you play the home side; --demo watches AI vs AI)
 *   WASD / arrows move        SHIFT sprint
 *   J             pass (toward where you're steering; without the ball:
 *                 ask the team-mate on the ball to pass to you)
 *   SPACE         slide tackle (where you're steering): knocks the ball
 *                 off a carrier you or the ball touch, pokes a loose ball
 *   K             hold to charge a shot, release to shoot
 *                 (steer up / down while releasing to pick the corner)
 *   L / Q         switch to the player nearest the ball
 *   C camera (broadcast / tactical / follow)   P pause      R restart      TAB CPU / OpenGL
 *   M             toggle practice (no opponents, empty goals, endless)
 *   - / =         render resolution            F11 fullscreen   ESC quit
 *
 * Headless:
 *   --shot out.ppm   render one frame on the CPU after --sim seconds
 *   --sim SECONDS    AI vs AI without a window; prints the result
 *   --bench N        time N CPU renders of a mid-match frame
 *   SOCCER_TRACE=1   with --sim: print the ball's state every 5 s */

#include "renderer.h"
#include "viewport.h"
#include "scene.h"
#include "match.h"
#include "render.h"
#include "flags.h"

#include <SDL2/SDL.h>
#define GL_GLEXT_PROTOTYPES 1
#include "gl_compat.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#define INIT_WINDOW_W 1280
#define INIT_WINDOW_H 720
#define FOV (M_PI / 3.4f)
#define RENDER_SCALE_MIN 1
#define RENDER_SCALE_MAX 4
#define HELP_SECONDS 10.0f

typedef struct {
    match_config mc;
    const char  *shot;
    int          shot_w, shot_h;
    float        sim_seconds;
    int          bench;
    int          prefer_gpu;
    int          fullscreen;
    cam_mode     cam;
} options;

/* ----------------------------------------------------------- Headless */

static int write_ppm(const char *path, const uint32_t *px, int w, int h) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        uint8_t c[3] = {(uint8_t)(px[i] >> 16), (uint8_t)(px[i] >> 8), (uint8_t)px[i]};
        fwrite(c, 1, 3, f);
    }
    fclose(f);
    return 0;
}

static void print_result(const match *m) {
    const country *a = country_get(m->team[0].country), *b = country_get(m->team[1].country);
    printf("%s %d - %d %s  (%.0f s played)  passes %d  shots %d  saves %d  steals %d (%d friendly)  slides %d (%d won it)  captures %d\n",
           a->code, m->team[0].score, m->team[1].score, b->code, m->clock,
           m->stats.passes, m->stats.shots, m->stats.saves, m->stats.steals, m->stats.friendly_steals,
           m->stats.slides, m->stats.tackles, m->stats.captures);
}

static int run_headless(const options *o) {
    match_config mc = o->mc;
    mc.human_team = -1;
    match *m = match_create(&mc);
    if (!m) { fprintf(stderr, "match_create failed\n"); return 1; }
    int ticks = (int)(o->sim_seconds * SIM_HZ);
    int last_goals = 0;
    for (int i = 0; i < ticks; i++) {
        match_tick(m, NULL);
        int goals = m->team[0].score + m->team[1].score;
        if (goals != last_goals && !o->shot && !o->bench) {
            printf("  %5.1f s  GOAL %s\n", m->clock,
                   country_get(m->team[m->last_scorer_team].country)->code);
            last_goals = goals;
        }
        if (getenv("SOCCER_TRACE") && i % (SIM_HZ * 5) == 0) {
            const ball_t *b = &m->ball;
            printf("  t=%5.1f ball (%6.1f %5.2f %6.1f) v=%5.1f state=%d carrier=%d held=%.1f\n",
                   m->clock, b->pos.x, b->pos.y, b->pos.z, vector_magnitude(b->vel),
                   b->state, b->carrier, b->held_time);
        }
        if (m->phase == PHASE_FULLTIME) break;
    }
    print_result(m);

    int rc = 0;
    if (o->shot || o->bench) {
        rt_renderer *rnd = rt_renderer_create(RT_BACKEND_CPU);
        render_ctx rc_ctx;
        scene *s = scene_create();
        scene_camera *cam = scene_camera_create((vector){0, 10, -20}, (vector){0, -0.5f, 1});
        uint32_t *px = calloc((size_t)o->shot_w * o->shot_h, sizeof *px);
        if (!rnd || !s || !cam || !px || !render_init(&rc_ctx, m)) {
            fprintf(stderr, "renderer setup failed\n");
            match_destroy(m);
            return 1;
        }
        rc_ctx.cam = o->cam;
        render_camera(&rc_ctx, cam, m, 0.0f);
        rt_viewport vp = {o->shot_w, o->shot_h, FOV};
        int frames = o->bench > 0 ? o->bench : 1;
        double total_ms = 0.0, build_ms = 0.0;
        for (int f = 0; f < frames; f++) {
            Uint64 t0 = SDL_GetPerformanceCounter();
            render_build(&rc_ctx, s, m);
            Uint64 t1 = SDL_GetPerformanceCounter();
            rt_renderer_render(rnd, s, cam, &vp, px, NULL);
            Uint64 t2 = SDL_GetPerformanceCounter();
            double f_ = (double)SDL_GetPerformanceFrequency();
            build_ms += (double)(t1 - t0) * 1000.0 / f_;
            total_ms += (double)(t2 - t1) * 1000.0 / f_;
        }
        render_hud(&rc_ctx, m, px, o->shot_w, o->shot_h, 0);
        if (o->bench)
            printf("%dx%d: build %.2f ms, render %.2f ms / frame (%d frames, %d spheres, %d cylinders, %d boxes)\n",
                   o->shot_w, o->shot_h, build_ms / frames, total_ms / frames, frames,
                   s->sphere_count, s->cylinder_count, s->box_count);
        if (o->shot) {
            if (write_ppm(o->shot, px, o->shot_w, o->shot_h) != 0) {
                fprintf(stderr, "cannot write %s\n", o->shot);
                rc = 1;
            } else {
                fprintf(stderr, "-> %s\n", o->shot);
            }
        }
        free(px);
        render_dispose(&rc_ctx);
        scene_camera_destroy(cam);
        scene_destroy(s);
        rt_renderer_destroy(rnd);
    }
    match_destroy(m);
    return rc;
}

/* --------------------------------------------------------------- App */

static void display_pixels(GLuint tex, GLuint fbo, const uint32_t *pixels,
                           int render_w, int render_h, int window_w, int window_h) {
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, render_w, render_h,
                    GL_BGRA, GL_UNSIGNED_BYTE, pixels);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, render_w, render_h, 0, window_h, window_w, 0,
                      GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
}

static int run_app(const options *o) {
    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
        fprintf(stderr, "SDL init failed: %s\n", SDL_GetError());
        return 1;
    }
    int window_w = INIT_WINDOW_W, window_h = INIT_WINDOW_H;
    int fullscreen = o->fullscreen;
    SDL_Window *window = NULL;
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
        if (window) SDL_DestroyWindow(window);
        window = SDL_CreateWindow("Sphere Soccer", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                  window_w, window_h,
                                  SDL_WINDOW_OPENGL | (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
        if (!window) break;
        gl_ctx = SDL_GL_CreateContext(window);
    }
    if (!window || !gl_ctx) {
        fprintf(stderr, "Window/GL context: %s\n", SDL_GetError());
        if (window) SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    SDL_GetWindowSize(window, &window_w, &window_h);
    SDL_GL_SetSwapInterval(1);
    gl_compat_init((gl_compat_loader_fn)SDL_GL_GetProcAddress);

    rt_renderer *cpu_rnd = rt_renderer_available(RT_BACKEND_CPU) ? rt_renderer_create(RT_BACKEND_CPU) : NULL;
    rt_renderer *gpu_rnd = rt_renderer_available(RT_BACKEND_OPENGL) ? rt_renderer_create(RT_BACKEND_OPENGL) : NULL;
    if (!cpu_rnd && !gpu_rnd) {
        fprintf(stderr, "No renderers available\n");
        SDL_GL_DeleteContext(gl_ctx);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    rt_renderer *active = (o->prefer_gpu && gpu_rnd) ? gpu_rnd : (cpu_rnd ? cpu_rnd : gpu_rnd);
    fprintf(stderr, "Renderer: %s\n", rt_renderer_name(active));

    match *m = match_create(&o->mc);
    render_ctx rc;
    if (!m || !render_init(&rc, m)) {
        fprintf(stderr, "match setup failed\n");
        return 1;
    }
    rc.cam = o->cam;
    scene *s = scene_create();
    scene_camera *camera = scene_camera_create((vector){0, 10, -20}, (vector){0, -0.5f, 1});
    render_camera(&rc, camera, m, 0.0f);

    int render_scale = 2;
    int render_w = window_w / render_scale, render_h = window_h / render_scale;
    uint32_t *pixels = calloc((size_t)render_w * render_h, sizeof(uint32_t));
    rt_viewport viewport = {render_w, render_h, FOV};
    GLuint display_tex, display_fbo;
    glGenTextures(1, &display_tex);
    glBindTexture(GL_TEXTURE_2D, display_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, render_w, render_h, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &display_fbo);

    int running = 1, paused = 0;
    float accum = 0.0f, wall_time = 0.0f;
    match_input in = {0};
    int shoot_was_down = 0;
    Uint32 last = SDL_GetTicks(), fps_last = last;
    int fps_frames = 0;
    double render_ms = 0.0;
    char title[256];

    while (running) {
        Uint32 now = SDL_GetTicks();
        float dt = (float)(now - last) / 1000.0f;
        if (dt > 0.1f) dt = 0.1f;
        last = now;
        wall_time += dt;
        int need_resize = 0;

        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = 0;
            if (e.type != SDL_KEYDOWN || e.key.repeat) continue;
            switch (e.key.keysym.sym) {
            case SDLK_ESCAPE: running = 0; break;
            case SDLK_j: in.pass = 1; break;
            case SDLK_SPACE: in.slide = 1; break;
            case SDLK_l: case SDLK_q: in.switch_player = 1; break;
            case SDLK_p: paused = !paused; break;
            case SDLK_r: match_restart(m); rc.cam_init = 0; break;
            case SDLK_c: rc.cam = (cam_mode)((rc.cam + 1) % CAM_COUNT); break;
            case SDLK_m: {
                /* Practice <-> match: a fresh match with the other setting. */
                match_config c = m->cfg;
                c.practice = !c.practice;
                c.human_team = o->mc.human_team;
                c.minutes = c.practice ? 0.0f : (o->mc.practice ? 4.0f : o->mc.minutes);
                if (!c.practice && c.team_size < TEAM_MIN) c.team_size = TEAM_MIN;
                match *nm = match_create(&c);
                if (nm) {
                    match_destroy(m);
                    m = nm;
                    render_sync(&rc, m);
                    rc.cam_init = 0;
                    wall_time = 0.0f;           /* flash the title / help again */
                }
                break;
            }
            case SDLK_h: wall_time = wall_time < HELP_SECONDS ? HELP_SECONDS : 0.0f; break;
            case SDLK_TAB:
                if (active == cpu_rnd && gpu_rnd) active = gpu_rnd;
                else if (cpu_rnd) active = cpu_rnd;
                fprintf(stderr, "Renderer: %s\n", rt_renderer_name(active));
                break;
            case SDLK_F11:
                fullscreen = !fullscreen;
                SDL_SetWindowFullscreen(window, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                SDL_GetWindowSize(window, &window_w, &window_h);
                need_resize = 1;
                break;
            case SDLK_MINUS: case SDLK_KP_MINUS:
                if (render_scale < RENDER_SCALE_MAX) { render_scale++; need_resize = 1; }
                break;
            case SDLK_EQUALS: case SDLK_KP_PLUS:
                if (render_scale > RENDER_SCALE_MIN) { render_scale--; need_resize = 1; }
                break;
            default: break;
            }
        }
        if (need_resize) {
            render_w = window_w / render_scale;
            render_h = window_h / render_scale;
            free(pixels);
            pixels = calloc((size_t)render_w * render_h, sizeof(uint32_t));
            viewport = (rt_viewport){render_w, render_h, FOV};
            glBindTexture(GL_TEXTURE_2D, display_tex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, render_w, render_h, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
        }

        /* Held keys, mapped through the camera so "up" is always away
         * from the viewer. */
        const Uint8 *k = SDL_GetKeyboardState(NULL);
        float ix = (float)((k[SDL_SCANCODE_D] || k[SDL_SCANCODE_RIGHT]) - (k[SDL_SCANCODE_A] || k[SDL_SCANCODE_LEFT]));
        float iy = (float)((k[SDL_SCANCODE_W] || k[SDL_SCANCODE_UP]) - (k[SDL_SCANCODE_S] || k[SDL_SCANCODE_DOWN]));
        vector fwd = {camera->forward.x, 0, camera->forward.z};
        vector right = {camera->right.x, 0, camera->right.z};
        fwd = vector_normalize(fwd);
        right = vector_normalize(right);
        vector mv = vector_add(vector_scale(right, ix), vector_scale(fwd, iy));
        float ml = vector_magnitude(mv);
        in.move = ml > 1.0f ? vector_scale(mv, 1.0f / ml) : mv;
        in.sprint = k[SDL_SCANCODE_LSHIFT] || k[SDL_SCANCODE_RSHIFT];
        int shoot_down = k[SDL_SCANCODE_K] != 0;
        in.shoot_held = shoot_down;
        in.shoot_released = shoot_was_down && !shoot_down;
        shoot_was_down = shoot_down;

        if (!paused) {
            accum += dt;
            while (accum >= SIM_DT) {
                match_tick(m, o->mc.human_team >= 0 ? &in : NULL);
                /* Edges are consumed by the first tick that sees them. */
                in.pass = in.switch_player = in.shoot_released = in.slide = 0;
                accum -= SIM_DT;
            }
        } else {
            in.pass = in.switch_player = in.shoot_released = in.slide = 0;
        }

        render_camera(&rc, camera, m, dt);
        render_build(&rc, s, m);
        Uint64 t0 = SDL_GetPerformanceCounter();
        rt_renderer_render(active, s, camera, &viewport, pixels, NULL);
        render_ms += (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 /
                     (double)SDL_GetPerformanceFrequency();
        render_hud(&rc, m, pixels, render_w, render_h, wall_time < HELP_SECONDS);
        display_pixels(display_tex, display_fbo, pixels, render_w, render_h, window_w, window_h);
        SDL_GL_SwapWindow(window);

        fps_frames++;
        if (now - fps_last >= 1000) {
            snprintf(title, sizeof title, "Sphere Soccer  %s %d - %d %s%s | %s %d FPS (%.1f ms, %dx%d)",
                     country_get(m->team[0].country)->code, m->team[0].score,
                     m->team[1].score, country_get(m->team[1].country)->code,
                     paused ? "  PAUSED" : "", rt_renderer_name(active), fps_frames,
                     fps_frames ? render_ms / fps_frames : 0.0, render_w, render_h);
            SDL_SetWindowTitle(window, title);
            fps_frames = 0;
            render_ms = 0.0;
            fps_last = now;
        }
    }

    glDeleteFramebuffers(1, &display_fbo);
    glDeleteTextures(1, &display_tex);
    if (cpu_rnd) rt_renderer_destroy(cpu_rnd);
    if (gpu_rnd) rt_renderer_destroy(gpu_rnd);
    free(pixels);
    render_dispose(&rc);
    match_destroy(m);
    scene_camera_destroy(camera);
    scene_destroy(s);
    SDL_GL_DeleteContext(gl_ctx);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}

/* -------------------------------------------------------------- Main */

static void usage(const char *argv0) {
    printf("Usage: %s [options]\n", argv0);
    printf("  --home CODE        Home country (default BRA); --list-teams shows all\n");
    printf("  --away CODE        Away country (default ARG)\n");
    printf("  --players N        Players per side incl. keeper, %d..%d (default %d);\n",
           TEAM_MIN, TEAM_MAX, TEAM_DEFAULT);
    printf("                     the court grows with N (11 = full-size pitch)\n");
    printf("  --minutes M        Match length in minutes (default 4, 0 = endless)\n");
    printf("  --practice         No opponents: just your side (--players 1..%d) and\n", TEAM_MAX);
    printf("                     two empty goals; endless unless --minutes. M toggles\n");
    printf("  --away-human       Control the away side instead\n");
    printf("  --demo             AI vs AI\n");
    printf("  --camera broadcast|tactical|follow\n");
    printf("  -G, --gpu          Start on the OpenGL backend (falls back to CPU)\n");
    printf("  --fullscreen\n");
    printf("  --seed N           Random seed (default: time)\n");
    printf("  --sim SECONDS      Headless AI vs AI; prints goals and stats\n");
    printf("  --shot out.ppm     Headless: render one frame (after --sim seconds, default 6)\n");
    printf("  --res WxH          Resolution for --shot / --bench (default 1280x720)\n");
    printf("  --bench N          Headless: time N CPU renders of a mid-match frame\n");
}

static int team_arg(const char *code) {
    int i = country_find(code);
    if (i < 0) fprintf(stderr, "Unknown country '%s' (try --list-teams)\n", code);
    return i;
}

int main(int argc, char **argv) {
    options o = {
        .mc = {.team_size = TEAM_DEFAULT, .home = country_find("BRA"), .away = country_find("ARG"),
               .human_team = 0, .minutes = 4.0f, .seed = (uint32_t)time(NULL)},
        .shot_w = INIT_WINDOW_W, .shot_h = INIT_WINDOW_H,
        .sim_seconds = -1.0f, .cam = CAM_BROADCAST,
    };
    int minutes_set = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        int more = i + 1 < argc;
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) { usage(argv[0]); return 0; }
        else if (!strcmp(a, "--list-teams")) {
            for (int c = 0; c < country_count(); c++)
                printf("%s  %s\n", country_get(c)->code, country_get(c)->name);
            return 0;
        }
        else if (!strcmp(a, "--home") && more) { if ((o.mc.home = team_arg(argv[++i])) < 0) return 1; }
        else if (!strcmp(a, "--away") && more) { if ((o.mc.away = team_arg(argv[++i])) < 0) return 1; }
        else if (!strcmp(a, "--players") && more) {
            o.mc.team_size = atoi(argv[++i]);
        }
        else if (!strcmp(a, "--minutes") && more) { o.mc.minutes = (float)atof(argv[++i]); minutes_set = 1; }
        else if (!strcmp(a, "--practice")) o.mc.practice = 1;
        else if (!strcmp(a, "--away-human")) o.mc.human_team = 1;
        else if (!strcmp(a, "--demo")) o.mc.human_team = -1;
        else if (!strcmp(a, "--camera") && more) {
            const char *c = argv[++i];
            o.cam = !strcmp(c, "tactical") ? CAM_TACTICAL : !strcmp(c, "follow") ? CAM_FOLLOW : CAM_BROADCAST;
        }
        else if (!strcmp(a, "-G") || !strcmp(a, "--gpu")) o.prefer_gpu = 1;
        else if (!strcmp(a, "--fullscreen")) o.fullscreen = 1;
        else if (!strcmp(a, "--seed") && more) o.mc.seed = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(a, "--sim") && more) o.sim_seconds = (float)atof(argv[++i]);
        else if (!strcmp(a, "--shot") && more) o.shot = argv[++i];
        else if (!strcmp(a, "--bench") && more) o.bench = atoi(argv[++i]);
        else if (!strcmp(a, "--res") && more) {
            if (sscanf(argv[++i], "%dx%d", &o.shot_w, &o.shot_h) != 2 || o.shot_w <= 0 || o.shot_h <= 0) {
                fprintf(stderr, "--res expects WxH\n");
                return 1;
            }
        }
        else { fprintf(stderr, "Unknown option '%s'\n", a); usage(argv[0]); return 1; }
    }
    int lo = o.mc.practice ? 1 : TEAM_MIN;
    if (o.mc.team_size < lo || o.mc.team_size > TEAM_MAX) {
        fprintf(stderr, "--players must be %d..%d%s\n", lo, TEAM_MAX, o.mc.practice ? " in practice" : "");
        return 1;
    }
    if (o.mc.practice && !minutes_set) o.mc.minutes = 0.0f;
    if (o.mc.home == o.mc.away) {
        fprintf(stderr, "Pick two different countries\n");
        return 1;
    }
    if (o.shot || o.bench || o.sim_seconds >= 0.0f) {
        if (o.sim_seconds < 0.0f) o.sim_seconds = 6.0f;
        return run_headless(&o);
    }
    return run_app(&o);
}
