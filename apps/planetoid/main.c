/* Planetoid: a first-person game on little planets.
 *
 * Walk a little planet and jump to the next. "Up" is wherever your
 * planet's centre isn't; walking straight ahead takes you round a great
 * circle and home again. Hold the right mouse button to charge a launch
 * (the dotted arc shows where you'll come down: green on another planet,
 * amber back home), release to fly, or SPACE / Q to think again. Inside another planet's capture shell
 * (the faint ring around it) it takes you once it pulls harder than yours,
 * and the view turns to its up. SPACE in the air: one burst along the
 * view. Design notes: docs/ideas/planetoid/.
 *
 * Controls
 *   WASD move   mouse look (arrows fallback)   SPACE hop / air burst
 *   hold RMB or E: charge a launch, release to go; SPACE or Q cancels it
 *   SHIFT sprint
 *   ESC release mouse (again: quit)   click / M capture mouse   R restart
 *   V cycle render resolution (- / = step)   B bloom   F3 debug readout
 *   TAB CPU/OpenGL   F11 fullscreen
 *
 * Where things live:
 *   main.c      command line, then hands off to app or headless
 *   app.c       window, display, input, main loop
 *   world.c     planets, props, the player: walking, launches, handoffs,
 *               arc prediction and launch planning (tested)
 *   render.c    sky, scene building, post effects, HUD
 *   headless.c  --shot / --bench
 *   hud.c       HUD font + shapes (copy of Ricochet's) */

#include "app.h"
#include "headless.h"
#include "world.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void usage(const char *argv0) {
    printf("Usage: %s [options]\n", argv0);
    printf("  --cpu              Start on the CPU tracer (default: OpenGL when available)\n");
    printf("  --fullscreen       Start in desktop fullscreen (F11 toggles)\n");
    printf("  --seed N           World seed (prop layout)\n");
    printf("  --shot FILE.ppm    Headless: walk a scripted route, render one frame\n");
    printf("  --sim SECONDS      ... for this long first (default 4)\n");
    printf("  --script NAME      ... walk (default) or hop: launch to the next planet\n");
    printf("  --size WxH         ... at this size (default 640x400)\n");
    printf("  --bench N          Headless: time N CPU renders of the spawn view\n");
}

int main(int argc, char **argv) {
    app_config cfg = {RT_BACKEND_OPENGL, 0};
    const char *shot = NULL, *script = "walk";
    float sim = 4.0f;
    int width = 640, height = 400, bench = 0;
    unsigned seed = 1;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        int more = i + 1 < argc;
        if (!strcmp(a, "--cpu")) cfg.preferred = RT_BACKEND_CPU;
        else if (!strcmp(a, "--fullscreen")) cfg.fullscreen = 1;
        else if (!strcmp(a, "--seed") && more) seed = (unsigned)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(a, "--shot") && more) shot = argv[++i];
        else if (!strcmp(a, "--sim") && more) sim = strtof(argv[++i], NULL);
        else if (!strcmp(a, "--script") && more) script = argv[++i];
        else if (!strcmp(a, "--bench") && more) bench = atoi(argv[++i]);
        else if (!strcmp(a, "--size") && more) {
            if (sscanf(argv[++i], "%dx%d", &width, &height) != 2 || width < 8 || height < 8) {
                fprintf(stderr, "--size wants WxH, e.g. 640x400\n");
                return 2;
            }
        } else if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "Unknown option: %s\n", a);
            usage(argv[0]);
            return 2;
        }
    }

    static world w;
    world_init(&w, seed);
    if (shot) {
        if (strcmp(script, "walk") && strcmp(script, "hop")) {
            fprintf(stderr, "--script wants walk or hop\n");
            return 2;
        }
        return run_shot(&w, shot, script, sim, width, height);
    }
    if (bench > 0) return run_bench(&w, width, height, bench);
    return app_run(&w, &cfg);
}
