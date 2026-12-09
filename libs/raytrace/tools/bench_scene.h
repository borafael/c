#ifndef RT_BENCH_SCENE_H
#define RT_BENCH_SCENE_H

/* The animated test scene shared by rtsplit and apps/rtbench: thirty
 * spheres (some reflective, some textured), a 24x24 BVH grid mesh with a
 * 128x128 texture and a bending skinned strip, under an orbiting camera.
 * Header-only, like tests/test_scenes.h which it builds on. */

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "matrix.h"
#include "mesh.h"
#include "scene.h"

#include "../tests/test_scenes.h"

static inline scene *bench_scene_create(void) {
    static uint32_t tex[128 * 128];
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

/* Pose frame f (30 per second of animation): bend the strip, orbit the
 * camera. */
static inline void bench_scene_animate(scene *s, scene_camera *cam, int f) {
    float t = (float)f / 30.0f;
    s->nodes[2].transform.rotation = (vector){0, 0, 0.8f * sinf(2 * t)};
    vector eye = {7 * cosf(0.3f * t), 3.0f, 7 * sinf(0.3f * t)}, at = {0, 1, 0};
    scene_camera_place(cam, eye, vector_normalize(vector_sub(at, eye)));
}

#endif
