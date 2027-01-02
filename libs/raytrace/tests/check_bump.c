/* Bump (scene_material.bump, CPU backend), kind RIPPLES: a reflective
 * sea plane reflecting a checkered wall. Off (strength 0 or kind NONE)
 * is exactly the flat picture whatever the other fields say; on, the
 * reflections move and change over time, while the surface itself stays
 * flat (the G-buffer still sees the plane's normal and the same
 * objects). A bumped portal bends the view through it instead. */

#include <check.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "renderer.h"
#include "scene.h"
#include "viewport.h"

#define W 96
#define H 64

typedef struct {
    uint32_t px[W * H];
    uint32_t id[W * H];
    float    depth[W * H];
    float    normal[W * H * 3];
} frame;

static frame A, B;

/* Sea at y = 0 (material 0 = the sea), a checkered wall 40 m ahead. */
static int checker = 1;   /* the wall: checkered, or plain bright */

static scene *build(float strength, float scale, float time) {
    scene *s = scene_create();
    scene_set_ambient(s, 0.4f);
    scene_set_background(s, (scene_color){150, 190, 230}, -1);
    scene_add_light(s, (scene_light){.direction = vector_normalize((vector){0.3f, 1, -0.5f}),
                                     .intensity = 0.6f});
    scene_material sea = scene_material_default();
    sea.albedo = (scene_color){20, 80, 110};
    /* Under the G-buffer's mirror threshold (0.5), so the G-buffer
     * records the sea itself rather than what it reflects. */
    sea.reflectivity = 0.45f;
    sea.bump.kind = SCENE_BUMP_RIPPLES;
    sea.bump.strength = strength;
    sea.bump.scale = scale;
    sea.bump.time = time;
    int ms = scene_add_material(s, sea);
    scene_material wall = scene_material_default();
    wall.albedo = (scene_color){240, 240, 240};
    wall.tex.color2 = (scene_color){30, 30, 30};
    wall.tex.kind = checker ? SCENE_TEX_CHECKER : SCENE_TEX_NONE;
    wall.tex.scale = 2.0f;
    int mw = scene_add_material(s, wall);
    scene_add_plane(s, (scene_plane){.normal = {0, 1, 0}, .point = {0, 0, 0}, .material = ms});
    scene_add_box(s, scene_box_aabb((vector){-60, 0, 40}, (vector){60, 30, 42}, mw));
    return s;
}

static void render(const scene *s, frame *f) {
    setenv("RT_CPU_THREADS", "2", 1);
    rt_renderer *r = rt_renderer_create(RT_BACKEND_CPU);
    ck_assert_ptr_nonnull(r);
    vector eye = {0, 3, 0};
    scene_camera *cam = scene_camera_create(eye, vector_normalize((vector){0, -0.12f, 1}));
    rt_viewport vp = {W, H, (float)M_PI / 3.0f};
    rt_gbuffer g = {f->id, f->depth, f->normal};
    rt_renderer_render(r, s, cam, &vp, f->px, &g);
    scene_camera_destroy(cam);
    rt_renderer_destroy(r);
}

static int px_diff(uint32_t a, uint32_t b) {
    int d = 0;
    for (int c = 0; c < 24; c += 8) {
        int x = (int)(a >> c & 255), y = (int)(b >> c & 255);
        if (abs(x - y) > d) d = abs(x - y);
    }
    return d;
}

/* Sea pixels (object id of plane 0) that differ by more than 12/255. */
static int sea_changed(const frame *a, const frame *b, int *sea) {
    uint32_t sea_id = (uint32_t)RT_OBJ_KIND_PLANE << 24;
    int n = 0;
    *sea = 0;
    for (int i = 0; i < W * H; i++) {
        if (a->id[i] != sea_id) continue;
        (*sea)++;
        n += px_diff(a->px[i], b->px[i]) > 12;
    }
    return n;
}

START_TEST(test_off_is_identical) {
    scene *flat = build(0, 1, 0);
    scene *off = build(0, 3.5f, 9.0f);   /* strength 0: the rest is ignored */
    render(flat, &A);
    render(off, &B);
    ck_assert(memcmp(A.px, B.px, sizeof A.px) == 0);
    ck_assert(memcmp(A.normal, B.normal, sizeof A.normal) == 0);
    scene_destroy(flat);
    scene_destroy(off);
}
END_TEST

START_TEST(test_kind_none_is_off) {
    scene *flat = build(0, 1, 0);
    scene *none = build(0.2f, 3.0f, 1.0f);
    none->materials[0].bump.kind = SCENE_BUMP_NONE;
    render(flat, &A);
    render(none, &B);
    ck_assert(memcmp(A.px, B.px, sizeof A.px) == 0);
    scene_destroy(flat);
    scene_destroy(none);
}
END_TEST

START_TEST(test_on_moves_reflections) {
    scene *flat = build(0, 1, 0);
    scene *on = build(0.15f, 3.0f, 0);
    render(flat, &A);
    render(on, &B);
    int sea, changed = sea_changed(&A, &B, &sea);
    ck_assert_int_gt(sea, W * H / 4);
    ck_assert_int_gt(changed, sea / 10);
    scene_destroy(flat);
    scene_destroy(on);
}
END_TEST

START_TEST(test_animates) {
    scene *t0 = build(0.15f, 3.0f, 0.0f);
    scene *t1 = build(0.15f, 3.0f, 0.4f);
    render(t0, &A);
    render(t1, &B);
    int sea, changed = sea_changed(&A, &B, &sea);
    ck_assert_int_gt(changed, sea / 10);
    scene_destroy(t0);
    scene_destroy(t1);
}
END_TEST

/* The geometry doesn't move: same objects, same depth, same normals. */
START_TEST(test_surface_stays_flat) {
    scene *flat = build(0, 1, 0);
    scene *on = build(0.2f, 3.0f, 1.3f);
    render(flat, &A);
    render(on, &B);
    ck_assert(memcmp(A.id, B.id, sizeof A.id) == 0);
    ck_assert(memcmp(A.depth, B.depth, sizeof A.depth) == 0);
    ck_assert(memcmp(A.normal, B.normal, sizeof A.normal) == 0);
    scene_destroy(flat);
    scene_destroy(on);
}
END_TEST

/* Strong ripples seen at a grazing angle: a bounce must never be sent
 * into the sea, which would show the dark sea albedo (or black) where
 * the flat sea shows bright sky and wall. The darkest sea pixel stays
 * near the flat picture's darkest. */
START_TEST(test_no_bounce_into_the_sea) {
    checker = 0;
    scene *flat = build(0, 1, 0);
    scene *on = build(0.35f, 2.0f, 0.7f);
    render(flat, &A);
    render(on, &B);
    uint32_t sea_id = (uint32_t)RT_OBJ_KIND_PLANE << 24;
    int min_a = 255, min_b = 255;
    for (int i = 0; i < W * H; i++) {
        if (A.id[i] != sea_id) continue;
        int ga = (int)(A.px[i] >> 8 & 255), gb = (int)(B.px[i] >> 8 & 255);
        if (ga < min_a) min_a = ga;
        if (gb < min_b) min_b = gb;
    }
    ck_assert_int_ge(min_b, min_a - 20);
    checker = 1;
    scene_destroy(flat);
    scene_destroy(on);
}
END_TEST

/* A disc portal filling the middle of the view, its exit looking at a
 * checkered wall far away. Bumped, the wall seen through it wobbles;
 * pixels around the portal are untouched. */
static scene *portal_scene(float strength) {
    scene *s = scene_create();
    scene_set_ambient(s, 0.5f);
    scene_set_background(s, (scene_color){150, 190, 230}, -1);
    scene_add_light(s, (scene_light){.direction = vector_normalize((vector){0.3f, 1, -0.5f}),
                                     .intensity = 0.5f});
    int portal = scene_add_portal(s, (scene_portal){
        .kind = SCENE_PORTAL_FIXED,
        .target_position = {0, 3, 200}, .target_normal = {0, 0, 1}});
    scene_material pm = scene_material_default();
    pm.portal_index = portal;
    pm.bump = (scene_bump){SCENE_BUMP_RIPPLES, strength, 1.5f, 0.3f};
    int mp = scene_add_material(s, pm);
    scene_material wall = scene_material_default();
    wall.albedo = (scene_color){240, 240, 240};
    wall.tex = (scene_tex){SCENE_TEX_CHECKER, {30, 30, 30}, 1.0f, 0};
    int mw = scene_add_material(s, wall);
    scene_add_disc(s, (scene_disc){.center = {0, 3, 10}, .normal = {0, 0, -1},
                                   .radius = 3.0f, .material = mp});
    scene_add_box(s, scene_box_aabb((vector){-60, -30, 230}, (vector){60, 40, 232}, mw));
    return s;
}

static void render_level(const scene *s, frame *f) {
    setenv("RT_CPU_THREADS", "2", 1);
    rt_renderer *r = rt_renderer_create(RT_BACKEND_CPU);
    ck_assert_ptr_nonnull(r);
    scene_camera *cam = scene_camera_create((vector){0, 3, 0}, (vector){0, 0, 1});
    rt_viewport vp = {W, H, (float)M_PI / 3.0f};
    rt_gbuffer g = {f->id, f->depth, f->normal};
    rt_renderer_render(r, s, cam, &vp, f->px, &g);
    scene_camera_destroy(cam);
    rt_renderer_destroy(r);
}

START_TEST(test_bumped_portal_bends_the_view) {
    scene *plain = portal_scene(0);
    scene *bumped = portal_scene(0.15f);
    render_level(plain, &A);
    render_level(bumped, &B);
    uint32_t wall_id = (uint32_t)RT_OBJ_KIND_BOX << 24;
    int seen = 0, changed = 0, outside_changed = 0;
    for (int i = 0; i < W * H; i++) {
        int d = px_diff(A.px[i], B.px[i]) > 12;
        if (A.id[i] == wall_id) { seen++; changed += d; }
        else outside_changed += d;
    }
    ck_assert_int_gt(seen, W * H / 8);       /* the wall shows through */
    ck_assert_int_gt(changed, seen / 5);     /* and wobbles */
    ck_assert_int_eq(outside_changed, 0);    /* the sky around is untouched */
    scene_destroy(plain);
    scene_destroy(bumped);
}
END_TEST

int main(void) {
    Suite *su = suite_create("bump");
    TCase *tc = tcase_create("core");
    tcase_add_test(tc, test_off_is_identical);
    tcase_add_test(tc, test_kind_none_is_off);
    tcase_add_test(tc, test_on_moves_reflections);
    tcase_add_test(tc, test_animates);
    tcase_add_test(tc, test_surface_stays_flat);
    tcase_add_test(tc, test_no_bounce_into_the_sea);
    tcase_add_test(tc, test_bumped_portal_bends_the_view);
    suite_add_tcase(su, tc);
    SRunner *sr = srunner_create(su);
    srunner_run_all(sr, CK_NORMAL);
    int failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
