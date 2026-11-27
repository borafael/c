/*
 * rtsplit: render an animated test scene with a multi-renderer worker
 * spec, headless, and report how the frame was split. For trying remote
 * workers from a terminal and for the Docker network tests.
 *
 *   rtsplit --spec cpu,remote:192.168.1.20 --size 640x360 --frames 200
 *   rtsplit --spec remote:auto --verify      # compare to a local render
 *
 * Every --every frames it prints one line:
 *
 *   frame 40     12.3 ms CPU 61% 8.1 ms | attic (CPU x3) 39% 11.9 ms
 *
 * --verify renders each frame locally too and counts pixels that
 * differ (exits 1 if any did). Remote and local results are identical
 * between machines running the same build on the same CPU architecture;
 * other pairs can differ in the last bit of some floats.
 * --gbuffer also asks for the G-buffer (and checks it with --verify).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "matrix.h"
#include "mesh.h"
#include "net_socket.h"
#include "renderer.h"
#include "scene.h"
#include "viewport.h"

rt_renderer *rt_cpu_renderer_create_threads(int threads);

#include "../tests/test_scenes.h"

static uint32_t tex[128 * 128];

/* Spheres, a textured BVH mesh and a bending skinned strip. */
static scene *make_scene(void) {
    scene *s = skinned_scene();
    for (int i = 0; i < 128 * 128; i++) {
        int x = i % 128, y = i / 128;
        tex[i] = 0xFF000000u | (uint32_t)(((x ^ y) & 16) ? 0xE0C080 : 0x305070);
    }
    int ti = scene_add_texture(s, (scene_texture){tex, 128, 128});
    scene_material tm = scene_material_default();
    tm.tex_kind = SCENE_TEX_IMAGE;
    tm.tex_index = ti;
    tm.tex_scale = 2;
    int tmat = scene_add_material(s, tm);
    for (int i = 0; i < 30; i++) {
        scene_material m = scene_material_default();
        m.albedo = (scene_color){(uint8_t)(i * 37), (uint8_t)(255 - i * 5), (uint8_t)(i * 11)};
        m.reflectivity = (i % 4 == 0) ? 0.5f : 0.0f;
        float a = (float)i * 0.7f;
        scene_add_sphere(s, (scene_sphere){
            .center = {cosf(a) * (2.5f + i * 0.1f), 0.4f + (i % 5) * 0.4f, sinf(a) * (2.5f + i * 0.1f)},
            .radius = 0.25f + (i % 3) * 0.12f,
            .material = (i % 7 == 0) ? tmat : scene_add_material(s, m)});
    }
    enum { N = 24 };
    scene_vertex *v = calloc((N + 1) * (N + 1), sizeof *v);
    uint32_t *idx = calloc(N * N * 6, sizeof *idx);
    for (int z = 0; z <= N; z++)
        for (int x = 0; x <= N; x++) {
            float fx = (float)x / N, fz = (float)z / N;
            v[z * (N + 1) + x] = (scene_vertex){
                .position = {-4 + 8 * fx, 0.05f + 0.3f * sinf(9 * fx) * cosf(7 * fz), -6 + 3 * fz},
                .normal = {0, 1, 0}, .u = fx, .v = fz};
        }
    for (int z = 0; z < N; z++)
        for (int x = 0; x < N; x++) {
            uint32_t a = (uint32_t)(z * (N + 1) + x), b = a + 1, c = a + N + 1, d = c + 1;
            uint32_t *t = idx + 6 * (z * N + x);
            t[0] = a; t[1] = c; t[2] = b; t[3] = b; t[4] = c; t[5] = d;
        }
    scene_mesh mesh;
    memset(&mesh, 0, sizeof mesh);
    mesh.vertices = v;
    mesh.vertex_count = (N + 1) * (N + 1);
    mesh.indices = idx;
    mesh.index_count = N * N * 6;
    mesh.material_index = tmat;
    mesh.skin_index = -1;
    scene_mesh_compute_bounds(&mesh);
    int mi = scene_add_mesh(s, mesh);
    rt_mesh_build_bvh(&s->meshes[mi]);
    return s;
}

static void usage(void) {
    fprintf(stderr,
        "usage: rtsplit [--spec SPEC] [--size WxH] [--frames N] [--every N]\n"
        "               [--verify] [--gbuffer]\n"
        "SPEC is a multi-renderer worker list, e.g. cpu,remote:HOST (default\n"
        "$RT_MULTI or cpu,opengl).\n");
}

int main(int argc, char **argv) {
    const char *spec = NULL;
    int w = 640, h = 360, frames = 100, every = 10, verify = 0, want_gbuf = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--spec") && v) { spec = v; i++; }
        else if (!strcmp(a, "--size") && v) {
            if (sscanf(v, "%dx%d", &w, &h) != 2 || w <= 0 || h <= 0) { usage(); return 2; }
            i++;
        }
        else if (!strcmp(a, "--frames") && v) { frames = atoi(v); i++; }
        else if (!strcmp(a, "--every") && v) { every = atoi(v); i++; }
        else if (!strcmp(a, "--verify")) verify = 1;
        else if (!strcmp(a, "--gbuffer")) want_gbuf = 1;
        else { usage(); return 2; }
    }
    if (every < 1) every = 1;

    rt_renderer *m = rt_multi_create(spec);
    if (!m) { fprintf(stderr, "rtsplit: no workers\n"); return 1; }
    rt_renderer *ref = verify ? rt_cpu_renderer_create_threads(0) : NULL;
    printf("%s, %dx%d\n", rt_renderer_name(m), w, h);

    size_t n = (size_t)w * (size_t)h;
    uint32_t *px = calloc(n, 4), *rpx = verify ? calloc(n, 4) : NULL;
    rt_gbuffer g = {0}, rg = {0};
    if (want_gbuf) {
        g = (rt_gbuffer){calloc(n, 4), calloc(n, 4), calloc(n, 12)};
        if (verify) rg = (rt_gbuffer){calloc(n, 4), calloc(n, 4), calloc(n, 12)};
    }
    scene *s = make_scene();
    scene_camera *cam = scene_camera_create((vector){0, 0, 0}, (vector){0, 0, 1});
    rt_viewport vp = {w, h, (float)M_PI / 3.0f};

    long long bad_total = 0;
    double ms_total = 0;
    for (int f = 0; f < frames; f++) {
        float t = (float)f / 30.0f;
        s->nodes[2].transform.rotation = (vector){0, 0, 0.8f * sinf(2 * t)};
        vector eye = {7 * cosf(0.3f * t), 3.0f, 7 * sinf(0.3f * t)}, at = {0, 1, 0};
        scene_camera_place(cam, eye, vector_normalize(vector_sub(at, eye)));

        uint64_t t0 = net_time_us();
        rt_renderer_render(m, s, cam, &vp, px, want_gbuf ? &g : NULL);
        double ms = (double)(net_time_us() - t0) / 1000.0;
        ms_total += ms;

        long long bad = 0;
        if (verify) {
            rt_renderer_render(ref, s, cam, &vp, rpx, want_gbuf ? &rg : NULL);
            for (size_t i = 0; i < n; i++) {
                int d = px[i] != rpx[i];
                if (want_gbuf)
                    d |= g.object_id[i] != rg.object_id[i] || g.depth[i] != rg.depth[i] ||
                         memcmp(g.normal + 3 * i, rg.normal + 3 * i, 12) != 0;
                bad += d;
            }
            bad_total += bad;
        }

        if (f % every == 0 || f == frames - 1) {
            rt_multi_stats st;
            rt_multi_get_stats(m, &st);
            printf("frame %-4d %6.1f ms ", f, ms);
            for (int i = 0; i < st.workers; i++) {
                printf("%s %s %d%% %.1f ms", i ? " |" : "", st.w[i].name,
                       (int)(100.0f * (float)(st.w[i].y1 - st.w[i].y0) / (float)h + 0.5f),
                       st.w[i].ms);
                if (st.w[i].dead) printf(" (gone)");
            }
            if (verify) printf("  diff %lld", bad);
            printf("\n");
            fflush(stdout);
        }
    }
    printf("average %.1f ms/frame over %d frames", ms_total / frames, frames);
    if (verify) printf(", %lld differing pixels in total", bad_total);
    printf("\n");

    scene_camera_destroy(cam);
    scene_destroy(s);
    rt_renderer_destroy(m);
    rt_renderer_destroy(ref);
    free(px); free(rpx);
    free(g.object_id); free(g.depth); free(g.normal);
    free(rg.object_id); free(rg.depth); free(rg.normal);
    return verify && bad_total ? 1 : 0;
}
