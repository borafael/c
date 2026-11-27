/*
 * Multi-device backend: split-frame rendering across several renderers.
 *
 * Each frame is cut into horizontal bands, one per worker, top to bottom
 * in worker order. Every frame:
 *
 *   1. prepare once: skin the scene (the only step that writes to it),
 *      so the workers can then share it read-only;
 *   2. fan out: workers bound to the calling thread (OpenGL, whose
 *      context lives there) render inline, the rest on helper threads;
 *   3. gather: wait for all bands, time each one;
 *   4. rebalance: next frame's band heights follow each worker's
 *      measured rows per millisecond, smoothed.
 *
 * A worker whose band fails (a remote machine that went away) has the
 * band redrawn by a working one in the same frame and gets no rows
 * after that.
 *
 * Step 4 settles where every worker takes the same time: if they all
 * take T, each one's rate is rows/T, proportional to the rows it already
 * has, so nothing moves. Rows near the horizon usually cost more than
 * sky rows, which this handles without modelling: a band that drifts
 * into expensive rows slows down and gives rows back.
 */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "renderer.h"
#include "scene_accel.h"
#include "thread_pool.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <time.h>
#endif

#ifdef RT_HAVE_CPU_BACKEND
rt_renderer *rt_cpu_renderer_create_threads(int threads);
#endif

/* Smoothing for the rate estimate: weight of the newest frame. */
#define RATE_ALPHA 0.5f
/* Every worker keeps at least this share of the rows, so a slow one is
 * still measured and can earn rows back if it speeds up. */
#define MIN_SHARE 0.02f

typedef struct {
    rt_renderer *r;
    int          owned;
    char         name[48];
    float        rate;        /* rows per ms, smoothed; 0 = not measured */
    int          y0, y1;
    float        ms;
    int          failed;      /* this frame's band failed */
    int          dead;        /* failed before: no more rows */
    struct multi_data *m;     /* back pointer for the task */
} worker;

typedef struct multi_data {
    worker       w[RT_MULTI_WORKERS_MAX];
    int          n;
    thread_pool *pool;        /* helper threads, one per off-thread worker */
    rt_scene_accel accel;     /* for the once-per-frame skinning */
    char         name[160];
    rt_multi_stats stats;
    int          last_height;

    /* The frame being rendered, read by the helper tasks. */
    const scene        *scene;
    const scene_camera *camera;
    const rt_viewport  *viewport;
    uint32_t           *pixels;
    rt_gbuffer         *gbuf;
} multi_data;

static double now_ms(void) {
#ifdef _WIN32
    static LARGE_INTEGER freq;
    LARGE_INTEGER t;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)freq.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
#endif
}

static void run_band(worker *w) {
    multi_data *m = w->m;
    double t0 = now_ms();
    w->failed = 0;
    if (w->y1 > w->y0)
        w->failed = rt_renderer_render_band(w->r, m->scene, m->camera, m->viewport,
                                            m->pixels, m->gbuf, w->y0, w->y1,
                                            RT_RENDER_PREPARED) != 0;
    w->ms = (float)(now_ms() - t0);
}

static void band_task(void *arg) { run_band(arg); }

/* Cut rows [y0, y1) into bands proportional to the workers' rates. */
static void assign_bands(multi_data *m, int y0, int y1) {
    int h = y1 - y0;
    float share[RT_MULTI_WORKERS_MAX], total = 0;
    int measured = 1, alive = 0;
    for (int i = 0; i < m->n; i++) {
        if (m->w[i].dead) continue;
        alive++;
        if (m->w[i].rate <= 0) measured = 0;
    }
    for (int i = 0; i < m->n; i++) {
        share[i] = m->w[i].dead ? 0 : measured ? m->w[i].rate : 1.0f;  /* equal until measured */
        total += share[i];
    }
    for (int i = 0; i < m->n; i++) {
        if (m->w[i].dead) continue;
        share[i] = total > 0 ? share[i] / total : 1.0f;
        if (share[i] < MIN_SHARE) share[i] = MIN_SHARE;
    }
    if (alive == 0) share[0] = 1;    /* all failed: keep trying the first */
    total = 0;
    for (int i = 0; i < m->n; i++) total += share[i];

    /* Cumulative rounding so the bands tile [0, h) exactly. */
    float acc = 0;
    int y = 0;
    for (int i = 0; i < m->n; i++) {
        acc += share[i] / total;
        int end = (i == m->n - 1) ? h : (int)(acc * (float)h + 0.5f);
        if (end < y) end = y;
        if (end > h) end = h;
        m->w[i].y0 = y0 + y;
        m->w[i].y1 = y0 + end;
        y = end;
    }
}

static void update_rates(multi_data *m) {
    for (int i = 0; i < m->n; i++) {
        worker *w = &m->w[i];
        int rows = w->y1 - w->y0;
        if (rows <= 0 || w->ms <= 0.01f) continue;   /* nothing to learn */
        float rate = (float)rows / w->ms;
        w->rate = w->rate > 0 ? (1 - RATE_ALPHA) * w->rate + RATE_ALPHA * rate : rate;
    }
}

/* Rows [y0, y1) of the frame: the whole frame, or (on an rtworker) the
 * band the host gave this machine. */
static int multi_render_band(rt_renderer *r, const scene *scene_in,
                             const scene_camera *camera, const rt_viewport *viewport,
                             uint32_t *pixels, rt_gbuffer *gbuf,
                             int y0, int y1, unsigned flags) {
    multi_data *m = r->backend_data;
    double t0 = now_ms();
    int h = viewport->height;

    /* A new resolution invalidates rows/ms; start again from equal. */
    if (h != m->last_height) {
        for (int i = 0; i < m->n; i++) m->w[i].rate = 0;
        m->last_height = h;
    }

    /* 1. Prepare: skinning is the one step that writes to the scene. */
    scene *scn = (scene *)(uintptr_t)scene_in;
    if (scn->skin_count > 0 && !(flags & RT_RENDER_PREPARED))
        rt_scene_accel_resolve_ex(&m->accel, scn, 1);

    m->scene = scn;
    m->camera = camera;
    m->viewport = viewport;
    m->pixels = pixels;
    m->gbuf = gbuf;
    assign_bands(m, y0, y1);

    /* 2. Fan out. Workers tied to this thread run here, the others on
     * the helper threads; if none is tied, the first one runs here so
     * this thread isn't idle. */
    int any_tied = 0;
    for (int i = 0; i < m->n; i++) any_tied |= m->w[i].r->needs_creator_thread;
    for (int i = 0; i < m->n; i++) {
        int here = m->w[i].r->needs_creator_thread || (!any_tied && i == 0);
        if (!here) thread_pool_submit(m->pool, band_task, &m->w[i]);
    }
    for (int i = 0; i < m->n; i++) {
        int here = m->w[i].r->needs_creator_thread || (!any_tied && i == 0);
        if (here) run_band(&m->w[i]);
    }

    /* 3. Gather. A failed band is redrawn here by the first worker that
     * is still fine, and its worker gets no more rows. */
    thread_pool_wait(m->pool);
    for (int i = 0; i < m->n; i++) {
        worker *w = &m->w[i];
        if (!w->failed) continue;
        if (!w->dead)
            fprintf(stderr, "rt_multi: %s failed, its rows go to the others\n", w->name);
        w->dead = 1;
        w->rate = 0;
        for (int j = 0; j < m->n; j++) {
            worker *f = &m->w[j];
            if (f->dead || f->failed) continue;
            if (rt_renderer_render_band(f->r, m->scene, m->camera, m->viewport,
                                        m->pixels, m->gbuf, w->y0, w->y1,
                                        RT_RENDER_PREPARED) == 0)
                break;
        }
    }

    /* 4. Rebalance for the next frame, and publish stats. */
    update_rates(m);
    m->stats.workers = m->n;
    m->stats.frame_ms = (float)(now_ms() - t0);
    float total = 0;
    int alive = 0;
    for (int i = 0; i < m->n; i++) { total += m->w[i].rate; alive += !m->w[i].dead; }
    for (int i = 0; i < m->n; i++) {
        worker *w = &m->w[i];
        memcpy(m->stats.w[i].name, w->name, sizeof w->name);
        m->stats.w[i].dead = w->dead;
        m->stats.w[i].y0 = w->y0;
        m->stats.w[i].y1 = w->y1;
        m->stats.w[i].ms = w->ms;
        m->stats.w[i].share = w->dead ? 0
                            : total > 0 ? w->rate / total : 1.0f / (float)(alive ? alive : 1);
    }
    return alive > 0 ? 0 : -1;
}

static void multi_render(rt_renderer *r, const scene *scene_in,
                         const scene_camera *camera, const rt_viewport *viewport,
                         uint32_t *pixels, rt_gbuffer *gbuf) {
    (void)multi_render_band(r, scene_in, camera, viewport, pixels, gbuf,
                            0, viewport->height, 0);
}

static void multi_set_interlace(rt_renderer *r, int field) {
    multi_data *m = r->backend_data;
    for (int i = 0; i < m->n; i++) rt_renderer_set_interlace(m->w[i].r, field);
}

static const char *multi_name(const rt_renderer *r) {
    return ((const multi_data *)r->backend_data)->name;
}

static void multi_destroy(rt_renderer *r) {
    multi_data *m = r->backend_data;
    if (m->pool) thread_pool_destroy(m->pool);
    for (int i = 0; i < m->n; i++)
        if (m->w[i].owned) rt_renderer_destroy(m->w[i].r);
    rt_scene_accel_dispose(&m->accel);
    free(m);
    free(r);
}

/* Build the renderer around m's workers (already filled in). */
static rt_renderer *finish(multi_data *m) {
    if (m->n == 0) { free(m); return NULL; }
    int helpers = m->n;                 /* at most n-1 run off-thread */
    m->pool = thread_pool_create(helpers);
    rt_renderer *r = calloc(1, sizeof *r);
    if (!m->pool || !r) {
        free(r);
        for (int i = 0; i < m->n; i++) if (m->w[i].owned) rt_renderer_destroy(m->w[i].r);
        if (m->pool) thread_pool_destroy(m->pool);
        free(m);
        return NULL;
    }
    rt_scene_accel_init(&m->accel);

    size_t len = (size_t)snprintf(m->name, sizeof m->name, "Multi (");
    for (int i = 0; i < m->n && len < sizeof m->name; i++) {
        m->w[i].m = m;
        len += (size_t)snprintf(m->name + len, sizeof m->name - len, "%s%s",
                                i ? " + " : "", m->w[i].name);
    }
    if (len < sizeof m->name) snprintf(m->name + len, sizeof m->name - len, ")");

    r->destroy_fn       = multi_destroy;
    r->render_fn        = multi_render;
    r->name_fn          = multi_name;
    r->set_interlace_fn = multi_set_interlace;
    /* Bands let an rtworker split the host's band across its devices.
     * Nesting multi renderers is refused in add_worker. */
    r->render_band_fn   = multi_render_band;
    /* An OpenGL worker runs on the calling thread, so the whole multi
     * renderer must be called from the thread that created it. */
    for (int i = 0; i < m->n; i++)
        r->needs_creator_thread |= m->w[i].r->needs_creator_thread;
    r->backend_data     = m;
    return r;
}

static int add_worker(multi_data *m, rt_renderer *r, int owned, const char *name) {
    if (!r) return -1;
    if (!rt_renderer_supports_bands(r) || r->name_fn == multi_name ||
        m->n == RT_MULTI_WORKERS_MAX) {
        fprintf(stderr, "rt_multi: %s can't render bands, skipped\n", rt_renderer_name(r));
        if (owned) rt_renderer_destroy(r);
        return -1;
    }
    worker *w = &m->w[m->n++];
    memset(w, 0, sizeof *w);
    w->r = r;
    w->owned = owned;
    snprintf(w->name, sizeof w->name, "%s", name ? name : rt_renderer_name(r));
    return 0;
}

rt_renderer *rt_multi_create_with(rt_renderer *const *workers, int n) {
    if (!workers || n <= 0 || n > RT_MULTI_WORKERS_MAX) return NULL;
    for (int i = 0; i < n; i++)
        if (!workers[i] || !rt_renderer_supports_bands(workers[i]) ||
            workers[i]->name_fn == multi_name) return NULL;
    multi_data *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    for (int i = 0; i < n; i++) add_worker(m, workers[i], 0, NULL);
    return finish(m);
}

/* Next comma- or space-separated token of *p (modified in place). */
static char *next_token(char **p) {
    char *s = *p;
    while (*s == ',' || *s == ' ') s++;
    if (!*s) return NULL;
    char *end = s;
    while (*end && *end != ',' && *end != ' ') end++;
    *p = *end ? end + 1 : end;
    *end = 0;
    return s;
}

rt_renderer *rt_multi_create(const char *spec) {
    if (!spec) spec = getenv("RT_MULTI");
    if (!spec || !spec[0]) spec = "cpu,opengl";

    multi_data *m = calloc(1, sizeof *m);
    if (!m) return NULL;

    char buf[512];
    snprintf(buf, sizeof buf, "%s", spec);
    /* Not strtok: its hidden state breaks when two threads parse specs
     * at once (an rtworker thread starting next to a host, in tests). */
    char *next = buf;
    for (char *tok; (tok = next_token(&next)) != NULL;) {
        char *colon = strchr(tok, ':');
        int arg = 0;
        const char *rest = "";
        if (colon) { *colon = 0; rest = colon + 1; arg = atoi(rest); }
        if (strcmp(tok, "remote") == 0 && strcmp(rest, "auto") == 0) {
            char addrs[RT_MULTI_WORKERS_MAX][32];
            int n = rt_remote_discover(1500, addrs, RT_MULTI_WORKERS_MAX - m->n);
            if (n == 0) fprintf(stderr, "rt_multi: no idle rtworker found on the LAN\n");
            for (int k = 0; k < n; k++) add_worker(m, rt_remote_create(addrs[k]), 1, NULL);
        } else if (strcmp(tok, "remote") == 0) {
            rt_renderer *r = rest[0] ? rt_remote_create(rest) : NULL;
            if (!r) fprintf(stderr, "rt_multi: remote worker \"%s\" unavailable, skipped\n", rest);
            add_worker(m, r, 1, NULL);
        } else if (strcmp(tok, "cpu") == 0) {
#ifdef RT_HAVE_CPU_BACKEND
            char name[24];
            rt_renderer *r = rt_cpu_renderer_create_threads(arg);
            if (arg > 0) snprintf(name, sizeof name, "CPU x%d", arg);
            else snprintf(name, sizeof name, "CPU");
            if (!r) fprintf(stderr, "rt_multi: CPU worker failed to start\n");
            add_worker(m, r, 1, name);
#else
            fprintf(stderr, "rt_multi: CPU backend not built, skipped\n");
#endif
        } else if (strcmp(tok, "opengl") == 0 || strcmp(tok, "gl") == 0) {
            rt_renderer *r = rt_renderer_available(RT_BACKEND_OPENGL)
                           ? rt_renderer_create(RT_BACKEND_OPENGL) : NULL;
            if (!r) fprintf(stderr, "rt_multi: OpenGL worker unavailable "
                                    "(not built, or no GL 4.3 context), skipped\n");
            add_worker(m, r, 1, "OpenGL");
        } else {
            fprintf(stderr, "rt_multi: unknown worker \"%s\", skipped\n", tok);
        }
    }
    if (m->n == 0) fprintf(stderr, "rt_multi: no workers from \"%s\"\n", spec);
    return finish(m);
}

int rt_multi_get_stats(const rt_renderer *r, rt_multi_stats *out) {
    if (!r || r->name_fn != multi_name) return -1;
    *out = ((const multi_data *)r->backend_data)->stats;
    return 0;
}
