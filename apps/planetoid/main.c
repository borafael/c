/* Planetoid: a first-person game on little planets.
 *
 * Walk a little planet and jump to the next. "Up" is wherever your
 * planet's centre isn't; walking straight ahead takes you round a great
 * circle and home again. Hold the right mouse button to charge a launch
 * (the dotted arc shows where you'll come down: green on another planet,
 * amber back home), release to fly, or SPACE / Q to think again. Inside another planet's capture shell
 * (the faint ring around it) it takes you once it pulls harder than yours,
 * and the view turns to its up. SPACE in the air: one burst along the
 * view. The gun (LMB) fires slow spheres that feel every planet's pull:
 * they curve, roll, come back around; walk into them to take them back.
 * Enemies play by exactly the same rules (bot.c drives them through the
 * same input): they walk, hop, launch, shoot the same balls, pick them
 * up. A fast ball hurts whoever it hits, the one who fired it too; at 0
 * HP you drop what you carried and come back a few seconds later.
 * Design notes: docs/ideas/planetoid/.
 *
 * Controls
 *   WASD move   mouse look (arrows fallback)   hold LMB fire   SPACE hop / air burst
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
 *   gun.c       the sphere gun: balls in a libs/physics world with the
 *               planets as gravity sources, hits, pickup (tested)
 *   bot.c       the autopilot: aims through the real gravity, travels
 *   game.c      who's in play: deaths, kills, respawns, the kill feed
 *   render.c    sky, scene building, post effects, HUD
 *   headless.c  --shot / --bench
 *   hud.c       HUD font + shapes (copy of Ricochet's) */

#include "app.h"
#include "game.h"
#include "headless.h"
#include "world.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void usage(const char *argv0) {
    printf("Usage: %s [options]\n", argv0);
    printf("  --cpu              Start on the CPU tracer (default: OpenGL when available)\n");
    printf("  --fullscreen       Start in desktop fullscreen (F11 toggles)\n");
    printf("  --seed N           World seed (prop layout, bots)\n");
    printf("  --enemies N        Bots to fight (default %d, max %d)\n", N_ENEMIES, MAX_AGENTS - 1);
    printf("  --bot              You're a bot too (watch them play)\n");
    printf("  --skill S          How good the bots are, 0 (clumsy) .. 1 (sharp); default %.2f\n",
           BOT_SKILL_DEFAULT);
    printf("  --shot FILE.ppm    Headless: walk a scripted route, render one frame\n");
    printf("  --sim SECONDS      ... for this long first (default 4)\n");
    printf("  --script NAME      ... walk (default), hop (launch to the next planet),\n"
           "                     shoot (spray the magazine, then collect) or fight\n"
           "                     (you're a bot: everyone fights)\n");
    printf("  --size WxH         ... at this size (default 640x400)\n");
    printf("  --bench N          Headless: time N CPU renders of the spawn view\n"
           "                     (with --sim S: after an S-second all-bot fight)\n");
}

int main(int argc, char **argv) {
    app_config cfg = {RT_BACKEND_OPENGL, 0, 1, N_ENEMIES, 0};
    const char *shot = NULL, *script = "walk";
    float sim = 4.0f;
    int sim_given = 0;
    int width = 640, height = 400, bench = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        int more = i + 1 < argc;
        if (!strcmp(a, "--cpu")) cfg.preferred = RT_BACKEND_CPU;
        else if (!strcmp(a, "--fullscreen")) cfg.fullscreen = 1;
        else if (!strcmp(a, "--seed") && more) cfg.seed = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(a, "--enemies") && more) cfg.enemies = atoi(argv[++i]);
        else if (!strcmp(a, "--bot")) cfg.bot = 1;
        else if (!strcmp(a, "--skill") && more) bot_skill = strtof(argv[++i], NULL);
        else if (!strcmp(a, "--shot") && more) shot = argv[++i];
        else if (!strcmp(a, "--sim") && more) { sim = strtof(argv[++i], NULL); sim_given = 1; }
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

    if (shot && strcmp(script, "walk") && strcmp(script, "hop") && strcmp(script, "shoot") &&
        strcmp(script, "fight")) {
        fprintf(stderr, "--script wants walk, hop, shoot or fight\n");
        return 2;
    }
    if (shot && !strcmp(script, "fight")) cfg.bot = 1;
    static game gm;
    if (game_init(&gm, cfg.seed, cfg.enemies, cfg.bot) != 0) {
        fprintf(stderr, "Could not create the ball physics\n");
        return 1;
    }
    int rc = shot ? run_shot(&gm, shot, script, sim, width, height)
           : bench > 0 ? run_bench(&gm, width, height, bench, sim_given ? sim : 0.0f) : app_run(&gm, &cfg);
    game_free(&gm);
    return rc;
}
