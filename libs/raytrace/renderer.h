#ifndef RT_RENDERER_H
#define RT_RENDERER_H

#include <stdint.h>
#include "viewport.h"
#include "scene.h"

typedef struct rt_renderer rt_renderer;

/**
 * Available backend implementations. Each value corresponds to a
 * concrete rt_renderer implementation. Which backends are actually
 * built into the library depends on configure-time flags — use
 * rt_renderer_available() to check at runtime.
 */
typedef enum {
    RT_BACKEND_CPU = 0,
    RT_BACKEND_OPENGL = 1,
    RT_BACKEND_VULKAN = 2,
    /* Splits each frame into horizontal bands rendered at the same time
     * by several of the backends above (see rt_multi_create below). */
    RT_BACKEND_MULTI = 3,
} rt_backend;

/* Flags for rt_renderer_render_band. */
#define RT_RENDER_PREPARED 1u  /* the scene was already skinned this frame
                                  (rt_scene_prepare): don't skin again */

/**
 * Per-pixel geometric data captured at the primary ray hit. Pass a
 * non-NULL pointer to rt_renderer_render to fill these alongside the
 * usual colour buffer; pass NULL to skip the work entirely. Useful for
 * post-process effects that need to reason about scene geometry —
 * comic-style outlines, depth-of-field, screen-space AO, etc.
 *
 * Each buffer is width * height entries:
 *   - object_id: 0 means "no hit" (sky). Otherwise an opaque per-primitive
 *     id; equal ids mean the same surface, different ids mean a silhouette
 *     boundary. Stable within a frame, not across frames or scene edits.
 *   - depth: distance from the camera along the primary ray, in world
 *     units. Infinity (or any large value) on miss; check via object_id == 0.
 *   - normal: world-space surface normal, three floats (x,y,z) per pixel
 *     stored interleaved. Zero vector on miss.
 *
 * Only the CPU backend writes the G-buffer today. Asking the OpenGL
 * backend for one currently logs a warning and leaves the buffers as
 * the caller passed them (typically zeroed).
 */
typedef struct {
    uint32_t *object_id;
    float    *depth;
    float    *normal;  /* 3 * width * height — interleaved xyz */
} rt_gbuffer;

/**
 * Object-kind constants for decoding the high byte of
 * rt_gbuffer.object_id. The id layout is (kind << 24) | index. Most
 * consumers should treat object_id as opaque (compare for inequality
 * only); these are exposed so post-process passes that want to apply
 * selectively — e.g. only fog lit geometry, not the sky sphere — can
 * filter without depending on per-scene insertion order.
 */
#define RT_OBJ_KIND_SKY         0
#define RT_OBJ_KIND_SPHERE      1
#define RT_OBJ_KIND_PLANE       2
#define RT_OBJ_KIND_DISC        3
#define RT_OBJ_KIND_CYLINDER    4
#define RT_OBJ_KIND_TRIANGLE    5
#define RT_OBJ_KIND_MESH        6
#define RT_OBJ_KIND_BOX         7
#define RT_OBJ_KIND_SPRITE      8
#define RT_OBJ_KIND_HEIGHTFIELD 9
#define RT_OBJ_KIND_CONE       10
#define RT_OBJ_KIND_TORUS      11

static inline uint32_t rt_obj_kind(uint32_t object_id) {
    return object_id >> 24;
}

/**
 * Renderer vtable. Exposed in the public header so the dispatchers in
 * libs/raytrace/renderer.c can forward through the function pointers
 * without an extra translation-unit hop. Every field is private — do
 * not read or write them directly. Always go through the
 * rt_renderer_* functions below.
 *
 * backend_data points to an allocation owned by the backend (e.g.,
 * cpu_backend_data for the CPU implementation). The backend's
 * destroy_fn is responsible for freeing both backend_data and the
 * rt_renderer itself.
 */
struct rt_renderer {
    void        (*destroy_fn)(struct rt_renderer *r);
    void        (*render_fn)(struct rt_renderer *r,
                             const scene *scene,
                             const scene_camera *camera,
                             const rt_viewport *viewport,
                             uint32_t *pixels,
                             rt_gbuffer *gbuf);
    const char *(*name_fn)(const struct rt_renderer *r);
    /* Optional: set the interlace field (0 = even rows only, 1 = odd
     * rows only, any other value = full frame). NULL on backends that
     * don't support it (e.g. OpenGL). The top-level
     * rt_renderer_set_interlace wrapper is NULL-safe. */
    void        (*set_interlace_fn)(struct rt_renderer *r, int field);
    /* Optional: render only rows [y0, y1) of the frame. NULL on backends
     * that can't; rt_renderer_render_band reports that. Returns 0, or -1
     * if the band could not be rendered (a remote worker went away). */
    int         (*render_band_fn)(struct rt_renderer *r,
                                  const scene *scene,
                                  const scene_camera *camera,
                                  const rt_viewport *viewport,
                                  uint32_t *pixels,
                                  rt_gbuffer *gbuf,
                                  int y0, int y1, unsigned flags);
    /* Non-zero if the backend must be called from the thread that
     * created it (OpenGL: the thread owning the GL context). */
    int           needs_creator_thread;
    void         *backend_data;
};

/**
 * Return non-zero if the given backend was compiled into the library
 * and can be instantiated via rt_renderer_create(). Zero otherwise.
 * This is a pure predicate — it never allocates, never fails, and is
 * safe to call before any other rt_* function.
 */
int rt_renderer_available(rt_backend type);

/**
 * Create a new renderer backed by the requested implementation.
 * Returns NULL if the requested backend is not built into the library
 * (check with rt_renderer_available first) or if allocation fails.
 *
 * The returned handle must be freed with rt_renderer_destroy. Reuse
 * the same handle across frames — do not create a new renderer per
 * frame (backends may do non-trivial setup like allocating a thread
 * pool or compiling GPU kernels).
 */
rt_renderer *rt_renderer_create(rt_backend type);

/**
 * Destroy a renderer and release its resources (thread pool, task
 * scratch buffer). Safe to call with NULL.
 */
void rt_renderer_destroy(rt_renderer *r);

/**
 * Render a single frame into pixels. Fully synchronous: returns only
 * after the frame is complete. pixels must point to at least
 * viewport->width * viewport->height uint32_t's in ARGB8888 format.
 *
 * If gbuf is non-NULL, the backend additionally fills the G-buffer
 * channels (object_id, depth, normal) for every pixel. Pass NULL to
 * skip — most callers want NULL. See the rt_gbuffer doc above.
 *
 * Scene/camera/viewport are passed by pointer and consumed read-only
 * during the call. The caller retains ownership; the renderer does not
 * keep references after the call returns.
 */
void rt_renderer_render(rt_renderer *r,
                        const scene *scene,
                        const scene_camera *camera,
                        const rt_viewport *viewport,
                        uint32_t *pixels,
                        rt_gbuffer *gbuf);

/**
 * Return a human-readable name for the renderer implementation
 * ("CPU"). The returned string is statically allocated and must not be
 * freed.
 */
const char *rt_renderer_name(const rt_renderer *r);

/**
 * Set the interlace field for backends that support it. Pass 0 to
 * render only even rows, 1 for odd, any other value (e.g. -1) for full
 * frame. No-op on backends without interlace support. NULL-safe.
 *
 * Skipped rows are left untouched in the framebuffer — pair with not
 * clearing the pixel buffer between frames to get CRT-style phosphor
 * persistence on moving content.
 */
void rt_renderer_set_interlace(rt_renderer *r, int field);

/**
 * Render only rows [y0, y1) of the frame. pixels and gbuf are still the
 * full-frame buffers (viewport->width * viewport->height); rows outside
 * the band are left untouched. Every pixel comes out exactly as a full
 * rt_renderer_render would produce it.
 *
 * Pass RT_RENDER_PREPARED when rt_scene_prepare already ran for this
 * frame, so several renderers can work on one scene at once (skinning
 * rewrites the scene; everything else only reads it).
 *
 * Returns 0, or -1 if this backend can't render bands or failed to
 * (a remote worker that disconnected); rows may then be partly drawn.
 */
int rt_renderer_render_band(rt_renderer *r,
                            const scene *scene,
                            const scene_camera *camera,
                            const rt_viewport *viewport,
                            uint32_t *pixels,
                            rt_gbuffer *gbuf,
                            int y0, int y1, unsigned flags);

/** Non-zero if rt_renderer_render_band works on this renderer. */
int rt_renderer_supports_bands(const rt_renderer *r);

/**
 * Skin the scene for this frame (apply skeletal animation to skinned
 * meshes), the only step of a frame that writes to the scene. Call once
 * before rendering bands with RT_RENDER_PREPARED.
 */
void rt_scene_prepare(scene *s);

/**
 * Colour of material m's texture at world point p, exactly as the CPU
 * backend shades it (procedural kinds; world_to_obj applied). Image
 * textures sample at (u, v) from `textures` (may be NULL otherwise).
 * Lets an app bake a procedural look once, e.g. a sky into a
 * background image instead of an enclosing sphere every ray must test.
 */
scene_color rt_material_color(const scene_material *m, const scene_texture *textures,
                              vector p, float u, float v);

/* ---- multi-device rendering ---- */

/**
 * A renderer that splits every frame into horizontal bands, one per
 * worker, renders them at the same time and stitches the result. Band
 * heights adapt from frame to frame so the workers finish together.
 *
 * spec lists the workers, comma-separated:
 *     "cpu"          the CPU backend, all threads
 *     "cpu:4"        the CPU backend with 4 threads
 *     "opengl"       the OpenGL backend (needs a current GL context)
 *     "remote:HOST[:PORT]"   an rtworker on another machine
 *                    (rt_remote_create)
 *     "remote:auto"  every idle rtworker announcing on the LAN
 * e.g. "cpu,opengl", "cpu:6,cpu:6" or "cpu,remote:192.168.1.20". NULL means the RT_MULTI
 * environment variable, or "cpu,opengl" if it is unset. Workers that
 * can't be created (no GL context, say) are skipped with a message;
 * returns NULL only if none could be.
 *
 * rt_renderer_create(RT_BACKEND_MULTI) is rt_multi_create(NULL).
 */
rt_renderer *rt_multi_create(const char *spec);

/**
 * Same, from renderers the caller already has. They are borrowed: the
 * caller keeps them alive and destroys them after the multi renderer.
 * Each must support bands (rt_renderer_supports_bands); NULL otherwise.
 */
rt_renderer *rt_multi_create_with(rt_renderer *const *workers, int n);

#define RT_MULTI_WORKERS_MAX 8

typedef struct {
    int workers;
    struct {
        char  name[48];   /* "CPU x6", "OpenGL", "attic (CPU x3)" */
        int   y0, y1;     /* band rendered last frame */
        float ms;         /* how long it took */
        float share;      /* fraction of the frame it gets next */
        int   dead;       /* failed (a remote worker went away): no rows */
        int   benched;    /* left out: frames were faster without it
                           * (retried now and then, see multi/renderer.c) */
    } w[RT_MULTI_WORKERS_MAX];
    float frame_ms;       /* wall time of the last frame */
} rt_multi_stats;

/** Stats from the last frame. Returns 0, or -1 if r isn't a multi
 * renderer. */
int rt_multi_get_stats(const rt_renderer *r, rt_multi_stats *out);

/* ---- remote rendering ---- */

/* Service name, protocol version and default port (TCP and UDP) of
 * rtworker, the daemon that renders bands for other machines. */
#define RT_REMOTE_SERVICE "rtrender"
#define RT_REMOTE_VERSION 4   /* 2: light casts_shadows, material no_shadow;
                                 3: material ripple_*;
                                 4: ripple_* -> material bump */
#define RT_REMOTE_PORT    7420

/**
 * A renderer that draws on an rtworker over the network: "host" or
 * "host:port". Connects and handshakes before returning (up to a few
 * seconds); NULL if the worker can't be reached or refuses (it prints
 * why). Meant as a worker of a multi renderer ("cpu,remote:HOST"),
 * which gives it the rows it can deliver in time and takes them back
 * if the connection drops: from then on its bands fail.
 *
 * The scene is sent every frame; large buffers (textures, meshes,
 * skins) only when they change. Buffers the scene borrows (texture and
 * sprite pixels, heightfields) are assumed unchanged while their
 * address and size are: call rt_remote_buffers_changed after editing
 * one in place.
 */
rt_renderer *rt_remote_create(const char *address);

/**
 * Listen for rtworkers announcing on the LAN for wait_ms and write the
 * addresses ("a.b.c.d:port") of up to max idle ones into addrs.
 * Returns how many were found. The multi spec "remote:auto" uses this
 * and connects to every one.
 */
int rt_remote_discover(int wait_ms, char (*addrs)[32], int max);

/** Borrowed scene buffers were edited in place: look at them again. */
void rt_remote_buffers_changed(void);

typedef struct {
    char     worker[64];      /* the worker's name and devices */
    int      connected;       /* 0 once the connection dropped */
    char     reason[128];     /* why it dropped */
    float    rtt_ms;          /* smoothed round trip */
    float    render_ms;       /* last band: rendering on the worker */
    float    total_ms;        /* last band: request to pixels here */
    uint64_t sent_last;       /* bytes sent for the last band (scene + new blobs) */
    uint64_t received_last;   /* bytes received for it (pixels) */
    uint32_t blobs_last;      /* large buffers uploaded for it */
    uint64_t frames;
} rt_remote_stats;

/** Returns 0, or -1 if r isn't a remote renderer. */
int rt_remote_get_stats(const rt_renderer *r, rt_remote_stats *out);

#endif /* RT_RENDERER_H */
