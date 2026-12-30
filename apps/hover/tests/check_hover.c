#include <check.h>
#include <math.h>
#include <stdlib.h>

#include "course.h"
#include "game.h"
#include "hover.h"

static course C;

static void setup(void) { ck_assert(course_build(&C, COURSE_FIELD)); }
static void teardown(void) { course_free(&C); }

static void run(hover_ship *s, const hover_params *p, hover_input in, float seconds) {
    float acc = 0;
    for (int f = 0; f < (int)(seconds * 60); f++) hover_advance(s, p, &C, in, 1.0f / 60, &acc);
}

START_TEST(test_course_closed) {
    vector d = vector_sub(C.pos[0], C.pos[C.n - 1]);
    ck_assert_float_lt(vector_magnitude(d), 1.5f * COURSE_SAMPLE_STEP);
    ck_assert_int_gt(C.n, 300);
}
END_TEST

START_TEST(test_raycast_road_and_ground) {
    course_hit h = course_raycast(&C, C.pos[10], (vector){0, -1, 0}, 5);
    /* Origin on the road surface itself: inside the slab or just above. */
    ck_assert_float_ge(h.t, 0);
    vector above = vector_add(C.pos[10], (vector){0, 2, 0});
    h = course_raycast(&C, above, (vector){0, -1, 0}, 5);
    ck_assert_float_eq_tol(h.t, 2.0f, 0.05f);
    ck_assert_int_eq(h.surface, SURF_ROAD);
    h = course_raycast(&C, (vector){120, 5, 110}, (vector){0, -1, 0}, 10);
    ck_assert_float_eq_tol(h.t, 5.0f, 1e-3f);
    ck_assert_int_eq(h.surface, SURF_ROUGH);
}
END_TEST

START_TEST(test_settles_at_hover_height) {
    hover_params p = hover_params_default();
    hover_ship s;
    vector at = vector_add(C.pos[20], (vector){0, 2.0f, 0});
    hover_place(&s, at, C.tangent[20]);
    run(&s, &p, (hover_input){0, 0}, 4.0f);
    ck_assert_int_eq(s.contacts, HOVER_POINTS);
    ck_assert_int_eq(s.on_road, HOVER_POINTS);
    ck_assert_float_lt(vector_magnitude(s.vel), 0.05f);
    float h = s.pos.y - C.pos[20].y;
    ck_assert_float_gt(h, 0.8f);
    ck_assert_float_lt(h, 1.2f);
    ck_assert_float_gt(s.up.y, 0.99f);
}
END_TEST

/* Drive sideways off the bridge: nothing holds you up, you land on the
 * ground below, upright, and keep going. */
START_TEST(test_falls_off_bridge) {
    int top = 0;
    for (int i = 0; i < C.n; i++)
        if (!C.in_loop[i] && C.pos[i].y > C.pos[top].y) top = i;
    ck_assert_float_gt(C.pos[top].y, 6.0f);
    hover_params p = hover_params_default();
    hover_ship s;
    vector side = vector_normalize(vector_cross((vector){0, 1, 0}, C.tangent[top]));
    hover_place(&s, vector_add(C.pos[top], (vector){0, 1.1f, 0}), side);
    float min_air = 0;
    float acc = 0;
    /* 3 s: lands on the grass well short of anything else. */
    for (int f = 0; f < 3 * 60; f++) {
        hover_advance(&s, &p, &C, (hover_input){1, 0}, 1.0f / 60, &acc);
        if (s.air_time > min_air) min_air = s.air_time;
    }
    ck_assert_float_gt(min_air, 0.3f);
    ck_assert_float_lt(s.pos.y, 2.0f);
    ck_assert_float_gt(s.up.y, 0.8f);
    ck_assert_int_gt(s.contacts, 0);
}
END_TEST

START_TEST(test_wall_stops_fast_ship) {
    hover_params p = hover_params_default();
    hover_ship s;
    hover_place(&s, (vector){0, 1.1f, 118}, (vector){0, 0, 1});
    s.vel = (vector){0, 0, 70};
    run(&s, &p, (hover_input){1, 0}, 2.0f);
    ck_assert_float_lt(s.pos.z, C.map_max.z - 2.0f);
    ck_assert_float_lt(fabsf(s.vel.z), 5.0f);
}
END_TEST

START_TEST(test_rough_is_slower_than_road) {
    hover_params p = hover_params_default();
    hover_ship road, rough;
    hover_place(&road, vector_add(C.pos[0], (vector){0, 1.1f, 0}), C.tangent[0]);
    /* Open grass well clear of the road, heading the same way. */
    hover_place(&rough, (vector){-60, 1.0f, 50}, C.tangent[0]);
    run(&road, &p, (hover_input){1, 0}, 2.5f);
    run(&rough, &p, (hover_input){1, 0}, 2.5f);
    ck_assert_int_eq(rough.on_road, 0);
    ck_assert_float_gt(vector_magnitude(road.vel), 1.3f * vector_magnitude(rough.vel));
}
END_TEST

/* Enter the loop at speed v with the bot steering. Returns 1 if the ship
 * came off the surface inside the loop, 0 if it went round. */
static int loop_falls(float v, float *top) {
    int a = -1, b = -1;
    for (int i = 0; i < C.n; i++) if (C.in_loop[i]) { if (a < 0) a = i; b = i; }
    ck_assert_int_gt(b - a, 60);
    game g;
    game_init(&g, &C);
    int s0 = a - 12;
    hover_place(&g.ship, vector_add(C.pos[s0], (vector){0, 1.1f, 0}), C.tangent[s0]);
    g.ship.vel = vector_scale(C.tangent[s0], v);
    g.progress = s0;
    *top = 0;
    for (int f = 0; f < 6 * 60; f++) {
        game_update(&g, game_bot_input(&g), 1.0f / 60);
        if (g.ship.pos.y > *top) *top = g.ship.pos.y;
        if (C.in_loop[g.progress] && g.ship.air_time > 0.15f) return 1;
        if (g.progress > b + 5 && g.progress < b + 60) break;
    }
    return 0;
}

START_TEST(test_loop_fast_goes_round) {
    float top;
    ck_assert_int_eq(loop_falls(40.0f, &top), 0);
    ck_assert_float_gt(top, 2.0f * COURSE_LOOP_RADIUS - 2.0f);
}
END_TEST

START_TEST(test_loop_slow_falls) {
    float top;
    ck_assert_int_eq(loop_falls(18.0f, &top), 1);
}
END_TEST

START_TEST(test_bot_laps_cleanly) {
    game g;
    game_init(&g, &C);
    for (int f = 0; f < 60 * 60 && g.lap < 3; f++)
        game_update(&g, game_bot_input(&g), 1.0f / 60);
    ck_assert_int_ge(g.lap, 3);
    ck_assert_int_eq(g.respawns, 0);
    ck_assert_float_gt(g.best_lap, 8.0f);
    ck_assert_float_gt(g.max_air, 0.3f);   /* the kicker throws you */
}
END_TEST

START_TEST(test_upside_down_respawns) {
    game g;
    game_init(&g, &C);
    hover_ship *s = &g.ship;
    s->up = (vector){0, -1, 0};
    s->right = vector_cross(s->up, s->fwd);
    for (int f = 0; f < 3 * 60; f++) game_update(&g, (hover_input){0, 0}, 1.0f / 60);
    ck_assert_int_ge(g.respawns, 1);
    ck_assert_float_gt(g.ship.up.y, 0.9f);
}
END_TEST

/* ------------------------------ islands ------------------------------ */

static course I;

static void setup_islands(void) { ck_assert(course_build(&I, COURSE_ISLANDS)); }
static void teardown_islands(void) { course_free(&I); }

static int gap_start(void) {
    for (int i = 1; i < I.n; i++) if (I.gap[i] && !I.gap[i - 1]) return i;
    return -1;
}

START_TEST(test_islands_layout) {
    vector d = vector_sub(I.pos[0], I.pos[I.n - 1]);
    ck_assert_float_lt(vector_magnitude(d), 1.5f * COURSE_SAMPLE_STEP);
    ck_assert(I.water);
    int gaps = 0, loops = 0;
    for (int i = 0; i < I.n; i++) { gaps += I.gap[i]; loops += I.in_loop[i]; }
    ck_assert_int_gt(gaps, 35);    /* a real jump */
    ck_assert_int_gt(loops, 60);   /* and the loop */
    /* Open sea isn't ground: a ray straight down finds nothing. */
    course_hit h = course_raycast(&I, (vector){0, 20, 0}, (vector){0, -1, 0}, 40);
    ck_assert_float_lt(h.t, 0);
}
END_TEST

/* Everywhere but the gap there's road on top: no island pokes through,
 * no slab missing. */
START_TEST(test_islands_road_everywhere) {
    for (int i = 0; i < I.n; i++) {
        if (I.gap[i] || I.in_loop[i]) continue;
        vector above = vector_add(I.pos[i], (vector){0, 2, 0});
        course_hit h = course_raycast(&I, above, (vector){0, -1, 0}, 5);
        ck_assert_msg(h.t > 0 && h.t < 2.05f && h.surface == SURF_ROAD,
                      "no road under sample %d (t %.2f, surface %d)", i, h.t, h.surface);
    }
}
END_TEST

START_TEST(test_islands_bot_laps_cleanly) {
    game g;
    game_init(&g, &I);
    for (int f = 0; f < 90 * 60 && g.lap < 3; f++)
        game_update(&g, game_bot_input(&g), 1.0f / 60);
    ck_assert_int_ge(g.lap, 3);
    ck_assert_int_eq(g.respawns, 0);
    ck_assert_int_eq(g.splashes, 0);
    ck_assert_float_gt(g.max_air, 1.2f);   /* the jump */
}
END_TEST

/* Too slow at the ramp: into the sea, back on the road far enough before
 * the jump to clear it next time. */
START_TEST(test_islands_slow_jump_splashes_then_clears) {
    int g0 = gap_start();
    ck_assert_int_gt(g0, 0);
    game g;
    game_init(&g, &I);
    int s0 = g0 - 12;
    hover_place(&g.ship, vector_add(I.pos[s0], (vector){0, 1.1f, 0}), I.tangent[s0]);
    g.ship.vel = vector_scale(I.tangent[s0], 14.0f);
    g.progress = s0;
    g.last_road = s0;
    int f = 0;
    for (; f < 6 * 60 && g.splashes == 0; f++) game_update(&g, game_bot_input(&g), 1.0f / 60);
    ck_assert_int_eq(g.splashes, 1);
    ck_assert_int_lt(g.progress, g0 - 100);   /* a run-up, not the ramp */
    /* From there the bot gets up to speed and makes it. */
    for (int k = 0; k < 15 * 60; k++) game_update(&g, game_bot_input(&g), 1.0f / 60);
    ck_assert_int_eq(g.splashes, 1);
    ck_assert_int_gt(g.progress, g0 + 60);
}
END_TEST

int main(void) {
    Suite *su = suite_create("hover");
    TCase *tc = tcase_create("core");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_set_timeout(tc, 30);
    tcase_add_test(tc, test_course_closed);
    tcase_add_test(tc, test_raycast_road_and_ground);
    tcase_add_test(tc, test_settles_at_hover_height);
    tcase_add_test(tc, test_falls_off_bridge);
    tcase_add_test(tc, test_wall_stops_fast_ship);
    tcase_add_test(tc, test_rough_is_slower_than_road);
    tcase_add_test(tc, test_loop_fast_goes_round);
    tcase_add_test(tc, test_loop_slow_falls);
    tcase_add_test(tc, test_bot_laps_cleanly);
    tcase_add_test(tc, test_upside_down_respawns);
    suite_add_tcase(su, tc);
    TCase *ti = tcase_create("islands");
    tcase_add_checked_fixture(ti, setup_islands, teardown_islands);
    tcase_set_timeout(ti, 30);
    tcase_add_test(ti, test_islands_layout);
    tcase_add_test(ti, test_islands_road_everywhere);
    tcase_add_test(ti, test_islands_bot_laps_cleanly);
    tcase_add_test(ti, test_islands_slow_jump_splashes_then_clears);
    suite_add_tcase(su, ti);
    SRunner *sr = srunner_create(su);
    srunner_run_all(sr, CK_NORMAL);
    int failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
