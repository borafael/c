/* Shadow rays (scene_light.casts_shadows, CPU backend): a sphere over a
 * floor, lit at 45 degrees, seen from straight above where its shadow
 * should fall. Off by default (no rays, plain n·l); on, the shadowed spot
 * keeps only the ambient term; no_shadow materials don't block; surfaces
 * facing the light aren't shadowed by themselves (no acne). */

#include <check.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "renderer.h"
#include "scene.h"
#include "viewport.h"

#define W 64
#define H 48

#define ALBEDO   200
#define AMBIENT  0.3f
#define SUN      0.6f

static uint32_t px[W * H];

/* Floor + a sphere of radius 1 at height 2; light from +x+y at 45 degrees,
 * so the sphere's shadow centre lands on the floor at x = -2. */
static scene *build(int casts, int sphere_no_shadow) {
    scene *s = scene_create();
    scene_set_ambient(s, AMBIENT);
    scene_set_background(s, (scene_color){0, 0, 0}, -1);
    scene_add_light(s, (scene_light){.direction = vector_normalize((vector){1, 1, 0}),
                                     .intensity = SUN, .casts_shadows = casts});
    scene_material floor = scene_material_default();
    floor.albedo = (scene_color){ALBEDO, ALBEDO, ALBEDO};
    int mf = scene_add_material(s, floor);
    scene_material ball = scene_material_default();
    ball.albedo = (scene_color){ALBEDO, ALBEDO, ALBEDO};
    ball.no_shadow = sphere_no_shadow;
    int mb = scene_add_material(s, ball);
    scene_add_plane(s, (scene_plane){.normal = {0, 1, 0}, .point = {0, 0, 0}, .material = mf});
    scene_add_sphere(s, (scene_sphere){.center = {0, 2, 0}, .radius = 1.0f, .material = mb});
    return s;
}

/* Green channel of the centre pixel, looking straight down at `at`. */
static int look_down(const scene *s, vector at, int use_bvh) {
    setenv("RT_CPU_BVH", use_bvh ? "1" : "0", 1);
    setenv("RT_CPU_THREADS", "2", 1);
    rt_renderer *r = rt_renderer_create(RT_BACKEND_CPU);
    ck_assert_ptr_nonnull(r);
    vector eye = {at.x, at.y + 8.0f, at.z - 0.001f};
    scene_camera *cam = scene_camera_create(eye, vector_normalize(vector_sub(at, eye)));
    rt_viewport vp = {W, H, (float)M_PI / 8.0f};
    memset(px, 0, sizeof px);
    rt_renderer_render(r, s, cam, &vp, px, NULL);
    scene_camera_destroy(cam);
    rt_renderer_destroy(r);
    return (int)((px[(H / 2) * W + W / 2] >> 8) & 0xFF);
}

static const int LIT    = (int)(ALBEDO * (AMBIENT + SUN * 0.70710678f));   /* ~144 */
static const int SHADOW = (int)(ALBEDO * AMBIENT);                          /*  60 */

START_TEST(test_off_by_default)
{
    scene *s = build(0, 0);
    int g = look_down(s, (vector){-2, 0, 0}, 1);
    ck_assert_msg(abs(g - LIT) <= 2, "no casts_shadows: floor lit, got %d want %d", g, LIT);
    scene_destroy(s);
}
END_TEST

START_TEST(test_shadow_falls)
{
    scene *s = build(1, 0);
    int g = look_down(s, (vector){-2, 0, 0}, 1);
    ck_assert_msg(abs(g - SHADOW) <= 2, "in the shadow: got %d want %d", g, SHADOW);
    /* Well clear of it the floor is lit as before. */
    g = look_down(s, (vector){4, 0, 3}, 1);
    ck_assert_msg(abs(g - LIT) <= 2, "clear of the shadow: got %d want %d", g, LIT);
    scene_destroy(s);
}
END_TEST

START_TEST(test_no_shadow_material)
{
    scene *s = build(1, 1);
    int g = look_down(s, (vector){-2, 0, 0}, 1);
    ck_assert_msg(abs(g - LIT) <= 2, "no_shadow blocker: floor lit, got %d want %d", g, LIT);
    scene_destroy(s);
}
END_TEST

/* The top of the sphere faces the light: it must not shadow itself. */
START_TEST(test_no_self_shadow)
{
    scene *off = build(0, 0), *on = build(1, 0);
    int a = look_down(off, (vector){0, 3, 0}, 1), b = look_down(on, (vector){0, 3, 0}, 1);
    ck_assert_msg(a == b && a > SHADOW + 20, "sphere top: %d without shadows, %d with", a, b);
    scene_destroy(off);
    scene_destroy(on);
}
END_TEST

/* Shadow rays go through the same scene BVH: on and off agree. */
START_TEST(test_bvh_agrees)
{
    scene *s = build(1, 0);
    ck_assert_int_eq(look_down(s, (vector){-2, 0, 0}, 0), look_down(s, (vector){-2, 0, 0}, 1));
    ck_assert_int_eq(look_down(s, (vector){-1.2f, 0, 0.5f}, 0), look_down(s, (vector){-1.2f, 0, 0.5f}, 1));
    scene_destroy(s);
}
END_TEST

Suite *shadow_suite(void)
{
    Suite *s = suite_create("Shadows");
    TCase *tc = tcase_create("Directional");
    tcase_add_test(tc, test_off_by_default);
    tcase_add_test(tc, test_shadow_falls);
    tcase_add_test(tc, test_no_shadow_material);
    tcase_add_test(tc, test_no_self_shadow);
    tcase_add_test(tc, test_bvh_agrees);
    suite_add_tcase(s, tc);
    return s;
}

int main(void)
{
    SRunner *sr = srunner_create(shadow_suite());
    srunner_run_all(sr, CK_NORMAL);
    int failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
