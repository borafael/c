#ifndef RT_HEADLESS_GL_H
#define RT_HEADLESS_GL_H

/* An OpenGL 4.3 core context for the compute backend, with nothing on
 * screen: a hidden SDL window, or SDL's offscreen (EGL) driver when there
 * is no display (ssh, a container). Header-only, shared by apps/rtbench
 * and apps/rtworker; link SDL2, GL and libsysinfo.
 *
 * On a machine with an integrated and a discrete GPU, GL normally lands
 * on the integrated one. Unless the environment already chooses (any of
 * __NV_PRIME_RENDER_OFFLOAD, __GLX_VENDOR_LIBRARY_NAME, DRI_PRIME set),
 * headless_gl_open asks for the discrete one: NVIDIA's PRIME render
 * offload for an NVIDIA GPU, DRI_PRIME=1 for others under Mesa. If that
 * context can't be made it tries again without. */

#include <SDL2/SDL.h>
#include <SDL2/SDL_opengl.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gl_compat.h"
#include "sysinfo.h"

typedef struct {
    SDL_Window   *win;
    SDL_GLContext ctx;
    char renderer[128];   /* GL_RENDERER */
    char version[128];    /* GL_VERSION */
    char picked[64];      /* how the discrete GPU was asked for, or "" */
    char why[256];        /* why there's no context */
} headless_gl;

/* Which environment to set to reach the discrete GPU, or NULL. */
static inline const char *headless_gl_discrete_env(void) {
#if defined(__linux__)
    if (getenv("__NV_PRIME_RENDER_OFFLOAD") || getenv("__GLX_VENDOR_LIBRARY_NAME") ||
        getenv("DRI_PRIME"))
        return NULL;
    sysinfo si;
    if (sysinfo_query(&si) != 0) return NULL;
    int integrated = 0, nvidia = 0, other = 0;
    for (int i = 0; i < si.ngpus; i++) {
        if (si.gpus[i].kind == SYSINFO_GPU_INTEGRATED) integrated = 1;
        else if (si.gpus[i].kind == SYSINFO_GPU_DISCRETE) {
            if (si.gpus[i].pci_vendor == 0x10de || strstr(si.gpus[i].vendor, "NVIDIA")) nvidia = 1;
            else other = 1;
        }
    }
    if (!integrated) return NULL;
    if (nvidia) return "nvidia";
    if (other) return "dri_prime";
#endif
    return NULL;
}

static inline void headless_gl_set_env(const char *which, int on) {
#if defined(__linux__)
    if (!which) return;
    if (!strcmp(which, "nvidia")) {
        if (on) {
            setenv("__NV_PRIME_RENDER_OFFLOAD", "1", 1);
            setenv("__GLX_VENDOR_LIBRARY_NAME", "nvidia", 1);
        } else {
            unsetenv("__NV_PRIME_RENDER_OFFLOAD");
            unsetenv("__GLX_VENDOR_LIBRARY_NAME");
        }
    } else if (!strcmp(which, "dri_prime")) {
        if (on) setenv("DRI_PRIME", "1", 1);
        else unsetenv("DRI_PRIME");
    }
#else
    (void)which; (void)on;
#endif
}

static inline int headless_gl_try(headless_gl *g, const char *driver) {
    if (driver) SDL_SetHint(SDL_HINT_VIDEODRIVER, driver);
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        if (!g->why[0]) snprintf(g->why, sizeof g->why, "%s", SDL_GetError());
        return -1;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    g->win = SDL_CreateWindow("raytrace", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                              64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (g->win) g->ctx = SDL_GL_CreateContext(g->win);
    if (g->ctx) return 0;
    if (!g->why[0]) snprintf(g->why, sizeof g->why, "%s", SDL_GetError());
    if (g->win) SDL_DestroyWindow(g->win);
    g->win = NULL;
    SDL_Quit();
    return -1;
}

/* Make the context current on this thread. 0 on success; otherwise
 * g->why says what failed. */
static inline int headless_gl_open(headless_gl *g) {
    memset(g, 0, sizeof *g);
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");   /* the app handles signals */
    const char *discrete = headless_gl_discrete_env();
    int user_driver = getenv("SDL_VIDEODRIVER") != NULL;
    for (int pass = discrete ? 0 : 1; pass < 2 && !g->ctx; pass++) {
        headless_gl_set_env(discrete, pass == 0);
        if (headless_gl_try(g, NULL) != 0 && !user_driver) headless_gl_try(g, "offscreen");
        if (g->ctx && pass == 0)
            snprintf(g->picked, sizeof g->picked, "%s",
                     !strcmp(discrete, "nvidia") ? "NVIDIA PRIME offload" : "DRI_PRIME=1");
    }
    if (!g->ctx) return -1;
    gl_compat_init((gl_compat_loader_fn)SDL_GL_GetProcAddress);
    const char *r = (const char *)glGetString(GL_RENDERER);
    const char *v = (const char *)glGetString(GL_VERSION);
    snprintf(g->renderer, sizeof g->renderer, "%s", r ? r : "unknown");
    snprintf(g->version, sizeof g->version, "%s", v ? v : "unknown");
    g->why[0] = 0;
    return 0;
}

static inline void headless_gl_close(headless_gl *g) {
    if (g->ctx) SDL_GL_DeleteContext(g->ctx);
    if (g->win) SDL_DestroyWindow(g->win);
    if (g->ctx || g->win) SDL_Quit();
    g->ctx = NULL;
    g->win = NULL;
}

/* "NVIDIA GeForce RTX 5070 Laptop GPU/PCIe/SSE2" -> "RTX 5070 Laptop GPU",
 * "AMD Radeon 610M (radeonsi, ...)" -> "Radeon 610M". */
static inline void headless_gl_short_name(const char *renderer, char *out, size_t n) {
    const char *p = renderer;
    const char *prefixes[] = {"NVIDIA ", "GeForce ", "AMD ", "ATI ", "Mesa ", "Intel(R) ", "Intel "};
    for (int again = 1; again; ) {
        again = 0;
        for (size_t i = 0; i < sizeof prefixes / sizeof *prefixes; i++)
            if (!strncmp(p, prefixes[i], strlen(prefixes[i]))) { p += strlen(prefixes[i]); again = 1; }
    }
    size_t len = strcspn(p, "/(");
    while (len > 0 && p[len - 1] == ' ') len--;
    if (len >= n) len = n - 1;
    memcpy(out, p, len);
    out[len] = 0;
}

#endif
