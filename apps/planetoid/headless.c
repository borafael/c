#include "headless.h"
#include "render.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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

/* The scripted walker: forward the whole time, curving gently, a jump
 * every 2 s, glancing up and down. (A running jump on the home planet
 * stays up ~1.8 s: the ground curves away under you and gravity weakens
 * with height, so it floats longer than a standing one.) */
static input walk_script(int frame) {
    float t = (float)frame / 60.0f;
    input in = {0};
    in.move_f = 1.0f;
    in.look_dx = 0.25f / 60.0f;
    in.look_dy = 0.15f * cosf(t * 0.8f) / 60.0f;
    in.jump = frame > 30 && frame % 120 == 0;
    return in;
}

/* The hop script: idle, then aim and charge the planned launch, then let
 * go and fly hands off. */
typedef struct { int planned, ok, hold; float yaw, pitch, charge; } hop_state;

static input hop_script(world *w, int frame, hop_state *h) {
    input in = {0};
    const int start = 30;
    if (frame < start) return in;
    if (!h->planned) {
        h->planned = 1;
        h->ok = world_plan_launch(w, 1, &h->yaw, &h->pitch, &h->charge);
        h->hold = (int)(h->charge * 60.0f + 0.5f);
        if (h->ok) fprintf(stderr, "plan: turn %.2f rad, pitch %.2f, charge %.1f s\n",
                           h->yaw, h->pitch, h->charge);
        else fprintf(stderr, "plan: no launch found\n");
        in.look_dx = h->yaw;
        in.look_dy = h->pitch - w->pl.pitch;
    }
    in.launch = h->ok && frame < start + h->hold;
    return in;
}

/* The shoot script: turn and fire for the first 5 s (slightly up), then
 * walk ahead, wandering, to pick things up. */
static input shoot_script(int frame, int *fire) {
    float t = (float)frame / 60.0f;
    input in = {0};
    *fire = t < 5.0f;
    if (t < 5.0f) {
        in.look_dx = 1.2f / 60.0f;
        in.look_dy = frame == 0 ? 0.15f : 0.0f;
    } else {
        in.move_f = 1.0f;
        in.look_dx = 0.6f * sinf(t * 0.7f) / 60.0f;
        in.look_dy = frame == 300 ? -0.35f : 0.0f;
    }
    return in;
}

int run_shot(game *gm, const char *path, const char *script, float sim_seconds,
             int width, int height) {
    world *w = &gm->w;
    gun *g = &gm->g;
    int hop = !strcmp(script, "hop"), shoot = !strcmp(script, "shoot");
    hop_state hs = {0};
    rt_renderer *rnd = rt_renderer_create(RT_BACKEND_CPU);
    if (!rnd) { fprintf(stderr, "CPU renderer unavailable\n"); return 1; }
    render_init();
    scene *s = scene_create();
    scene_camera *cam = scene_camera_create((vector){0, 0, 0}, (vector){0, 0, 1});
    fx_state fx = {postfx_bloom_create(width, height), 1, 1};

    const float dt = 1.0f / 60.0f;
    vector start = w->pl.p;
    float walked = 0.0f, worst = 0.0f;
    for (int f = 0; f < (int)(sim_seconds / dt); f++) {
        vector before = w->pl.p;
        int fire = 0;
        input in = hop ? hop_script(w, f, &hs) : shoot ? shoot_script(f, &fire) : walk_script(f);
        game_update(gm, &in, fire, dt);
        walked += vector_magnitude(vector_sub(w->pl.p, before));
        if (w->pl.grounded && fabsf(player_altitude(w)) > worst) worst = fabsf(player_altitude(w));
    }

    uint32_t *px = calloc((size_t)width * (size_t)height, sizeof *px);
    render_frame(gm, rnd, s, cam, px, width, height, &fx);
    int rc = write_ppm(path, px, width, height);

    vector up = player_up(w);
    float arc = acosf(fmaxf(-1.0f, fminf(1.0f, vector_dot(
                    vector_normalize(vector_sub(start, w->planets[w->pl.owner].c)), up))));
    fprintf(stderr, "sim %.1fs: walked %.1f m (%.0f deg round the planet), jumps %d, landings %d, "
                    "%s, worst ground error %.5f m\n",
            sim_seconds, walked, arc * 57.2958f, w->pl.jumps, w->pl.landings,
            w->pl.grounded ? "grounded" : "in the air", worst);
    fprintf(stderr, "on %s, launches %d, handoffs %d, bursts %d, lost %d; view vs up %.1f deg\n",
            w->planets[w->pl.owner].name, w->pl.launches, w->pl.handoffs, w->pl.bursts, w->pl.lost,
            acosf(fminf(1.0f, vector_dot(player_view_up(w), up))) * 57.2958f);
    int out = 0, resting = 0, held = 0;
    for (int k = 0; k < g->n_balls; k++) {
        vector p;
        int r;
        if (gun_ball(g, k, &p, &r, NULL)) { out++; resting += r; }
    }
    for (int i = 0; i < w->n_agents; i++) held += g->ammo[i];
    fprintf(stderr, "gun: %d shots, %d hits, %d in hands + %d out (%d resting) = %d of %d balls, "
                    "%d picked up, %d recycled, %d bounces\n",
            g->shots, g->hit_count, held, out, resting, held + out, g->n_balls, g->pickups, g->recycled,
            g->bounces);
    for (int i = 0; i < w->n_agents; i++) {
        const agent *a = &w->ag[i];
        fprintf(stderr, "  %-6s %s hp %3.0f  kills %d deaths %d  ammo %2d  on %-5s  launches %d%s\n",
                agent_name(i), a->alive ? "alive" : "dead ", a->hp, a->kills, a->deaths, g->ammo[i],
                w->planets[a->owner].name, a->launches, gm->is_bot[i] ? "  [bot]" : "");
    }
    fprintf(stderr, "-> %s\n", path);

    free(px);
    postfx_bloom_destroy(fx.bloom);
    scene_camera_destroy(cam);
    scene_destroy(s);
    rt_renderer_destroy(rnd);
    return rc == 0 ? 0 : 1;
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

int run_bench(game *gm, int width, int height, int frames, float fight_seconds) {
    /* Let everyone (you as a bot too) fight first, so the frame being
     * timed has balls out and agents about. */
    if (fight_seconds > 0.0f) {
        gm->is_bot[0] = 1;
        input none = {0};
        for (int f = 0; f < (int)(fight_seconds * 60.0f); f++) game_update(gm, &none, 0, 1.0f / 60.0f);
    }
    rt_renderer *rnd = rt_renderer_create(RT_BACKEND_CPU);
    if (!rnd) { fprintf(stderr, "CPU renderer unavailable\n"); return 1; }
    render_init();
    scene *s = scene_create();
    scene_camera *cam = scene_camera_create((vector){0, 0, 0}, (vector){0, 0, 1});
    fx_state fx = {postfx_bloom_create(width, height), 1, 0};
    uint32_t *px = calloc((size_t)width * (size_t)height, sizeof *px);
    render_frame(gm, rnd, s, cam, px, width, height, &fx);   /* warm-up */
    double t0 = now_ms();
    for (int f = 0; f < frames; f++) render_frame(gm, rnd, s, cam, px, width, height, &fx);
    double ms = (now_ms() - t0) / frames;
    int out = 0;
    for (int k = 0; k < gm->g.n_balls; k++) {
        vector p;
        int r;
        out += gun_ball(&gm->g, k, &p, &r, NULL);
    }
    fprintf(stderr, "%dx%d: %.2f ms/frame (%.1f FPS), %d spheres (%d balls out), %d cones, %d tori\n",
            width, height, ms, 1000.0 / ms, s->sphere_count, out, s->cone_count, s->torus_count);
    free(px);
    postfx_bloom_destroy(fx.bloom);
    scene_camera_destroy(cam);
    scene_destroy(s);
    rt_renderer_destroy(rnd);
    return 0;
}
