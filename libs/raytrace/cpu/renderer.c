#include "renderer.h"
#include "render_chunk.h"
#include "scene_accel.h"
#include "thread_pool.h"
#include "matrix.h"

#include <stdint.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

/* Env-var overrides honored at rt_cpu_renderer_create time.
 *   RT_CPU_THREADS=<int>   pin the CPU backend's thread-pool size
 *                          (1..N, clamped to >= 1). Useful for
 *                          benchmarking on a machine that does not
 *                          represent the target hardware.
 *   RT_CPU_INTERLACE=0|1   render only even (0) or odd (1) rows;
 *                          unset or any other value renders all rows.
 *   RT_CPU_BVH=0           disable the per-frame scene BVH and test every
 *                          primitive linearly (A/B checks; same pixels). */
static int env_int_or(const char *name, int fallback) {
    const char *s = getenv(name);
    if (!s || !*s) return fallback;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (end == s) return fallback;
    return (int)v;
}

static int detect_cpu_count(void) {
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return (int)si.dwNumberOfProcessors;
#else
    return (int)sysconf(_SC_NPROCESSORS_ONLN);
#endif
}

typedef struct {
    uint32_t *pixels;
    rt_gbuffer *gbuf;          /* may be NULL */
    const rt_viewport *viewport;
    int y_start;
    int y_end;
    const scene_camera *camera;
    const scene *scene;
    const rt_scene_bvh *sbvh;     /* may be NULL: linear primitive tests */
    const mat4 *mesh_world_inv;
    int interlace_field;
} cpu_render_task;

typedef struct {
    thread_pool *pool;
    int num_threads;
    cpu_render_task *tasks;       /* scratch buffer sized [num_threads] */
    rt_scene_accel accel;         /* per-frame node/mesh transform scratch */
    int interlace_field;          /* -1 full, 0/1 even/odd rows only */
    int use_bvh;                  /* RT_CPU_BVH, default on */
    rt_scene_bvh sbvh;            /* rebuilt every frame, buffers reused */
} cpu_backend_data;

static void cpu_render_task_fn(void *arg) {
    cpu_render_task *t = arg;
    rt_render_chunk(t->pixels, t->gbuf, t->viewport, t->y_start, t->y_end,
                    t->camera, t->scene, t->sbvh, t->mesh_world_inv,
                    t->interlace_field);
}

static void cpu_destroy(rt_renderer *r) {
    cpu_backend_data *d = r->backend_data;
    thread_pool_destroy(d->pool);
    free(d->tasks);
    rt_scene_accel_dispose(&d->accel);
    rt_scene_bvh_free(&d->sbvh);
    free(d);
    free(r);
}

static int cpu_render_band(rt_renderer *r,
                           const scene *scene_in,
                           const scene_camera *camera,
                           const rt_viewport *viewport,
                           uint32_t *pixels,
                           rt_gbuffer *gbuf,
                           int y0, int y1, unsigned flags) {
    cpu_backend_data *d = r->backend_data;
    /* Skinning mutates mesh vertex buffers and BVHs; the rest of the
     * render path treats the scene as read-only. The renderer interface
     * passes a const pointer for the rigid contract — cast away locally.
     * With RT_RENDER_PREPARED the caller already skinned, and this call
     * only reads the scene. */
    scene *scn = (scene *)(uintptr_t)scene_in;
    int rows = y1 - y0;

    int rows_per = rows / d->num_threads;
    if (rows_per < 1) rows_per = 1;

    int n = rows / rows_per;
    if (n > d->num_threads) n = d->num_threads;
    if (n < 1) n = 1;

    const mat4 *mesh_world_inv = NULL;
    int skin = !(flags & RT_RENDER_PREPARED);
    if (rt_scene_accel_resolve_ex(&d->accel, scn, skin) && scn->mesh_count > 0) {
        mesh_world_inv = d->accel.mesh_world_inv;
    }

    /* Top-level BVH over the bounded primitives, rebuilt each frame (the
     * scene may have changed arbitrarily since the last call). On OOM
     * fall back to linear tests rather than dropping primitives. */
    const rt_scene_bvh *sbvh = NULL;
    if (d->use_bvh && rt_scene_bvh_build(&d->sbvh, scn)) sbvh = &d->sbvh;

    for (int i = 0; i < n; i++) {
        d->tasks[i] = (cpu_render_task){
            .pixels          = pixels,
            .gbuf            = gbuf,
            .viewport        = viewport,
            .y_start         = y0 + i * rows_per,
            .y_end           = (i == n - 1) ? y1 : y0 + (i + 1) * rows_per,
            .camera          = camera,
            .scene           = scn,
            .sbvh            = sbvh,
            .mesh_world_inv  = mesh_world_inv,
            .interlace_field = d->interlace_field,
        };
        thread_pool_submit(d->pool, cpu_render_task_fn, &d->tasks[i]);
    }
    thread_pool_wait(d->pool);
    return 0;
}

static void cpu_render(rt_renderer *r,
                       const scene *scene_in,
                       const scene_camera *camera,
                       const rt_viewport *viewport,
                       uint32_t *pixels,
                       rt_gbuffer *gbuf) {
    (void)cpu_render_band(r, scene_in, camera, viewport, pixels, gbuf,
                          0, viewport->height, 0);
}

static const char *cpu_name(const rt_renderer *r) {
    (void)r;
    return "CPU";
}

static void cpu_set_interlace(rt_renderer *r, int field) {
    cpu_backend_data *d = (cpu_backend_data *)r->backend_data;
    if (field != 0 && field != 1) field = -1;
    d->interlace_field = field;
}

/* threads <= 0: RT_CPU_THREADS, else every core. Used directly by the
 * multi backend to split cores between CPU workers. */
rt_renderer *rt_cpu_renderer_create_threads(int threads) {
    rt_renderer *r = calloc(1, sizeof(*r));
    if (!r) return NULL;

    cpu_backend_data *d = calloc(1, sizeof(*d));
    if (!d) {
        free(r);
        return NULL;
    }

    int n = threads > 0 ? threads : env_int_or("RT_CPU_THREADS", 0);
    if (n < 1) {
        n = detect_cpu_count();
        if (n < 1) n = 4;
    }

    int field = env_int_or("RT_CPU_INTERLACE", -1);
    if (field != 0 && field != 1) field = -1;

    d->num_threads = n;
    d->interlace_field = field;
    d->use_bvh = env_int_or("RT_CPU_BVH", 1) != 0;
    d->pool = thread_pool_create(n);
    if (!d->pool) {
        free(d);
        free(r);
        return NULL;
    }

    d->tasks = malloc(sizeof(cpu_render_task) * (size_t)n);
    if (!d->tasks) {
        thread_pool_destroy(d->pool);
        free(d);
        free(r);
        return NULL;
    }

    r->destroy_fn       = cpu_destroy;
    r->render_fn        = cpu_render;
    r->name_fn          = cpu_name;
    r->set_interlace_fn = cpu_set_interlace;
    r->render_band_fn   = cpu_render_band;
    r->backend_data     = d;
    return r;
}

rt_renderer *rt_cpu_renderer_create(void) {
    return rt_cpu_renderer_create_threads(0);
}
