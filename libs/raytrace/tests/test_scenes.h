#ifndef RT_TEST_SCENES_H
#define RT_TEST_SCENES_H

/* Small scenes shared by the split-frame tests (check_multi.c and the
 * OpenGL check run by docker/gl-test.sh). Header-only: each test is one
 * translation unit. */

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "matrix.h"
#include "scene.h"

static inline void add_basics(scene *s) {
    scene_set_background(s, (scene_color){20, 30, 50}, -1);
    scene_set_ambient(s, 0.3f);
    scene_add_light(s, (scene_light){.direction = {0.4f, 0.8f, 0.3f}, .intensity = 0.8f});
    scene_material floor = scene_material_default();
    floor.tex.kind = SCENE_TEX_CHECKER;
    floor.tex.scale = 0.5f;
    floor.tex.color2 = (scene_color){40, 40, 40};
    scene_add_plane(s, (scene_plane){.normal = {0, 1, 0}, .point = {0, 0, 0},
                                     .material = scene_add_material(s, floor)});
}

static inline scene *spheres_scene(void) {
    scene *s = scene_create();
    add_basics(s);
    for (int i = 0; i < 40; i++) {
        scene_material m = scene_material_default();
        m.albedo = (scene_color){(uint8_t)(i * 37), (uint8_t)(255 - i * 5), (uint8_t)(i * 11)};
        m.reflectivity = (i % 4 == 0) ? 0.6f : 0.0f;
        float a = (float)i * 0.7f;
        scene_add_sphere(s, (scene_sphere){.center = {cosf(a) * (2 + i * 0.1f), 0.5f + (i % 5) * 0.4f,
                                                      sinf(a) * (2 + i * 0.1f)},
                                           .radius = 0.3f + (i % 3) * 0.15f,
                                           .material = scene_add_material(s, m)});
    }
    return s;
}

/* A vertical strip of quads skinned to two bones: bone 2 bends the top
 * half. Changing its rotation per frame moves the vertices. */
enum { SEG = 12 };
static inline scene *skinned_scene(void) {
    scene *s = scene_create();
    add_basics(s);
    int nv = (SEG + 1) * 2;
    scene_vertex *v = calloc((size_t)nv, sizeof *v);
    uint32_t *idx = calloc((size_t)SEG * 6, sizeof *idx);
    for (int i = 0; i <= SEG; i++) {
        float y = 2.0f * (float)i / SEG;
        v[2 * i]     = (scene_vertex){.position = {-0.4f, y, 0}, .normal = {0, 0, 1}};
        v[2 * i + 1] = (scene_vertex){.position = { 0.4f, y, 0}, .normal = {0, 0, 1}};
    }
    for (int i = 0; i < SEG; i++) {
        uint32_t a = (uint32_t)(2 * i), b = a + 1, c = a + 2, d = a + 3;
        uint32_t *t = idx + 6 * i;
        t[0] = a; t[1] = b; t[2] = c; t[3] = b; t[4] = d; t[5] = c;
    }
    scene_material m = scene_material_default();
    m.albedo = (scene_color){200, 80, 60};
    /* The skin goes in first: scene_add_mesh only keeps a skin_index
     * that names an existing skin (the FBX loader does the same). */
    scene_skin skin;
    memset(&skin, 0, sizeof skin);
    skin.bone_count = 2;
    skin.bones = calloc(2, sizeof *skin.bones);
    skin.bones[0] = (scene_skin_bone){.bone_node_index = 1, .bind_inv = mat4_identity()};
    skin.bones[1] = (scene_skin_bone){.bone_node_index = 2,
                                      .bind_inv = mat4_translate((vector){0, -1, 0})};
    skin.vertex_count = nv;
    skin.influences = calloc((size_t)nv, sizeof *skin.influences);
    skin.rest_positions = calloc((size_t)nv, sizeof *skin.rest_positions);
    skin.rest_normals = calloc((size_t)nv, sizeof *skin.rest_normals);
    for (int k = 0; k < nv; k++) {
        float t = v[k].position.y / 2.0f;              /* 0 at the base, 1 at the top */
        skin.influences[k] = (scene_skin_vertex){.bone = {0, 1, -1, -1},
                                                 .weight = {1 - t, t, 0, 0}};
        skin.rest_positions[k] = v[k].position;
        skin.rest_normals[k] = v[k].normal;
    }
    skin.owning_node_index = 0;
    scene_add_skin(s, skin);
    scene_mesh mesh;
    memset(&mesh, 0, sizeof mesh);
    mesh.vertices = v;
    mesh.vertex_count = nv;
    mesh.indices = idx;
    mesh.index_count = SEG * 6;
    mesh.material_index = scene_add_material(s, m);
    mesh.skin_index = 0;
    scene_mesh_compute_bounds(&mesh);
    int mi = scene_add_mesh(s, mesh);

    /* Node 0 carries the mesh; node 1 is the root bone, node 2 the
     * bending bone one unit up. */
    scene_node owner = {.transform = scene_transform_identity(), .mesh_index = mi, .parent_index = -1};
    scene_node root  = {.transform = scene_transform_identity(), .mesh_index = -1, .parent_index = -1};
    scene_node bend  = {.transform = scene_transform_identity(), .mesh_index = -1, .parent_index = 1};
    bend.transform.position = (vector){0, 1, 0};
    scene_add_node(s, owner);
    scene_add_node(s, root);
    scene_add_node(s, bend);

    return s;
}

static inline scene_camera *camera(void) {
    vector eye = {6, 3.5f, 7}, at = {0, 1, 0};
    return scene_camera_create(eye, vector_normalize(vector_sub(at, eye)));
}

#endif /* RT_TEST_SCENES_H */
