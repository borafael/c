/* Walking on a sphere: the player stays on the surface, the heading stays
 * a unit tangent and doesn't drift, walking straight goes round a great
 * circle and comes home, jumps go up and land, and nothing depends on
 * world +Y (the poles are ordinary places). */
#include <check.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "world.h"

#define DT (1.0f / 60.0f)

static float radius_error(const world *w) {
    return fabsf(player_altitude(w));
}

/* The heading is a unit vector in the tangent plane. */
static void assert_frame(const world *w) {
    vector up = player_view_up(w);
    ck_assert_float_eq_tol(vector_magnitude(w->pl.fwd), 1.0f, 1e-4f);
    ck_assert_float_eq_tol(vector_dot(w->pl.fwd, up), 0.0f, 1e-4f);
    ck_assert(isfinite(w->pl.p.x) && isfinite(w->pl.p.y) && isfinite(w->pl.p.z));
}

/* The view frame is orthonormal (during a turn it differs from the
 * physical up). */
static void assert_frame_view(const world *w) {
    vector U = player_view_up(w);
    ck_assert_float_eq_tol(vector_magnitude(U), 1.0f, 1e-4f);
    ck_assert_float_eq_tol(vector_magnitude(w->pl.fwd), 1.0f, 1e-4f);
    ck_assert_float_eq_tol(vector_dot(w->pl.fwd, U), 0.0f, 1e-4f);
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

/* A beacon blocks only along its own length: standing at the antipode
 * of one (or anywhere beyond its ends) doesn't push you. Regression: the
 * column used to be infinite downward, shoving the spawn point 0.8 m. */
START_TEST(test_beacon_is_finite)
{
    world w;
    world_init(&w, 1);
    vector p0 = w.pl.p;
    run(&w, (input){0}, 0.5f);
    ck_assert_float_le(vector_magnitude(vector_sub(w.pl.p, p0)), 1e-4f);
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
        /* No other planet ever takes over here, so the view is level. */
        if (w.pl.owner == 0)
            ck_assert_float_ge(vector_dot(player_view_up(&w), player_up(&w)), 0.9999f);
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
    planet p = {.c = {0, 0, 0}, .r = 10.0f, .g = 12.0f};
    vector g1 = planet_gravity(&p, (vector){10, 0, 0});
    vector g2 = planet_gravity(&p, (vector){20, 0, 0});
    ck_assert_float_eq_tol(g1.x, -12.0f, 1e-4f);
    ck_assert_float_eq_tol(g2.x, -3.0f, 1e-4f);
}
END_TEST

/* ------------------------------------------------------------ Transfers */

/* Turn and tilt to (yaw, pitch), hold the launch button for `charge`
 * seconds, release. Afterwards no input. Records the worst frame-to-frame
 * change of the look direction and of the eye position from the release
 * on, and returns the frames until landing (or -1). */
typedef struct { float max_look_step, max_eye_step; vector landed_at; } flight;

static int fly(world *w, float yaw, float pitch, float charge, flight *f) {
    input in = {.launch = 1, .look_dx = yaw, .look_dy = pitch - w->pl.pitch};
    int hold = (int)(charge / DT + 0.5f);
    for (int i = 0; i < hold; i++) {
        world_update(w, &in, DT);
        in.look_dx = in.look_dy = 0.0f;
    }
    input none = {0};
    world_update(w, &none, DT);   /* release: launch */
    memset(f, 0, sizeof *f);
    vector look = player_look(w), eye = player_eye(w);
    for (int i = 1; i < 60 * 15; i++) {
        world_update(w, &none, DT);
        assert_frame_view(w);
        vector l2 = player_look(w), e2 = player_eye(w);
        float da = acosf(fminf(1.0f, vector_dot(look, l2)));
        float de = vector_magnitude(vector_sub(e2, eye));
        if (da > f->max_look_step) f->max_look_step = da;
        if (de > f->max_eye_step) f->max_eye_step = de;
        look = l2;
        eye = e2;
        if (w->pl.grounded) { f->landed_at = w->pl.p; return i; }
    }
    return -1;
}

/* Two planets a launch apart: plan, fly, land on the other one. The
 * owner changes exactly once, the view turns smoothly (no snaps of the
 * look or the eye), and settles on the new planet's up. */
START_TEST(test_transfer)
{
    world w;
    world_init_bare(&w, (vector){0, 0, 0}, 10.0f, 12.0f, (vector){0, 1, 0}, (vector){0, 0, 1});
    int b = world_add_planet(&w, (vector){0, 26, 18}, 6.0f, 9.0f);
    float yaw, pitch, charge;
    ck_assert(world_plan_launch(&w, b, &yaw, &pitch, &charge));
    flight f;
    ck_assert_int_ge(fly(&w, yaw, pitch, charge, &f), 0);
    ck_assert_int_eq(w.pl.owner, b);
    ck_assert_int_eq(w.pl.handoffs, 1);
    ck_assert_int_eq(w.pl.launches, 1);
    ck_assert_float_eq_tol(player_altitude(&w), 0.0f, 1e-4f);
    /* The frame turns ~180 degrees, but never more than this per frame. */
    ck_assert_float_le(f.max_look_step, 0.02f);
    /* The eye moves no faster than the launch could carry it. */
    ck_assert_float_le(f.max_eye_step, LAUNCH_MAX * DT * 1.2f);
    run(&w, (input){0}, 1.0f);
    ck_assert_float_ge(vector_dot(player_view_up(&w), player_up(&w)), 0.99999f);
}
END_TEST

/* Standing on a planet never hands you over, even inside a stronger
 * planet's shell; the moment you're in the air it does, once. */
START_TEST(test_sticky_on_ground)
{
    world w;
    world_init_bare(&w, (vector){0, 0, 0}, 10.0f, 2.0f, (vector){0, 1, 0}, (vector){0, 0, 1});
    int b = world_add_planet(&w, (vector){0, 25, 0}, 10.0f, 20.0f);
    run(&w, (input){0}, 2.0f);
    ck_assert_int_eq(w.pl.owner, 0);
    ck_assert_int_eq(w.pl.handoffs, 0);
    input hop = {.jump = 1};
    world_update(&w, &hop, DT);
    run(&w, (input){0}, 4.0f);
    ck_assert_int_eq(w.pl.owner, b);
    ck_assert_int_eq(w.pl.handoffs, 1);
    ck_assert(w.pl.grounded);
}
END_TEST

/* With no other planet around, the hardest launch comes back down. */
START_TEST(test_failed_launch_comes_home)
{
    world w;
    world_init_bare(&w, (vector){0, 0, 0}, 14.0f, 12.0f, (vector){1, 0, 0}, (vector){0, 1, 0});
    flight f;
    int frames = fly(&w, 0.0f, 1.2f, 2.0f, &f);
    ck_assert_int_ge(frames, 0);
    ck_assert_int_eq(w.pl.owner, 0);
    ck_assert_int_eq(w.pl.lost, 0);
    ck_assert_int_eq(w.pl.landings, 1);
}
END_TEST

/* On a tiny planet the launch is capped below its escape speed, so even
 * that one comes back. */
START_TEST(test_launch_capped_by_escape)
{
    world w;
    world_init_bare(&w, (vector){0, 0, 0}, 3.0f, 6.0f, (vector){0, 1, 0}, (vector){0, 0, 1});
    float esc = sqrtf(2.0f * 6.0f * 3.0f);
    ck_assert_float_le(launch_speed(&w, 5.0f), ESCAPE_CAP * esc + 1e-4f);
    flight f;
    ck_assert_int_ge(fly(&w, 0.0f, 1.3f, 1.0f, &f), 0);
    ck_assert_int_eq(w.pl.lost, 0);
    ck_assert_int_eq(w.pl.owner, 0);
}
END_TEST

/* The arc preview is the real flight: same landing spot. */
START_TEST(test_predict_matches_flight)
{
    world w;
    world_init(&w, 1);
    float yaw, pitch, charge;
    ck_assert(world_plan_launch(&w, 1, &yaw, &pitch, &charge));
    /* Predict from the aimed pose, as the HUD does while charging. */
    world aimed = w;
    aimed.pl.fwd = vec_rotate(w.pl.fwd, w.pl.up_frame, yaw);
    aimed.pl.pitch = pitch;
    static vector pts[900];
    int landed;
    int n = world_predict(&aimed, charge, DT, pts, 900, &landed);
    ck_assert_int_eq(landed, 1);
    flight f;
    ck_assert_int_ge(fly(&w, yaw, pitch, charge, &f), 0);
    ck_assert_int_eq(w.pl.owner, 1);
    ck_assert_float_le(vector_magnitude(vector_sub(pts[n - 1], f.landed_at)), 0.05f);
}
END_TEST

/* From the spawn point, every planet you can land on has a launch to it. */
START_TEST(test_every_planet_reachable)
{
    world w;
    world_init(&w, 1);
    for (int j = 1; j < w.n_planets; j++) {
        if (w.planets[j].capture <= 0.0f) continue;
        float yaw, pitch, charge;
        ck_assert_msg(world_plan_launch(&w, j, &yaw, &pitch, &charge), "no launch to %s",
                      w.planets[j].name);
    }
}
END_TEST

/* One burst per flight, along the view; landing gives it back. */
START_TEST(test_burst_once)
{
    world w;
    world_init_bare(&w, (vector){0, 0, 0}, 14.0f, 12.0f, (vector){0, 1, 0}, (vector){0, 0, 1});
    input hop = {.jump = 1};
    world_update(&w, &hop, DT);
    ck_assert_int_eq(w.pl.bursts, 0);
    vector v0 = w.pl.v, look = player_look(&w);
    world_update(&w, &hop, DT);
    ck_assert_int_eq(w.pl.bursts, 1);
    ck_assert_float_ge(vector_dot(vector_sub(w.pl.v, v0), look), BURST_SPEED * 0.9f);
    world_update(&w, &hop, DT);
    ck_assert_int_eq(w.pl.bursts, 1);
    run(&w, (input){0}, 3.0f);
    ck_assert(w.pl.grounded && w.pl.burst);
}
END_TEST

/* Cancelling a charge: SPACE or the cancel key drops it, no launch on
 * release, no hop either, and holding the button on doesn't start a new
 * charge until it's been let go. */
START_TEST(test_cancel_launch)
{
    world w;
    world_init_bare(&w, (vector){0, 0, 0}, 14.0f, 12.0f, (vector){0, 1, 0}, (vector){0, 0, 1});
    for (int by_space = 0; by_space <= 1; by_space++) {
        run(&w, (input){.launch = 1}, 0.5f);
        ck_assert(w.pl.charging);
        input c = {.launch = 1, .jump = by_space, .cancel = !by_space};
        world_update(&w, &c, DT);
        ck_assert(!w.pl.charging);
        ck_assert(w.pl.grounded);
        run(&w, (input){.launch = 1}, 0.5f);   /* still held: stays cancelled */
        ck_assert(!w.pl.charging);
        run(&w, (input){0}, 0.2f);             /* let go: nothing happens */
        ck_assert(w.pl.grounded);
    }
    ck_assert_int_eq(w.pl.launches, 0);
    ck_assert_int_eq(w.pl.jumps, 0);
    ck_assert_int_eq(w.pl.cancels, 2);
    /* And after letting go, a new charge works. */
    run(&w, (input){.launch = 1}, 0.3f);
    ck_assert(w.pl.charging);
    world_update(&w, &(input){0}, DT);
    ck_assert_int_eq(w.pl.launches, 1);
}
END_TEST

/* Charging a launch slows you to a shuffle. */
START_TEST(test_charging_slows)
{
    world w;
    world_init_bare(&w, (vector){0, 0, 0}, 14.0f, 12.0f, (vector){0, 1, 0}, (vector){0, 0, 1});
    run(&w, (input){.move_f = 1, .launch = 1}, 0.5f);
    ck_assert(w.pl.charging);
    ck_assert_float_le(vector_magnitude(w.pl.v), WALK_SPEED * CHARGE_MOVE + 1e-3f);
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
    tcase_add_test(walk, test_beacon_is_finite);
    suite_add_tcase(s, walk);
    TCase *jump = tcase_create("jump");
    tcase_add_test(jump, test_jump_and_land);
    tcase_add_test(jump, test_jump_needs_ground);
    tcase_add_test(jump, test_running_jump_keeps_moving);
    suite_add_tcase(s, jump);
    TCase *xfer = tcase_create("transfer");
    tcase_set_timeout(xfer, 60);
    tcase_add_test(xfer, test_transfer);
    tcase_add_test(xfer, test_sticky_on_ground);
    tcase_add_test(xfer, test_failed_launch_comes_home);
    tcase_add_test(xfer, test_launch_capped_by_escape);
    tcase_add_test(xfer, test_predict_matches_flight);
    tcase_add_test(xfer, test_every_planet_reachable);
    tcase_add_test(xfer, test_burst_once);
    tcase_add_test(xfer, test_charging_slows);
    tcase_add_test(xfer, test_cancel_launch);
    suite_add_tcase(s, xfer);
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
