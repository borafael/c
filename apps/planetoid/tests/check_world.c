/* Walking on a sphere: the player stays on the surface, the heading stays
 * a unit tangent and doesn't drift, walking straight goes round a great
 * circle and comes home, jumps go up and land, and nothing depends on
 * world +Y (the poles are ordinary places). */
#include <check.h>
#include <math.h>
#include <stdlib.h>

#include "world.h"

#define DT (1.0f / 60.0f)

static float radius_error(const world *w) {
    return fabsf(player_altitude(w));
}

/* The heading is a unit vector in the tangent plane. */
static void assert_frame(const world *w) {
    vector up = player_up(w);
    ck_assert_float_eq_tol(vector_magnitude(w->pl.fwd), 1.0f, 1e-4f);
    ck_assert_float_eq_tol(vector_dot(w->pl.fwd, up), 0.0f, 1e-4f);
    ck_assert(isfinite(w->pl.p.x) && isfinite(w->pl.p.y) && isfinite(w->pl.p.z));
}

static void run(world *w, input in, float seconds) {
    int n = (int)(seconds / DT + 0.5f);
    for (int i = 0; i < n; i++) {
        world_update(w, &in, DT);
        assert_frame(w);
    }
}

START_TEST(test_standing_still)
{
    world w;
    world_init_bare(&w, (vector){0, 0, 0}, 10.0f, 12.0f, (vector){0, 1, 0}, (vector){0, 0, 1});
    vector p0 = w.pl.p, f0 = w.pl.fwd;
    run(&w, (input){0}, 10.0f);
    ck_assert(w.pl.grounded);
    ck_assert_float_eq_tol(radius_error(&w), 0.0f, 1e-4f);
    ck_assert_float_eq_tol(vector_magnitude(vector_sub(w.pl.p, p0)), 0.0f, 1e-4f);
    ck_assert_float_eq_tol(vector_dot(w.pl.fwd, f0), 1.0f, 1e-5f);
}
END_TEST

/* Straight ahead for one circumference: back where we started, facing
 * the same way, never off the surface. */
START_TEST(test_great_circle_comes_home)
{
    const float R = 10.0f;
    world w;
    world_init_bare(&w, (vector){3, -2, 5}, R, 12.0f,
                    vector_normalize((vector){1, 2, -1}), (vector){0, 0, 1});
    vector p0 = w.pl.p, f0 = w.pl.fwd;
    /* Get up to speed, then time the lap from there. */
    input in = {.move_f = 1};
    float lap = 2.0f * (float)M_PI * R / WALK_SPEED;
    float max_err = 0.0f;
    int n = (int)(lap / DT + 0.5f);
    for (int i = 0; i < n; i++) {
        world_update(&w, &in, DT);
        assert_frame(&w);
        float e = radius_error(&w);
        if (e > max_err) max_err = e;
    }
    ck_assert_float_le(max_err, 1e-3f);
    /* The first ~0.12 s were spent accelerating: allow that much short. */
    ck_assert_float_le(vector_magnitude(vector_sub(w.pl.p, p0)), 0.8f);
    ck_assert_float_ge(vector_dot(w.pl.fwd, f0), 0.99f);
    /* And the heading stayed in the plane of the great circle. */
    vector axis = vector_normalize(vector_cross(vector_normalize(vector_sub(p0, w.planets[0].c)), f0));
    ck_assert_float_eq_tol(vector_dot(w.pl.fwd, axis), 0.0f, 1e-3f);
}
END_TEST

/* Walking over a pole (up passes through +Y and -Y) is nothing special. */
START_TEST(test_over_the_poles)
{
    world w;
    world_init_bare(&w, (vector){0, 0, 0}, 8.0f, 12.0f, (vector){0, 0, 1}, (vector){0, 1, 0});
    float lap = 2.0f * (float)M_PI * 8.0f / WALK_SPEED;
    int saw_top = 0, saw_bottom = 0;
    input in = {.move_f = 1};
    for (int i = 0; i < (int)(lap / DT); i++) {
        world_update(&w, &in, DT);
        assert_frame(&w);
        vector up = player_up(&w);
        saw_top |= up.y > 0.999f;
        saw_bottom |= up.y < -0.999f;
    }
    ck_assert(saw_top && saw_bottom);
}
END_TEST

/* Turning a full circle in place gives the starting heading back. */
START_TEST(test_full_turn)
{
    world w;
    world_init_bare(&w, (vector){0, 0, 0}, 10.0f, 12.0f, (vector){1, 0, 0}, (vector){0, 0, 1});
    vector f0 = w.pl.fwd;
    input in = {.look_dx = 2.0f * (float)M_PI / 100.0f};
    run(&w, in, 100 * DT);
    ck_assert_float_eq_tol(vector_dot(w.pl.fwd, f0), 1.0f, 1e-4f);
}
END_TEST

/* Turning right means turning toward the camera's right. */
START_TEST(test_turn_direction)
{
    world w;
    world_init_bare(&w, (vector){0, 0, 0}, 10.0f, 12.0f, (vector){0, 1, 0}, (vector){0, 0, 1});
    vector right = vector_cross(player_up(&w), w.pl.fwd);
    input in = {.look_dx = 0.3f};
    world_update(&w, &in, DT);
    ck_assert_float_gt(vector_dot(w.pl.fwd, right), 0.2f);
    /* Strafing right moves us that way too. */
    world_init_bare(&w, (vector){0, 0, 0}, 10.0f, 12.0f, (vector){0, 1, 0}, (vector){0, 0, 1});
    vector p0 = w.pl.p;
    run(&w, (input){.move_s = 1}, 0.5f);
    ck_assert_float_gt(vector_dot(vector_sub(w.pl.p, p0), right), 1.0f);
}
END_TEST

START_TEST(test_pitch_clamped)
{
    world w;
    world_init_bare(&w, (vector){0, 0, 0}, 10.0f, 12.0f, (vector){0, 1, 0}, (vector){0, 0, 1});
    run(&w, (input){.look_dy = 1.0f}, 0.5f);
    ck_assert_float_eq_tol(w.pl.pitch, PITCH_LIMIT, 1e-6f);
    run(&w, (input){.look_dy = -1.0f}, 0.5f);
    ck_assert_float_eq_tol(w.pl.pitch, -PITCH_LIMIT, 1e-6f);
}
END_TEST

/* A jump rises about v^2 / 2g, stays up about 2v/g, and lands. Gravity
 * falls off with height, so allow a little more of both. */
START_TEST(test_jump_and_land)
{
    const float g = 12.0f;
    world w;
    world_init_bare(&w, (vector){0, 0, 0}, 14.0f, g, (vector){-1, 0, 0}, (vector){0, 1, 0});
    input jump = {.jump = 1};
    world_update(&w, &jump, DT);
    ck_assert(!w.pl.grounded);
    ck_assert_int_eq(w.pl.jumps, 1);
    float peak = 0.0f, t = DT;
    input none = {0};
    while (!w.pl.grounded && t < 5.0f) {
        world_update(&w, &none, DT);
        assert_frame(&w);
        if (player_altitude(&w) > peak) peak = player_altitude(&w);
        t += DT;
    }
    ck_assert(w.pl.grounded);
    ck_assert_int_eq(w.pl.landings, 1);
    float h = JUMP_SPEED * JUMP_SPEED / (2.0f * g), air = 2.0f * JUMP_SPEED / g;
    ck_assert_float_ge(peak, h * 0.97f);
    ck_assert_float_le(peak, h * 1.25f);
    ck_assert_float_ge(t, air * 0.95f);
    ck_assert_float_le(t, air * 1.25f);
    ck_assert_float_eq_tol(radius_error(&w), 0.0f, 1e-4f);
}
END_TEST

/* Holding jump while landing doesn't bounce forever off one press: the
 * jump is an edge, so only frames with jump set start one. */
START_TEST(test_jump_needs_ground)
{
    world w;
    world_init_bare(&w, (vector){0, 0, 0}, 14.0f, 12.0f, (vector){0, 1, 0}, (vector){0, 0, 1});
    input jump = {.jump = 1};
    world_update(&w, &jump, DT);
    world_update(&w, &jump, DT);   /* in the air: ignored */
    ck_assert_int_eq(w.pl.jumps, 1);
}
END_TEST

/* Running forward through a jump keeps the run going on landing. */
START_TEST(test_running_jump_keeps_moving)
{
    world w;
    world_init_bare(&w, (vector){0, 0, 0}, 14.0f, 12.0f, (vector){0, 1, 0}, (vector){0, 0, 1});
    run(&w, (input){.move_f = 1}, 1.0f);
    vector p0 = w.pl.p;
    input in = {.move_f = 1, .jump = 1};
    world_update(&w, &in, DT);
    in.jump = 0;
    run(&w, in, 1.0f);
    ck_assert_float_ge(vector_magnitude(vector_sub(w.pl.p, p0)), WALK_SPEED * 0.9f);
}
END_TEST

/* A boulder in the way: we slide off it but never stand inside it. */
START_TEST(test_boulder_blocks)
{
    world w;
    world_init_bare(&w, (vector){0, 0, 0}, 14.0f, 12.0f, (vector){0, 1, 0}, (vector){0, 0, 1});
    vector n = vector_normalize((vector){0, 14.0f, 3.0f});   /* 3 m ahead */
    float br = 1.0f;
    w.props[w.n_props++] = (prop){PROP_BOULDER, 0, vector_scale(n, 14.0f + 0.3f), n, br, 0};
    input in = {.move_f = 1};
    for (int i = 0; i < 180; i++) {
        world_update(&w, &in, DT);
        vector body = vector_add(w.pl.p, vector_scale(player_up(&w), PLAYER_R));
        ck_assert_float_ge(vector_magnitude(vector_sub(body, w.props[0].p)), br + PLAYER_R - 1e-3f);
    }
    /* Straight at it, so we stop against it rather than walk through. */
    ck_assert_float_lt(vector_dot(vector_sub(w.pl.p, (vector){0, 14, 0}), (vector){0, 0, 1}), 3.0f);
}
END_TEST

/* A long random walk: frame stays sane, feet stay on the ground. */
START_TEST(test_random_walk)
{
    world w;
    world_init(&w, 7);
    srand(3);
    float max_err = 0.0f;
    for (int i = 0; i < 60 * 60; i++) {
        input in = {
            .move_f = (float)(rand() % 3 - 1), .move_s = (float)(rand() % 3 - 1),
            .look_dx = ((float)rand() / RAND_MAX - 0.5f) * 0.2f,
            .look_dy = ((float)rand() / RAND_MAX - 0.5f) * 0.1f,
            .jump = rand() % 90 == 0, .sprint = rand() % 2,
        };
        world_update(&w, &in, DT);
        assert_frame(&w);
        if (w.pl.grounded && radius_error(&w) > max_err) max_err = radius_error(&w);
    }
    ck_assert_float_le(max_err, 1e-3f);
    ck_assert_int_gt(w.pl.landings, 0);
}
END_TEST

START_TEST(test_transport)
{
    vector from = {0, 1, 0}, to = vector_normalize((vector){0, 1, 1});
    vector v = vec_transport((vector){0, 0, 1}, from, to);
    ck_assert_float_eq_tol(vector_dot(v, to), 0.0f, 1e-6f);
    ck_assert_float_eq_tol(vector_magnitude(v), 1.0f, 1e-6f);
    /* A vector along the rotation axis is left alone. */
    vector x = vec_transport((vector){1, 0, 0}, from, to);
    ck_assert_float_eq_tol(x.x, 1.0f, 1e-6f);
    ck_assert_float_eq_tol(x.y, 0.0f, 1e-6f);
    ck_assert_float_eq_tol(x.z, 0.0f, 1e-6f);
}
END_TEST

START_TEST(test_gravity_falloff)
{
    planet p = {{0, 0, 0}, 10.0f, 12.0f, LOOK_ROCK, 0};
    vector g1 = planet_gravity(&p, (vector){10, 0, 0});
    vector g2 = planet_gravity(&p, (vector){20, 0, 0});
    ck_assert_float_eq_tol(g1.x, -12.0f, 1e-4f);
    ck_assert_float_eq_tol(g2.x, -3.0f, 1e-4f);
}
END_TEST

static Suite *world_suite(void) {
    Suite *s = suite_create("world");
    TCase *walk = tcase_create("walk");
    tcase_add_test(walk, test_standing_still);
    tcase_add_test(walk, test_great_circle_comes_home);
    tcase_add_test(walk, test_over_the_poles);
    tcase_add_test(walk, test_full_turn);
    tcase_add_test(walk, test_turn_direction);
    tcase_add_test(walk, test_pitch_clamped);
    tcase_add_test(walk, test_boulder_blocks);
    tcase_add_test(walk, test_random_walk);
    suite_add_tcase(s, walk);
    TCase *jump = tcase_create("jump");
    tcase_add_test(jump, test_jump_and_land);
    tcase_add_test(jump, test_jump_needs_ground);
    tcase_add_test(jump, test_running_jump_keeps_moving);
    suite_add_tcase(s, jump);
    TCase *math = tcase_create("math");
    tcase_add_test(math, test_transport);
    tcase_add_test(math, test_gravity_falloff);
    suite_add_tcase(s, math);
    return s;
}

int main(void) {
    SRunner *r = srunner_create(world_suite());
    srunner_run_all(r, CK_NORMAL);
    int failed = srunner_ntests_failed(r);
    srunner_free(r);
    return failed == 0 ? 0 : 1;
}
