#include <check.h>
#include <math.h>
#include <stdlib.h>

#include "scene.h"

#define EPS 1e-5f

static void assert_vec(vector a, vector b) {
    ck_assert_float_eq_tol(a.x, b.x, EPS);
    ck_assert_float_eq_tol(a.y, b.y, EPS);
    ck_assert_float_eq_tol(a.z, b.z, EPS);
}

/* The basis must be orthonormal whatever we pass in. */
static void assert_orthonormal(const scene_camera *c) {
    ck_assert_float_eq_tol(vector_magnitude(c->forward), 1.0f, EPS);
    ck_assert_float_eq_tol(vector_magnitude(c->right), 1.0f, EPS);
    ck_assert_float_eq_tol(vector_magnitude(c->up), 1.0f, EPS);
    ck_assert_float_eq_tol(vector_dot(c->forward, c->right), 0.0f, EPS);
    ck_assert_float_eq_tol(vector_dot(c->forward, c->up), 0.0f, EPS);
    ck_assert_float_eq_tol(vector_dot(c->right, c->up), 0.0f, EPS);
}

/* With world +Y as the hint it matches scene_camera_place exactly. */
START_TEST(test_place_up_matches_place_for_world_y)
{
    scene_camera *a = scene_camera_create((vector){0, 0, 0}, (vector){0, 0, 1});
    scene_camera *b = scene_camera_create((vector){0, 0, 0}, (vector){0, 0, 1});
    vector dir = vector_normalize((vector){0.3f, -0.2f, 0.9f});
    scene_camera_place(a, (vector){1, 2, 3}, dir);
    scene_camera_place_up(b, (vector){1, 2, 3}, dir, (vector){0, 1, 0});
    assert_vec(a->origin, b->origin);
    assert_vec(a->forward, b->forward);
    assert_vec(a->right, b->right);
    assert_vec(a->up, b->up);
    scene_camera_destroy(a);
    scene_camera_destroy(b);
}
END_TEST

/* Standing on the side of a planet: up is +X, looking along +Z. */
START_TEST(test_place_up_sideways)
{
    scene_camera *c = scene_camera_create((vector){0, 0, 0}, (vector){0, 0, 1});
    scene_camera_place_up(c, (vector){0, 0, 0}, (vector){0, 0, 1}, (vector){1, 0, 0});
    assert_orthonormal(c);
    assert_vec(c->up, (vector){1, 0, 0});
    /* right = up x forward = +X x +Z = -Y */
    assert_vec(c->right, (vector){0, -1, 0});
    scene_camera_destroy(c);
}
END_TEST

/* Upside down (standing on the bottom of a planet): up is -Y. */
START_TEST(test_place_up_upside_down)
{
    scene_camera *c = scene_camera_create((vector){0, 0, 0}, (vector){0, 0, 1});
    scene_camera_place_up(c, (vector){0, 0, 0}, (vector){0, 0, 1}, (vector){0, -1, 0});
    assert_orthonormal(c);
    assert_vec(c->up, (vector){0, -1, 0});
    /* right = up x forward = -Y x +Z = -X: upside down, right flips. */
    assert_vec(c->right, (vector){-1, 0, 0});
    scene_camera_destroy(c);
}
END_TEST

/* A hint that isn't perpendicular to the view, nor unit length, still
 * gives the perpendicular part as up. */
START_TEST(test_place_up_tilted_hint)
{
    scene_camera *c = scene_camera_create((vector){0, 0, 0}, (vector){0, 0, 1});
    scene_camera_place_up(c, (vector){0, 0, 0}, (vector){0, 0, 2}, (vector){0, 5, 5});
    assert_orthonormal(c);
    assert_vec(c->up, (vector){0, 1, 0});
    scene_camera_destroy(c);
}
END_TEST

/* Hint parallel to the view: no NaNs, still a valid basis. */
START_TEST(test_place_up_degenerate_hint)
{
    scene_camera *c = scene_camera_create((vector){0, 0, 0}, (vector){0, 0, 1});
    scene_camera_place_up(c, (vector){0, 0, 0}, (vector){0, 1, 0}, (vector){0, 3, 0});
    assert_orthonormal(c);
    assert_vec(c->forward, (vector){0, 1, 0});
    scene_camera_place_up(c, (vector){0, 0, 0}, (vector){1, 0, 0}, (vector){-1, 0, 0});
    assert_orthonormal(c);
    scene_camera_destroy(c);
}
END_TEST

static Suite *camera_suite(void) {
    Suite *s = suite_create("camera");
    TCase *tc = tcase_create("place_up");
    tcase_add_test(tc, test_place_up_matches_place_for_world_y);
    tcase_add_test(tc, test_place_up_sideways);
    tcase_add_test(tc, test_place_up_upside_down);
    tcase_add_test(tc, test_place_up_tilted_hint);
    tcase_add_test(tc, test_place_up_degenerate_hint);
    suite_add_tcase(s, tc);
    return s;
}

int main(void) {
    SRunner *r = srunner_create(camera_suite());
    srunner_run_all(r, CK_NORMAL);
    int failed = srunner_ntests_failed(r);
    srunner_free(r);
    return failed == 0 ? 0 : 1;
}
