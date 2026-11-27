#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "renderer.h"

#include <stddef.h>

#ifdef RT_HAVE_CPU_BACKEND
/* Forward-declare the CPU backend's internal constructor. This is a
 * cross-translation-unit symbol that lives in libs/raytrace/cpu/renderer.c.
 * It is not part of the public API — callers must go through
 * rt_renderer_create. */
rt_renderer *rt_cpu_renderer_create(void);
#endif
#ifdef RT_HAVE_OPENGL_BACKEND
rt_renderer *rt_opengl_renderer_create(void);
#endif
#ifdef RT_HAVE_VULKAN_BACKEND
rt_renderer *rt_vulkan_renderer_create(void);
#endif
#include "scene_accel.h"

rt_renderer *rt_renderer_create(rt_backend type) {
    switch (type) {
#ifdef RT_HAVE_CPU_BACKEND
    case RT_BACKEND_CPU: return rt_cpu_renderer_create();
#endif
#ifdef RT_HAVE_OPENGL_BACKEND
    case RT_BACKEND_OPENGL: return rt_opengl_renderer_create();
#endif
#ifdef RT_HAVE_VULKAN_BACKEND
    case RT_BACKEND_VULKAN: return rt_vulkan_renderer_create();
#endif
    case RT_BACKEND_MULTI: return rt_multi_create(NULL);
    default: break;                 /* not built into this library */
    }
    return NULL;
}

void rt_renderer_destroy(rt_renderer *r) {
    if (!r) return;
    r->destroy_fn(r);
}

void rt_renderer_render(rt_renderer *r,
                        const scene *scene,
                        const scene_camera *camera,
                        const rt_viewport *viewport,
                        uint32_t *pixels,
                        rt_gbuffer *gbuf) {
    r->render_fn(r, scene, camera, viewport, pixels, gbuf);
}

const char *rt_renderer_name(const rt_renderer *r) {
    return r->name_fn(r);
}

void rt_renderer_set_interlace(rt_renderer *r, int field) {
    if (r && r->set_interlace_fn) r->set_interlace_fn(r, field);
}

int rt_renderer_render_band(rt_renderer *r,
                            const scene *scene,
                            const scene_camera *camera,
                            const rt_viewport *viewport,
                            uint32_t *pixels,
                            rt_gbuffer *gbuf,
                            int y0, int y1, unsigned flags) {
    if (!r || !r->render_band_fn) return -1;
    if (y0 < 0) y0 = 0;
    if (y1 > viewport->height) y1 = viewport->height;
    if (y0 >= y1) return 0;
    return r->render_band_fn(r, scene, camera, viewport, pixels, gbuf, y0, y1, flags) == 0 ? 0 : -1;
}

int rt_renderer_supports_bands(const rt_renderer *r) {
    return r && r->render_band_fn != NULL;
}

void rt_scene_prepare(scene *s) {
    /* Skinning needs the node world matrices, which live in an accel;
     * a throwaway one per call keeps this stateless. */
    if (s->skin_count <= 0) return;
    rt_scene_accel a;
    rt_scene_accel_init(&a);
    rt_scene_accel_resolve_ex(&a, s, 1);
    rt_scene_accel_dispose(&a);
}

int rt_renderer_available(rt_backend type) {
    switch (type) {
#ifdef RT_HAVE_CPU_BACKEND
    case RT_BACKEND_CPU: return 1;
#endif
#ifdef RT_HAVE_OPENGL_BACKEND
    case RT_BACKEND_OPENGL: return 1;
#endif
#ifdef RT_HAVE_VULKAN_BACKEND
    case RT_BACKEND_VULKAN: return 1;
#endif
    case RT_BACKEND_MULTI: return 1;
    default: break;
    }
    return 0;
}
