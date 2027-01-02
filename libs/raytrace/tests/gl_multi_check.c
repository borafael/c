/*
 * CPU + OpenGL split-frame check on a headless GL context.
 *
 * Needs EGL with a surfaceless GL 4.3+ context, e.g. Mesa's software
 * llvmpipe; docker/gl-test.sh builds and runs it in the Linux image.
 * Not part of `make check`, which can't assume a GL context exists.
 *
 * CPU and GPU floating point differ slightly, so a mixed frame is not
 * bit-identical to either renderer alone. What must hold exactly: rows
 * an OpenGL band rendered equal a full OpenGL frame, and rows a CPU band
 * rendered equal a full CPU frame, skinned meshes included.
 *
 * With OUT=<dir> it also writes cpu.ppm, gl.ppm and multi.ppm there.
 */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "renderer.h"
#include "test_scenes.h"
#include "viewport.h"

rt_renderer *rt_cpu_renderer_create_threads(int threads);

static int failures;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  ok    "); } else { printf("  FAIL  "); failures++; } \
    printf(__VA_ARGS__); printf("\n"); } while (0)

/* ---- headless context ---- */

static int make_context(void) {
    EGLDisplay dpy = EGL_NO_DISPLAY;
    PFNEGLGETPLATFORMDISPLAYEXTPROC get_platform_display =
        (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    if (get_platform_display)
        dpy = get_platform_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    if (dpy == EGL_NO_DISPLAY) dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, NULL, NULL)) {
        fprintf(stderr, "no EGL display\n");
        return -1;
    }
    if (!eglBindAPI(EGL_OPENGL_API)) { fprintf(stderr, "no desktop GL in EGL\n"); return -1; }
    EGLint cfg_attrs[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_SURFACE_TYPE, 0, EGL_NONE };
    EGLConfig cfg;
    EGLint n = 0;
    if (!eglChooseConfig(dpy, cfg_attrs, &cfg, 1, &n) || n == 0) {
        EGLint any[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE };
        if (!eglChooseConfig(dpy, any, &cfg, 1, &n) || n == 0) {
            fprintf(stderr, "no EGL config\n");
            return -1;
        }
    }
    EGLint ctx_attrs[] = {
        EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 3,
        EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
        EGL_NONE };
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attrs);
    if (ctx == EGL_NO_CONTEXT) { fprintf(stderr, "no GL 4.3 context\n"); return -1; }
    if (!eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) {
        fprintf(stderr, "surfaceless make-current failed\n");
        return -1;
    }
    printf("GL: %s / %s\n", glGetString(GL_VERSION), glGetString(GL_RENDERER));
    return 0;
}

/* ---- frames ---- */

typedef struct {
    int w, h;
    uint32_t *px, *id;
    float *depth, *normal;
} frame;

static void frame_init(frame *f, int w, int h) {
    f->w = w; f->h = h;
    f->px = malloc(sizeof(uint32_t) * (size_t)(w * h));
    f->id = malloc(sizeof(uint32_t) * (size_t)(w * h));
    f->depth = malloc(sizeof(float) * (size_t)(w * h));
    f->normal = malloc(sizeof(float) * 3 * (size_t)(w * h));
}

static void frame_fill(frame *f, uint32_t v) {
    for (int i = 0; i < f->w * f->h; i++) { f->px[i] = v; f->id[i] = v; f->depth[i] = -1; }
    for (int i = 0; i < 3 * f->w * f->h; i++) f->normal[i] = -7;
}

static void frame_free(frame *f) { free(f->px); free(f->id); free(f->depth); free(f->normal); }

static void render(rt_renderer *r, const scene *s, const scene_camera *cam, frame *f) {
    frame_fill(f, 0);
    rt_gbuffer g = { f->id, f->depth, f->normal };
    rt_viewport vp = { f->w, f->h, (float)M_PI / 3.0f };
    rt_renderer_render(r, s, cam, &vp, f->px, &g);
}

/* Rows [y0, y1) of a and b identical, pixels and G-buffer. */
static int rows_equal(const frame *a, const frame *b, int y0, int y1) {
    size_t o = (size_t)y0 * (size_t)a->w, n = (size_t)(y1 - y0) * (size_t)a->w;
    return memcmp(a->px + o, b->px + o, n * 4) == 0 &&
           memcmp(a->id + o, b->id + o, n * 4) == 0 &&
           memcmp(a->depth + o, b->depth + o, n * 4) == 0 &&
           memcmp(a->normal + 3 * o, b->normal + 3 * o, n * 12) == 0;
}

static void write_ppm(const frame *f, const char *name) {
    const char *dir = getenv("OUT");
    if (!dir || !dir[0]) return;
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *fp = fopen(path, "wb");
    if (!fp) return;
    fprintf(fp, "P6\n%d %d\n255\n", f->w, f->h);
    for (int i = 0; i < f->w * f->h; i++) {
        uint32_t p = f->px[i];
        uint8_t rgb[3] = { (uint8_t)(p >> 16), (uint8_t)(p >> 8), (uint8_t)p };
        fwrite(rgb, 1, 3, fp);
    }
    fclose(fp);
}

/* Every band of the last multi frame matches the renderer that drew it. */
static int bands_match(rt_renderer *m, const frame *got, const frame *const *refs) {
    rt_multi_stats st;
    rt_multi_get_stats(m, &st);
    for (int i = 0; i < st.workers; i++)
        if (!rows_equal(got, refs[i], st.w[i].y0, st.w[i].y1)) {
            printf("        band %d (%s, rows %d-%d) differs\n", i, st.w[i].name,
                   st.w[i].y0, st.w[i].y1);
            return 0;
        }
    return 1;
}

/* Largest per-channel difference between two ARGB pixels. */
static int px_diff(uint32_t a, uint32_t b) {
    int d = 0;
    for (int c = 0; c < 24; c += 8) {
        int x = (int)(a >> c & 255), y = (int)(b >> c & 255);
        if (abs(x - y) > d) d = abs(x - y);
    }
    return d;
}

/* Share of pixels within 8/255 of each other. */
static double close_share(const frame *a, const frame *b) {
    int n = 0;
    for (int i = 0; i < a->w * a->h; i++) n += px_diff(a->px[i], b->px[i]) <= 8;
    return (double)n / (a->w * a->h);
}

int main(void) {
    if (make_context() != 0) return 2;
    rt_renderer *gl = rt_renderer_create(RT_BACKEND_OPENGL);
    if (!gl) { fprintf(stderr, "OpenGL backend failed to start\n"); return 2; }
    rt_renderer *cpu = rt_cpu_renderer_create_threads(0);
    scene_camera *cam = camera();
    enum { W = 160, H = 120 };
    frame cpu_full, gl_full, band, got;
    frame_init(&cpu_full, W, H); frame_init(&gl_full, W, H);
    frame_init(&band, W, H);     frame_init(&got, W, H);

    printf("OpenGL bands:\n");
    scene *s = spheres_scene();
    render(gl, s, cam, &gl_full);
    render(cpu, s, cam, &cpu_full);
    frame_fill(&band, 0xDEADBEEFu);
    rt_gbuffer g = { band.id, band.depth, band.normal };
    rt_viewport vp = { W, H, (float)M_PI / 3.0f };
    rt_renderer_render_band(gl, s, cam, &vp, band.px, &g, 17, 53, 0);
    CHECK(rows_equal(&band, &gl_full, 17, 53), "band rows 17-53 equal a full OpenGL frame");
    int untouched = 1;
    for (int i = 0; i < W * H; i++) {
        int y = i / W;
        if ((y < 17 || y >= 53) && (band.px[i] != 0xDEADBEEFu || band.id[i] != 0xDEADBEEFu))
            untouched = 0;
    }
    CHECK(untouched, "rows outside the band untouched");

    /* Same scene, two very different implementations: nearly the same
     * picture, not necessarily bit for bit. */
    int same_id = 0, close_px = 0;
    for (int i = 0; i < W * H; i++) {
        same_id += cpu_full.id[i] == gl_full.id[i];
        int d = 0;
        for (int c = 0; c < 24; c += 8) {
            int a = (int)(cpu_full.px[i] >> c & 255), b = (int)(gl_full.px[i] >> c & 255);
            if (abs(a - b) > d) d = abs(a - b);
        }
        close_px += d <= 8;
    }
    CHECK(same_id > W * H * 95 / 100, "CPU and OpenGL agree on %.1f%% of object ids",
          100.0 * same_id / (W * H));
    printf("        pixels within 8/255: %.1f%%\n", 100.0 * close_px / (W * H));

    printf("CPU + OpenGL multi:\n");
    rt_renderer *workers[2] = { cpu, gl };
    rt_renderer *m = rt_multi_create_with(workers, 2);
    CHECK(m != NULL, "created %s", m ? rt_renderer_name(m) : "(null)");
    const frame *refs[2] = { &cpu_full, &gl_full };
    int all_ok = 1;
    for (int f = 0; f < 20; f++) {
        render(m, s, cam, &got);
        all_ok &= bands_match(m, &got, refs);
    }
    CHECK(all_ok, "20 frames: every band matches the renderer that drew it");
    rt_multi_stats st;
    rt_multi_get_stats(m, &st);
    for (int i = 0; i < st.workers; i++)
        printf("        %-8s rows %3d-%3d  %6.2f ms  next share %.0f%%\n", st.w[i].name,
               st.w[i].y0, st.w[i].y1, st.w[i].ms, 100 * st.w[i].share);
    printf("        frame %.2f ms\n", st.frame_ms);
    write_ppm(&cpu_full, "cpu.ppm");
    write_ppm(&gl_full, "gl.ppm");
    write_ppm(&got, "multi.ppm");
    scene_destroy(s);

    printf("Skinned mesh, CPU + OpenGL:\n");
    s = skinned_scene();
    all_ok = 1;
    for (int f = 0; f < 6; f++) {
        s->nodes[2].transform.rotation = (vector){ 0, 0, 0.3f * (float)f };
        render(cpu, s, cam, &cpu_full);
        render(gl, s, cam, &gl_full);
        render(m, s, cam, &got);
        all_ok &= bands_match(m, &got, refs);
    }
    CHECK(all_ok, "6 poses: every band matches (OpenGL band reuses the shared skinning)");
    scene_destroy(s);

    printf("Shadows, CPU vs OpenGL:\n");
    {
        frame cpu_sh, gl_sh, gl_plain;
        frame_init(&cpu_sh, W, H); frame_init(&gl_sh, W, H); frame_init(&gl_plain, W, H);
        s = spheres_scene();
        render(gl, s, cam, &gl_plain);
        render(cpu, s, cam, &cpu_full);
        render(gl, s, cam, &gl_full);
        double plain_close = close_share(&cpu_full, &gl_full);
        for (int i = 0; i < s->light_count; i++) s->lights[i].casts_shadows = 1;
        render(cpu, s, cam, &cpu_sh);
        render(gl, s, cam, &gl_sh);
        int darker_cpu = 0, darker_gl = 0;
        for (int i = 0; i < W * H; i++) {
            darker_cpu += px_diff(cpu_sh.px[i], cpu_full.px[i]) > 20;
            darker_gl  += px_diff(gl_sh.px[i], gl_plain.px[i]) > 20;
        }
        CHECK(darker_gl > W * H / 100, "OpenGL draws shadows (%.1f%% of pixels darker; CPU %.1f%%)",
              100.0 * darker_gl / (W * H), 100.0 * darker_cpu / (W * H));
        double sh_close = close_share(&cpu_sh, &gl_sh);
        CHECK(sh_close >= plain_close - 0.01,
              "CPU and OpenGL shadows agree: %.1f%% of pixels within 8/255 (%.1f%% unshadowed)",
              100.0 * sh_close, 100.0 * plain_close);
        write_ppm(&cpu_sh, "cpu_shadows.ppm");
        write_ppm(&gl_sh, "gl_shadows.ppm");

        /* Nothing that blocks: exactly the unshadowed picture. */
        for (int i = 0; i < s->sphere_count; i++) {
            scene_material mm = s->materials[s->spheres[i].material];
            mm.no_shadow = 1;
            s->spheres[i].material = scene_add_material(s, mm);
        }
        render(gl, s, cam, &gl_sh);
        CHECK(memcmp(gl_sh.px, gl_plain.px, sizeof(uint32_t) * W * H) == 0,
              "no_shadow spheres: OpenGL frame identical to the unshadowed one");
        scene_destroy(s);

        /* The any-hit BVH walk agrees with the linear scan. */
        s = spheres_scene();
        for (int i = 0; i < s->light_count; i++) s->lights[i].casts_shadows = 1;
        render(gl, s, cam, &gl_sh);
        setenv("RT_GPU_BVH", "0", 1);
        rt_renderer *gl_lin = rt_renderer_create(RT_BACKEND_OPENGL);
        unsetenv("RT_GPU_BVH");
        if (gl_lin) {
            render(gl_lin, s, cam, &gl_plain);
            CHECK(memcmp(gl_sh.px, gl_plain.px, sizeof(uint32_t) * W * H) == 0,
                  "shadows with the GPU scene BVH identical to the linear scan");
            rt_renderer_destroy(gl_lin);
        }
        scene_destroy(s);
        frame_free(&cpu_sh); frame_free(&gl_sh); frame_free(&gl_plain);
    }

    printf("Ripples, CPU vs OpenGL:\n");
    {
        /* Make the floor plane a rippled half-mirror: OpenGL must move
         * the reflections like the CPU does, and strength 0 must leave
         * the frame untouched. */
        frame cpu_r, gl_r, gl_plain;
        frame_init(&cpu_r, W, H); frame_init(&gl_r, W, H); frame_init(&gl_plain, W, H);
        s = spheres_scene();
        int floor_mat = s->plane_count > 0 ? s->planes[0].material : -1;
        CHECK(floor_mat >= 0, "test scene has a floor plane");
        if (floor_mat >= 0) {
            scene_material fm = s->materials[floor_mat];
            fm.reflectivity = 0.45f;
            fm.bump.kind = SCENE_BUMP_RIPPLES;
            fm.bump.scale = 1.5f;
            fm.bump.time = 0.8f;
            s->planes[0].material = scene_add_material(s, fm);   /* strength 0 */
            render(gl, s, cam, &gl_plain);
            render(cpu, s, cam, &cpu_full);
            double plain_close = close_share(&cpu_full, &gl_plain);
            fm.bump.strength = 0.15f;
            s->planes[0].material = scene_add_material(s, fm);
            render(cpu, s, cam, &cpu_r);
            render(gl, s, cam, &gl_r);
            int moved = 0;
            for (int i = 0; i < W * H; i++) moved += px_diff(gl_r.px[i], gl_plain.px[i]) > 12;
            CHECK(moved > W * H / 50, "OpenGL ripples move the reflections (%.1f%% of pixels)",
                  100.0 * moved / (W * H));
            double r_close = close_share(&cpu_r, &gl_r);
            CHECK(r_close >= plain_close - 0.02,
                  "CPU and OpenGL ripples agree: %.1f%% of pixels within 8/255 (%.1f%% flat)",
                  100.0 * r_close, 100.0 * plain_close);
            write_ppm(&cpu_r, "cpu_ripples.ppm");
            write_ppm(&gl_r, "gl_ripples.ppm");
        }
        scene_destroy(s);
        frame_free(&cpu_r); frame_free(&gl_r); frame_free(&gl_plain);
    }

    rt_renderer_destroy(m);
    rt_renderer_destroy(gl);
    rt_renderer_destroy(cpu);
    scene_camera_destroy(cam);
    frame_free(&cpu_full); frame_free(&gl_full); frame_free(&band); frame_free(&got);
    printf(failures ? "%d check(s) failed\n" : "all checks passed\n", failures);
    return failures ? 1 : 0;
}
