/*
 * rtbench: how fast this machine raytraces, on its CPU, on its GPU and on
 * both splitting each frame (the multi backend). Headless apart from a
 * hidden window that holds the OpenGL context.
 *
 *   rtbench                              # 720p, 1080p, 1440p
 *   rtbench --sizes 1920x1080 --frames 300
 *   rtbench --spec cpu,opengl,remote:auto # add a config of your own
 *   rtbench --spec cpu:16,opengl         # split with fewer CPU threads
 *   rtbench --save out/                  # also write each config's image
 *
 * For each size and config it renders --warmup frames (shader compile,
 * uploads, the split settling) and then times --frames frames of the
 * animated scene tools/rtsplit uses, printing the median and 95th
 * percentile frame time and, for split configs, each device's share of
 * the rows and its average time for them. It also checks the GPU and split images against the CPU one:
 * CPU and GPU floating point differ slightly, so a small fraction of
 * pixels may differ; a large one means something is wrong.
 *
 * On a laptop with two GPUs the context may land on the integrated one;
 * the GL line at the top says which. On Linux with NVIDIA in hybrid mode:
 *
 *   __NV_PRIME_RENDER_OFFLOAD=1 __GLX_VENDOR_LIBRARY_NAME=nvidia rtbench
 */
#include <SDL2/SDL.h>
#include <SDL2/SDL_opengl.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "gl_compat.h"
#include "renderer.h"
#include "sysinfo.h"
#include "viewport.h"

#include "../../libs/raytrace/tools/bench_scene.h"

enum { MAX_CONFIGS = 8, MAX_SIZES = 8 };

typedef struct {
    char name[64];
    rt_renderer *r;
    int split;          /* a multi renderer: report shares */
    int run;            /* not filtered out by --only */
} config;

typedef struct { int w, h; } size2;

static double now_ms(void) {
    return (double)SDL_GetPerformanceCounter() * 1000.0 /
           (double)SDL_GetPerformanceFrequency();
}

static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* Percentage of pixels where some channel differs by more than 8/255. */
static double differ_pct(const uint32_t *a, const uint32_t *b, size_t n) {
    size_t bad = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t p = a[i], q = b[i];
        for (int sh = 0; sh < 24; sh += 8) {
            int d = (int)((p >> sh) & 0xFF) - (int)((q >> sh) & 0xFF);
            if (d > 8 || d < -8) { bad++; break; }
        }
    }
    return 100.0 * (double)bad / (double)n;
}

static void write_ppm(const char *dir, const char *name, const uint32_t *px, int w, int h) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "rtbench: can't write %s\n", path); return; }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
        uint8_t rgb[3] = {(uint8_t)(px[i] >> 16), (uint8_t)(px[i] >> 8), (uint8_t)px[i]};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    printf("  wrote %s\n", path);
}

static int parse_sizes(const char *arg, size2 *out) {
    int n = 0;
    const char *p = arg;
    while (*p && n < MAX_SIZES) {
        int w, h, len = 0;
        if (sscanf(p, "%dx%d%n", &w, &h, &len) != 2 || w <= 0 || h <= 0) return -1;
        out[n++] = (size2){w, h};
        p += len;
        if (*p == ',') p++;
        else if (*p) return -1;
    }
    return n;
}

static void usage(void) {
    fprintf(stderr,
        "usage: rtbench [--sizes WxH[,WxH...]] [--frames N] [--warmup N]\n"
        "               [--gbuffer] [--spec SPEC]... [--only NAME] [--save DIR]\n"
        "Times CPU, OpenGL and CPU+OpenGL split-frame rendering. Each --spec\n"
        "adds a multi-renderer config, e.g. cpu,opengl,remote:auto. --only runs\n"
        "just the configs with those names (CPU, OpenGL, \"CPU + OpenGL\" or a spec;\n"
        "repeatable). Splits try leaving devices out after 2 s: give them a long\n"
        "--warmup to see where they settle.\n");
}

static void print_machine(void) {
    sysinfo si;
    sysinfo_query(&si);
    char ram[32];
    printf("machine  %s, %s %s (%s)\n", si.hostname, si.os_name, si.os_version, si.arch);
    printf("CPU      %s, %d cores / %d threads, %s RAM\n", si.cpu_model,
           si.cpu_physical, si.cpu_logical, sysinfo_format_bytes(si.ram_total, ram, sizeof ram));
    for (int i = 0; i < si.ngpus; i++) {
        char vram[32] = "";
        if (si.gpus[i].vram_bytes) sysinfo_format_bytes(si.gpus[i].vram_bytes, vram, sizeof vram);
        printf("GPU %d    %s %s (%s%s%s)\n", i, si.gpus[i].vendor, si.gpus[i].model,
               sysinfo_gpu_kind_name(si.gpus[i].kind), vram[0] ? ", " : "", vram);
    }
    printf("power    %s", sysinfo_power_name(si.power));
    if (si.battery_percent >= 0) printf(", battery %d%%", si.battery_percent);
    printf("\n");
    if (si.power == SYSINFO_POWER_BATTERY)
        printf("         on battery: plug in, laptops throttle CPU and GPU on battery\n");
}

int main(int argc, char **argv) {
    size2 sizes[MAX_SIZES] = {{1280, 720}, {1920, 1080}, {2560, 1440}};
    int nsizes = 3, frames = 120, warmup = 30, want_gbuf = 0;
    const char *specs[MAX_CONFIGS];
    int nspecs = 0;
    const char *save = NULL, *only[MAX_CONFIGS];
    int nonly = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--sizes") && v) {
            if ((nsizes = parse_sizes(v, sizes)) <= 0) { usage(); return 2; }
            i++;
        }
        else if (!strcmp(a, "--frames") && v) { frames = atoi(v); i++; }
        else if (!strcmp(a, "--warmup") && v) { warmup = atoi(v); i++; }
        else if (!strcmp(a, "--gbuffer")) want_gbuf = 1;
        else if (!strcmp(a, "--spec") && v && nspecs < MAX_CONFIGS - 3) { specs[nspecs++] = v; i++; }
        else if (!strcmp(a, "--save") && v) { save = v; i++; }
        else if (!strcmp(a, "--only") && v && nonly < MAX_CONFIGS) { only[nonly++] = v; i++; }
        else { usage(); return 2; }
    }
    if (frames < 1) frames = 1;
    if (warmup < 0) warmup = 0;

    print_machine();

    /* A hidden window only to own a GL 4.3 core context. Without a
     * display (ssh, a container) SDL's offscreen driver gets one from EGL. */
    SDL_Window *win = NULL;
    SDL_GLContext ctx = NULL;
    char why[256] = "";
    for (int attempt = 0; attempt < 2 && !ctx; attempt++) {
        if (attempt == 1) {
            if (getenv("SDL_VIDEODRIVER")) break;
            SDL_SetHint(SDL_HINT_VIDEODRIVER, "offscreen");
        }
        if (SDL_Init(SDL_INIT_VIDEO) != 0) continue;
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        win = SDL_CreateWindow("rtbench", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                               64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        if (win) ctx = SDL_GL_CreateContext(win);
        if (!ctx) {
            if (!why[0]) snprintf(why, sizeof why, "%s", SDL_GetError());
            if (win) SDL_DestroyWindow(win);
            win = NULL;
            SDL_Quit();
        }
    }
    if (ctx) {
        gl_compat_init((gl_compat_loader_fn)SDL_GL_GetProcAddress);
        printf("GL       %s, %s\n", (const char *)glGetString(GL_RENDERER),
               (const char *)glGetString(GL_VERSION));
        const char *ren = (const char *)glGetString(GL_RENDERER);
        if (ren && (strstr(ren, "llvmpipe") || strstr(ren, "softpipe")))
            printf("         that's software GL on the CPU, not a GPU\n");
        else if (ren && !strstr(ren, "NVIDIA") && !strstr(ren, "GeForce") && !strstr(ren, "RTX"))
            printf("         not the NVIDIA GPU? in hybrid mode try:\n"
                   "         __NV_PRIME_RENDER_OFFLOAD=1 __GLX_VENDOR_LIBRARY_NAME=nvidia rtbench\n");
    } else {
        printf("GL       no OpenGL 4.3 context (%s): CPU only\n", why[0] ? why : SDL_GetError());
#if defined(__APPLE__)
        printf("         macOS stops at OpenGL 4.1, without compute shaders\n");
#else
        if (!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY"))
            printf("         no display: run it from a desktop session, or over ssh try DISPLAY=:0\n");
#endif
    }

    /* The configs, created on this thread: the GL one is bound to it. */
    config cfg[MAX_CONFIGS];
    int ncfg = 0;
    rt_renderer *cpu = rt_renderer_create(RT_BACKEND_CPU);
    rt_renderer *gl = ctx && rt_renderer_available(RT_BACKEND_OPENGL)
                    ? rt_renderer_create(RT_BACKEND_OPENGL) : NULL;
    if (ctx && !gl) printf("         the OpenGL backend refused this context (needs compute shaders)\n");
    if (cpu) cfg[ncfg++] = (config){.name = "CPU", .r = cpu};
    if (gl) cfg[ncfg++] = (config){.name = "OpenGL", .r = gl};
    rt_renderer *pair[2] = {cpu, gl};
    rt_renderer *both = cpu && gl ? rt_multi_create_with(pair, 2) : NULL;
    if (both) cfg[ncfg++] = (config){.name = "CPU + OpenGL", .r = both, .split = 1};
    for (int i = 0; i < nspecs; i++) {
        rt_renderer *m = rt_multi_create(specs[i]);
        if (!m) { printf("spec \"%s\": no workers, skipped\n", specs[i]); continue; }
        config c = {.r = m, .split = 1};
        snprintf(c.name, sizeof c.name, "%s", specs[i]);
        cfg[ncfg++] = c;
    }
    int nrun = 0;
    for (int c = 0; c < ncfg; c++) {
        cfg[c].run = !nonly;
        for (int k = 0; k < nonly; k++) cfg[c].run |= !strcasecmp(only[k], cfg[c].name);
        nrun += cfg[c].run;
    }
    if (!nrun) { fprintf(stderr, "rtbench: no config matches --only\n"); return 1; }
    printf("scene    tools/rtsplit's: 30 spheres, textured BVH grid mesh, skinned strip\n");
    printf("timing   %d warm-up + %d timed frames per config%s\n\n", warmup, frames,
           want_gbuf ? ", with G-buffer" : "");

    scene *s = bench_scene_create();
    scene_camera *cam = scene_camera_create((vector){0, 0, 0}, (vector){0, 0, 1});
    double *times = calloc((size_t)frames, sizeof *times);
    double best_ms[MAX_SIZES][MAX_CONFIGS] = {{0}};

    for (int si = 0; si < nsizes; si++) {
        int w = sizes[si].w, h = sizes[si].h;
        size_t n = (size_t)w * (size_t)h;
        rt_viewport vp = {w, h, (float)M_PI / 3.0f};
        uint32_t *img[MAX_CONFIGS];
        rt_gbuffer g = {0};
        if (want_gbuf) g = (rt_gbuffer){calloc(n, 4), calloc(n, 4), calloc(n, 12)};
        printf("%dx%d\n", w, h);
        printf("  %-22s %9s %9s %7s   split\n", "", "median", "p95", "fps");

        for (int c = 0; c < ncfg; c++) {
            img[c] = calloc(n, 4);
            if (!cfg[c].run) continue;
            double share_rows[RT_MULTI_WORKERS_MAX] = {0}, worker_ms[RT_MULTI_WORKERS_MAX] = {0};
            int worker_frames[RT_MULTI_WORKERS_MAX] = {0};
            rt_multi_stats st = {0};
            for (int f = 0; f < warmup + frames; f++) {
                bench_scene_animate(s, cam, f);
                double t0 = now_ms();
                rt_renderer_render(cfg[c].r, s, cam, &vp, img[c], want_gbuf ? &g : NULL);
                double ms = now_ms() - t0;
                if (f < warmup) continue;
                times[f - warmup] = ms;
                if (cfg[c].split && rt_multi_get_stats(cfg[c].r, &st) == 0)
                    for (int k = 0; k < st.workers; k++) {
                        share_rows[k] += st.w[k].y1 - st.w[k].y0;
                        if (st.w[k].y1 > st.w[k].y0) {
                            worker_ms[k] += st.w[k].ms;
                            worker_frames[k]++;
                        }
                    }
            }
            qsort(times, (size_t)frames, sizeof *times, cmp_double);
            double med = times[frames / 2], p95 = times[(frames * 95) / 100 < frames ? (frames * 95) / 100 : frames - 1];
            best_ms[si][c] = med;
            printf("  %-22s %6.1f ms %6.1f ms %7.1f  ", cfg[c].name, med, p95, 1000.0 / med);
            for (int k = 0; cfg[c].split && k < st.workers; k++)
            {
                printf("%s %s %.0f%%", k ? " /" : "", st.w[k].name,
                       100.0 * share_rows[k] / ((double)frames * h));
                if (worker_frames[k]) printf(" %.1f ms", worker_ms[k] / worker_frames[k]);
                if (st.w[k].benched) printf(" (left out)");
            }
            printf("\n");
            fflush(stdout);
        }

        /* Same frame from every config, compared to the CPU's. */
        int last = warmup + frames - 1;
        bench_scene_animate(s, cam, last);
        for (int c = 0; c < ncfg; c++)
            if (cfg[c].run) rt_renderer_render(cfg[c].r, s, cam, &vp, img[c], want_gbuf ? &g : NULL);
        if (cfg[0].r == cpu && cfg[0].run)
            for (int c = 1; c < ncfg; c++)
                if (cfg[c].run)
                printf("  %-22s %.2f%% of pixels differ visibly from the CPU's\n",
                       cfg[c].name, differ_pct(img[0], img[c], n));
        if (both && !nonly) {
            int ci = -1, gi = -1;
            for (int c = 0; c < ncfg; c++) {
                if (cfg[c].r == cpu) ci = c;
                if (cfg[c].r == gl) gi = c;
            }
            for (int c = 0; c < ncfg; c++)
                if (cfg[c].r == both) {
                    double fastest = best_ms[si][ci] < best_ms[si][gi] ? best_ms[si][ci] : best_ms[si][gi];
                    printf("  split vs the faster device alone: %.2fx\n", fastest / best_ms[si][c]);
                }
        }
        if (save && si == 0)
            for (int c = 0; c < ncfg; c++) {
                if (!cfg[c].run) continue;
                char file[80];
                int k = 0;
                for (const char *q = cfg[c].name; *q && k < 70; q++)
                    file[k++] = (*q == ' ' || *q == ':' || *q == ',' || *q == '/') ? '_' : (char)(*q | 0x20);
                memcpy(file + k, ".ppm", 5);
                write_ppm(save, file, img[c], w, h);
            }
        printf("\n");
        for (int c = 0; c < ncfg; c++) free(img[c]);
        free(g.object_id); free(g.depth); free(g.normal);
    }

    free(times);
    scene_camera_destroy(cam);
    scene_destroy(s);
    /* Multi renderers borrow cpu and gl (rt_multi_create_with) or own
     * their own (specs): destroy them first. */
    for (int c = ncfg - 1; c >= 0; c--)
        if (cfg[c].split) rt_renderer_destroy(cfg[c].r);
    rt_renderer_destroy(gl);
    rt_renderer_destroy(cpu);
    if (ctx) SDL_GL_DeleteContext(ctx);
    if (win) SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
