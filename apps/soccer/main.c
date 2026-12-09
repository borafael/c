/* Sphere soccer on the raytracer: command line and headless runs. The
 * window, screens and menus are in app.c.
 *
 * Every player is a sphere wearing its country's flag; the ball is a
 * real-looking (much smaller) ball. Touch a slow ball to capture it and
 * you dribble it, at your feet in the direction you run, until you pass
 * or shoot; any other sphere that touches it takes it — rivals and
 * team-mates alike. Throw-ins, corners and goal kicks when it goes out;
 * offside gives an indirect free kick.
 * See match.h for the rules and what makes the goalkeeper different.
 *
 * The game opens on a title menu (over an AI-vs-AI match of the chosen
 * teams): mode, teams, players, minutes and which side you control.
 * The command line presets those; --no-menu skips straight to the match.
 *
 * Controls
 *   WASD / arrows move
 *   SHIFT         sprint; when your team doesn't have the ball, sprint
 *                 after it on its own (the AI chaser's line: cuts off a
 *                 carrier, meets a loose ball where it will be)
 *   J             pass (toward where you're steering; without the ball:
 *                 ask the team-mate on the ball to pass to you)
 *   SPACE         slide tackle (where you're steering): knocks the ball
 *                 off a carrier you or the ball touch, pokes a loose ball
 *   K             hold to charge a shot, release to shoot
 *                 (steer up / down while releasing to pick the corner)
 *   L / Q         switch to the player nearest the ball
 *   ESC / P       pause menu (resume, restart, options, main menu)
 *   C camera (broadcast / tactical / follow)   R restart   H help
 *   M             toggle practice (no opponents, empty goals, endless)
 *   B             instant replay of the last seconds (goals are replayed
 *                 by themselves, slowing near the goal; C cycles the
 *                 replay's camera, SPACE / J / K skip)
 *   TAB CPU / OpenGL   - / = render resolution   F11 fullscreen
 *   Menus: arrows / WASD or the mouse, ENTER selects, ESC back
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
#include "app.h"
#include "roster.h"

#include <SDL2/SDL.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#define INIT_WINDOW_W 1280
#define INIT_WINDOW_H 720
#define FOV (M_PI / 3.4f)

typedef struct {
    app_options  app;
    const char  *shot;
    int          shot_w, shot_h;
    float        sim_seconds;
    int          bench;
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
    printf("%s %d - %d %s  (%.0f s played)  passes %d  shots %d  saves %d  steals %d (%d friendly)  slides %d (%d won it)  captures %d  throw-ins %d  corners %d  goal kicks %d  offsides %d  fouls %d (%d penalties)  dives %d\n",
           a->code, m->team[0].score, m->team[1].score, b->code, m->clock,
           m->stats.passes, m->stats.shots, m->stats.saves, m->stats.steals, m->stats.friendly_steals,
           m->stats.slides, m->stats.tackles, m->stats.captures,
           m->stats.throw_ins, m->stats.corners, m->stats.goal_kicks, m->stats.offsides, m->stats.fouls, m->stats.penalties, m->stats.dives);
}

static int run_headless(const options *o) {
    match_config mc = o->app.mc;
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
        rc_ctx.cam = o->app.cam;
        rc_ctx.shadows = o->app.shadows;
        rc_ctx.night = o->app.night;
        rc_ctx.figures = o->app.figures;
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
    printf("  --demo             AI vs AI (YOU PLAY: NOBODY)\n");
    printf("  --no-menu          Skip the title menu: straight into the match\n");
    printf("  --camera broadcast|tactical|follow\n");
    printf("  -G, --gpu          Start on the OpenGL backend (falls back to CPU)\n");
    printf("  --fullscreen\n");
    printf("  --seed N           Random seed (default: time)\n");
    printf("  --sim SECONDS      Headless AI vs AI; prints goals and stats\n");
    printf("  --shot out.ppm     Headless: render one frame (after --sim seconds, default 6)\n");
    printf("  --shadows          Shadows (shadow rays; G toggles)\n");
    printf("  --night            Night match: four corner floodlights, no sun (N toggles)\n");
    printf("  --figures          Players as sphere skeletons (F toggles)\n");
    printf("  --res WxH          Resolution for --shot / --bench (default 1280x720)\n");
    printf("  --bench N          Headless: time N CPU renders of a mid-match frame\n");
    printf("  --rosters DIR      Read squads from DIR/<CODE>.txt (also searched: rosters/\n");
    printf("                     next to the program and in the current directory)\n");
    printf("  --dump-roster CODE Print a country's squad in the roster file format\n");
}

static int team_arg(const char *code) {
    int i = country_find(code);
    if (i < 0) fprintf(stderr, "Unknown country '%s' (try --list-teams)\n", code);
    return i;
}

int main(int argc, char **argv) {
    options o = {
        .app.mc = {.team_size = TEAM_DEFAULT, .home = country_find("BRA"), .away = country_find("ARG"),
               .human_team = 0, .minutes = 4.0f, .seed = (uint32_t)time(NULL)},
        .shot_w = INIT_WINDOW_W, .shot_h = INIT_WINDOW_H,
        .sim_seconds = -1.0f, .app.cam = CAM_BROADCAST,
    };
    int minutes_set = 0;
    /* --rosters first, so it wins over the default places. */
    for (int i = 1; i + 1 < argc; i++)
        if (!strcmp(argv[i], "--rosters")) roster_add_dir(argv[i + 1]);
    char *base = SDL_GetBasePath();
    if (base) {
        char dir[1024];
        snprintf(dir, sizeof dir, "%srosters", base);
        roster_add_dir(dir);
        SDL_free(base);
    }
    roster_add_dir("rosters");
    roster_add_dir("apps/soccer/rosters");
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        int more = i + 1 < argc;
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) { usage(argv[0]); return 0; }
        else if (!strcmp(a, "--list-teams")) {
            for (int c = 0; c < country_count(); c++)
                printf("%s  %s\n", country_get(c)->code, country_get(c)->name);
            return 0;
        }
        else if (!strcmp(a, "--rosters") && more) i++;
        else if (!strcmp(a, "--dump-roster") && more) {
            int c = team_arg(argv[++i]);
            if (c < 0) return 1;
            roster_write(stdout, c);
            return 0;
        }
        else if (!strcmp(a, "--home") && more) { if ((o.app.mc.home = team_arg(argv[++i])) < 0) return 1; }
        else if (!strcmp(a, "--away") && more) { if ((o.app.mc.away = team_arg(argv[++i])) < 0) return 1; }
        else if (!strcmp(a, "--players") && more) {
            o.app.mc.team_size = atoi(argv[++i]);
        }
        else if (!strcmp(a, "--minutes") && more) { o.app.mc.minutes = (float)atof(argv[++i]); minutes_set = 1; }
        else if (!strcmp(a, "--practice")) o.app.mc.practice = 1;
        else if (!strcmp(a, "--away-human")) o.app.mc.human_team = 1;
        else if (!strcmp(a, "--demo")) o.app.mc.human_team = -1;
        else if (!strcmp(a, "--no-menu")) o.app.no_menu = 1;
        else if (!strcmp(a, "--camera") && more) {
            const char *c = argv[++i];
            o.app.cam = !strcmp(c, "tactical") ? CAM_TACTICAL : !strcmp(c, "follow") ? CAM_FOLLOW : CAM_BROADCAST;
        }
        else if (!strcmp(a, "-G") || !strcmp(a, "--gpu")) o.app.prefer_gpu = 1;
        else if (!strcmp(a, "--fullscreen")) o.app.fullscreen = 1;
        else if (!strcmp(a, "--shadows")) o.app.shadows = 1;
        else if (!strcmp(a, "--night")) o.app.night = 1;
        else if (!strcmp(a, "--figures")) o.app.figures = 1;
        else if (!strcmp(a, "--seed") && more) o.app.mc.seed = (uint32_t)strtoul(argv[++i], NULL, 10);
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
    int lo = o.app.mc.practice ? 1 : TEAM_MIN;
    if (o.app.mc.team_size < lo || o.app.mc.team_size > TEAM_MAX) {
        fprintf(stderr, "--players must be %d..%d%s\n", lo, TEAM_MAX, o.app.mc.practice ? " in practice" : "");
        return 1;
    }
    if (o.app.mc.practice && !minutes_set) o.app.mc.minutes = 0.0f;
    if (o.app.mc.home == o.app.mc.away) {
        fprintf(stderr, "Pick two different countries\n");
        return 1;
    }
    if (o.shot || o.bench || o.sim_seconds >= 0.0f) {
        if (o.sim_seconds < 0.0f) o.sim_seconds = 6.0f;
        return run_headless(&o);
    }
    return run_app(&o.app);
}
