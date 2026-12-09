#include <stdlib.h>
#include <math.h>
#include <check.h>
#include <string.h>
#include "physics.h"

#define TOL 1e-3f

/* ---------- construction / body lifecycle ---------- */

START_TEST(test_default_config)
{
    physics_config c = physics_default_config();
    ck_assert_int_gt(c.max_bodies, 0);
    ck_assert_int_gt(c.num_threads, 0);
    ck_assert_float_gt(c.gravity, 0.0f);
    ck_assert_float_gt(c.dt, 0.0f);
}
END_TEST

START_TEST(test_create_destroy)
{
    physics_config c = physics_default_config();
    c.max_bodies = 4;
    c.num_threads = 2;
    physics_world *w = physics_world_create(&c);
    ck_assert_ptr_nonnull(w);
    ck_assert_int_eq(physics_world_capacity(w), 4);
    ck_assert_int_eq(physics_world_body_count(w), 0);
    physics_world_destroy(w);
}
END_TEST

START_TEST(test_add_until_full)
{
    physics_config c = physics_default_config();
    c.max_bodies = 3;
    c.num_threads = 1;
    physics_world *w = physics_world_create(&c);

    int a = physics_world_add_body(w, (vector){0,0,0}, (vector){0,0,0}, 1.0f);
    int b = physics_world_add_body(w, (vector){1,0,0}, (vector){0,0,0}, 1.0f);
    int c2 = physics_world_add_body(w, (vector){2,0,0}, (vector){0,0,0}, 1.0f);
    int overflow = physics_world_add_body(w, (vector){3,0,0}, (vector){0,0,0}, 1.0f);

    ck_assert_int_ge(a, 0);
    ck_assert_int_ge(b, 0);
    ck_assert_int_ge(c2, 0);
    ck_assert_int_eq(overflow, -1);
    ck_assert_int_eq(physics_world_body_count(w), 3);
    physics_world_destroy(w);
}
END_TEST

START_TEST(test_remove_frees_slot)
{
    physics_config c = physics_default_config();
    c.max_bodies = 2;
    c.num_threads = 1;
    physics_world *w = physics_world_create(&c);

    int a = physics_world_add_body(w, (vector){0,0,0}, (vector){0,0,0}, 1.0f);
    physics_world_add_body(w, (vector){1,0,0}, (vector){0,0,0}, 1.0f);
    ck_assert_int_eq(physics_world_add_body(w, (vector){2,0,0}, (vector){0,0,0}, 1.0f), -1);

    physics_world_remove_body(w, a);
    ck_assert_int_eq(physics_world_body_alive(w, a), 0);
    ck_assert_int_eq(physics_world_body_count(w), 1);

    int reused = physics_world_add_body(w, (vector){9,9,9}, (vector){0,0,0}, 2.0f);
    ck_assert_int_ge(reused, 0);
    ck_assert_int_eq(physics_world_body_count(w), 2);
    physics_world_destroy(w);
}
END_TEST

START_TEST(test_clear)
{
    physics_config c = physics_default_config();
    c.max_bodies = 4;
    c.num_threads = 1;
    physics_world *w = physics_world_create(&c);
    for (int i = 0; i < 4; i++)
        physics_world_add_body(w, (vector){(float)i,0,0}, (vector){0,0,0}, 1.0f);
    ck_assert_int_eq(physics_world_body_count(w), 4);

    physics_world_clear(w);
    ck_assert_int_eq(physics_world_body_count(w), 0);
    for (int i = 0; i < 4; i++) ck_assert_int_eq(physics_world_body_alive(w, i), 0);

    /* Can add fresh bodies after clear. */
    ck_assert_int_ge(physics_world_add_body(w, (vector){0,0,0}, (vector){0,0,0}, 1.0f), 0);
    physics_world_destroy(w);
}
END_TEST

/* ---------- physics behaviour ---------- */

/* Two equal masses at x=+/-10 should attract along x.
 * After a short step, body0.x should increase and body1.x should decrease. */
START_TEST(test_two_body_attraction)
{
    physics_config c = physics_default_config();
    c.max_bodies = 2;
    c.num_threads = 1;
    c.gravity = 1.0f;
    c.dt = 0.01f;
    c.softening = 0.1f;
    c.merge_on_contact = 0;
    c.bounded = 0;
    physics_world *w = physics_world_create(&c);

    int a = physics_world_add_body(w, (vector){-10,0,0}, (vector){0,0,0}, 100.0f);
    int b = physics_world_add_body(w, (vector){ 10,0,0}, (vector){0,0,0}, 100.0f);

    physics_world_step(w);

    ck_assert_float_gt(physics_world_body_position(w, a).x, -10.0f);
    ck_assert_float_lt(physics_world_body_position(w, b).x,  10.0f);

    /* Symmetric motion — magnitudes should match. */
    float da = physics_world_body_position(w, a).x - (-10.0f);
    float db = 10.0f - physics_world_body_position(w, b).x;
    ck_assert_float_eq_tol(da, db, TOL);
    physics_world_destroy(w);
}
END_TEST

/* Bodies closer than softening merge and conserve momentum / mass. */
START_TEST(test_merge_on_contact)
{
    physics_config c = physics_default_config();
    c.max_bodies = 2;
    c.num_threads = 1;
    c.gravity = 0.0f; /* disable force so we isolate merge behavior */
    c.dt = 0.001f;
    c.softening = 1.0f;
    c.merge_on_contact = 1;
    physics_world *w = physics_world_create(&c);

    int a = physics_world_add_body(w, (vector){ 0,0,0}, (vector){ 1,0,0}, 2.0f);
    int b = physics_world_add_body(w, (vector){0.5f,0,0}, (vector){-1,0,0}, 2.0f);

    physics_world_step(w);

    ck_assert_int_eq(physics_world_body_count(w), 1);
    /* One of the two slots survives; the survivor carries total mass. */
    int survivor = physics_world_body_alive(w, a) ? a : b;
    ck_assert_float_eq_tol(physics_world_body_mass(w, survivor), 4.0f, TOL);
    /* Momentum is 2*1 + 2*(-1) = 0 → survivor velocity.x ~ 0. */
    ck_assert_float_eq_tol(physics_world_body_velocity(w, survivor).x, 0.0f, TOL);
    physics_world_destroy(w);
}
END_TEST

/* Without merge_on_contact, close bodies skip force but stay alive. */
START_TEST(test_softening_without_merge)
{
    physics_config c = physics_default_config();
    c.max_bodies = 2;
    c.num_threads = 1;
    c.gravity = 1.0f;
    c.dt = 0.01f;
    c.softening = 100.0f;
    c.merge_on_contact = 0;
    physics_world *w = physics_world_create(&c);

    physics_world_add_body(w, (vector){ 0,0,0}, (vector){0,0,0}, 1.0f);
    physics_world_add_body(w, (vector){ 1,0,0}, (vector){0,0,0}, 1.0f);

    physics_world_step(w);

    /* No forces → velocities remain zero, positions unchanged. */
    ck_assert_int_eq(physics_world_body_count(w), 2);
    ck_assert_float_eq_tol(physics_world_body_velocity(w, 0).x, 0.0f, TOL);
    ck_assert_float_eq_tol(physics_world_body_velocity(w, 1).x, 0.0f, TOL);
    physics_world_destroy(w);
}
END_TEST

/* A body shot outward past the boundary should be pulled back and have
 * its outward velocity flipped + damped. */
START_TEST(test_boundary_reflection)
{
    physics_config c = physics_default_config();
    c.max_bodies = 1;
    c.num_threads = 1;
    c.gravity = 0.0f;
    c.dt = 1.0f;
    c.softening = 0.01f;
    c.merge_on_contact = 0;
    c.bounded = 1;
    c.world_radius = 10.0f;
    physics_world *w = physics_world_create(&c);

    int id = physics_world_add_body(w, (vector){9, 0, 0}, (vector){4, 0, 0}, 1.0f);

    physics_world_step(w);

    /* After one step, position should be clamped at the boundary and
     * velocity should have flipped sign (outward became inward) and halved. */
    vector p = physics_world_body_position(w, id);
    vector v = physics_world_body_velocity(w, id);
    ck_assert_float_eq_tol(vector_magnitude(p), 10.0f, TOL);
    ck_assert_float_lt(v.x, 0.0f);
    physics_world_destroy(w);
}
END_TEST

/* ---------- suite ---------- */


/* ---------- falling + collisions (sphere worlds) ---------- */

/* A world with no mutual gravity: things fall, hit the ground, walls,
 * columns and each other. */
static physics_config arena_config(void) {
    physics_config c = physics_default_config();
    c.max_bodies = 64;
    c.gravity = 0.0f;
    c.merge_on_contact = 0;
    c.fall_gravity = 10.0f;
    c.collisions = 1;
    c.ground = 1;
    c.ground_restitution = 0.5f;
    c.ground_grip = 1.0f;
    c.ground_settle_speed = 0.5f;
    c.roll_friction = 2.0f;
    c.sleep_speed = 0.1f;
    c.walls = 1;
    c.wall_min_x = c.wall_min_z = -10.0f;
    c.wall_max_x = c.wall_max_z =  10.0f;
    c.wall_restitution = 0.5f;
    c.max_substep_dist = 0.05f;
    c.min_substeps = 1;
    c.max_substeps = 256;
    return c;
}

static int add_ball(physics_world *w, vector p, vector v) {
    physics_body_desc d = {.type = PHYSICS_DYNAMIC, .position = p, .velocity = v,
                           .mass = 1.0f, .radius = 0.1f, .restitution = 1.0f};
    return physics_world_add(w, &d);
}

typedef struct { int n[6]; float last_speed; int last_other; vector last_normal; } contact_log;
static void log_contact(void *user, physics_world *w, const physics_contact *c) {
    (void)w;
    contact_log *l = user;
    l->n[c->kind]++;
    l->last_speed = c->speed;
    l->last_other = c->other;
    l->last_normal = c->normal;
}

START_TEST(test_ground_bounce_restitution)
{
    physics_config c = arena_config();
    contact_log log = {0};
    c.on_contact = log_contact;
    c.contact_user = &log;
    physics_world *w = physics_world_create(&c);
    int b = add_ball(w, (vector){0, 0.1f, 0}, (vector){0, -8.0f, 0});
    physics_world_advance(w, 1.0f / 60.0f);
    ck_assert_int_eq(log.n[PHYSICS_CONTACT_GROUND], 1);
    ck_assert_float_ge(physics_world_body_position(w, b).y, 0.1f);
    /* Bounces back up with half the impact speed (restitution 0.5). */
    float vy = physics_world_body_velocity(w, b).y;
    ck_assert_float_eq_tol(vy, 0.5f * log.last_speed, 0.2f);
    ck_assert_float_gt(vy, 3.5f);
    physics_world_destroy(w);
}
END_TEST

START_TEST(test_ball_comes_to_rest_and_stays)
{
    physics_config c = arena_config();
    physics_world *w = physics_world_create(&c);
    int b = add_ball(w, (vector){1, 3, 2}, (vector){2, 0, -1});
    for (int i = 0; i < 600; i++) physics_world_advance(w, 1.0f / 60.0f);
    physics_body s = physics_world_body(w, b);
    ck_assert(s.sleeping);
    ck_assert_float_eq_tol(s.position.y, 0.1f, 1e-3f);
    /* Asleep: another minute changes nothing at all. */
    for (int i = 0; i < 3600; i++) physics_world_advance(w, 1.0f / 60.0f);
    physics_body t = physics_world_body(w, b);
    ck_assert(t.sleeping);
    ck_assert_mem_eq(&s.position, &t.position, sizeof s.position);
    physics_world_destroy(w);
}
END_TEST

/* Grip applies per impact, not per resting substep: a ball rolling on the
 * ground slows by roll_friction alone, whatever the substep count. */
static float roll_speed_after(int min_substeps) {
    physics_config c = arena_config();
    c.ground_grip = 0.7f;
    c.roll_friction = 1.0f;
    c.sleep_speed = 0.01f;
    c.wall_min_x = c.wall_min_z = -100.0f;
    c.wall_max_x = c.wall_max_z =  100.0f;
    c.min_substeps = min_substeps;
    physics_world *w = physics_world_create(&c);
    int b = add_ball(w, (vector){0, 0.1f, 0}, (vector){5.0f, 0, 0});
    for (int i = 0; i < 60; i++) physics_world_advance(w, 1.0f / 60.0f);
    float vx = physics_world_body_velocity(w, b).x;
    physics_world_destroy(w);
    return vx;
}

START_TEST(test_rolling_grip_independent_of_substeps)
{
    float few = roll_speed_after(1), many = roll_speed_after(32);
    /* One second of roll_friction 1/s: 5 * e^-1. */
    ck_assert_float_eq_tol(few,  5.0f * expf(-1.0f), 0.05f);
    ck_assert_float_eq_tol(many, 5.0f * expf(-1.0f), 0.05f);
}
END_TEST

/* A real landing still loses (1 - grip) of the horizontal speed. */
START_TEST(test_grip_applies_on_landing)
{
    physics_config c = arena_config();
    c.ground_grip = 0.5f;
    c.roll_friction = 0.0f;
    physics_world *w = physics_world_create(&c);
    int b = add_ball(w, (vector){0, 0.12f, 0}, (vector){4.0f, -6.0f, 0});
    physics_world_advance(w, 1.0f / 60.0f);
    ck_assert_float_eq_tol(physics_world_body_velocity(w, b).x, 2.0f, 1e-3f);
    physics_world_destroy(w);
}
END_TEST

/* 110 m/s at a wall, a column and a kinematic sphere: never through. */
START_TEST(test_fast_body_never_tunnels)
{
    physics_column col = {0.0f, 5.0f, 0.3f, 0.5f};
    physics_config c = arena_config();
    c.fall_gravity = 0.0f;
    c.columns = &col;
    c.column_count = 1;
    physics_world *w = physics_world_create(&c);
    int wall = add_ball(w, (vector){0, 1, 0}, (vector){110, 0, 0});
    int column = add_ball(w, (vector){0, 1, 0}, (vector){0, 0, 110});
    physics_body_desc k = {.type = PHYSICS_KINEMATIC, .position = {0, 1, -5},
                           .mass = 10.0f, .radius = 0.3f, .restitution = 0.5f};
    int kin = physics_world_add(w, &k);
    int at_kin = add_ball(w, (vector){0, 1, 0}, (vector){0, 0, -110});
    /* 8 frames: long enough for each to hit its target once (~0.09 s at
     * most), short enough that none has come back to hit something else. */
    for (int i = 0; i < 8; i++) {
        physics_world_advance(w, 1.0f / 60.0f);
        ck_assert_float_le(physics_world_body_position(w, wall).x, 10.0f - 0.1f + 1e-4f);
        ck_assert_float_lt(physics_world_body_position(w, column).z, 5.0f);
        ck_assert_float_gt(physics_world_body_position(w, at_kin).z, -5.0f);
    }
    ck_assert_float_lt(physics_world_body_velocity(w, wall).x, 0.0f);
    ck_assert_float_lt(physics_world_body_velocity(w, column).z, 0.0f);
    ck_assert_float_gt(physics_world_body_velocity(w, at_kin).z, 0.0f);
    /* The world never moves a kinematic body. */
    vector kp = physics_world_body_position(w, kin);
    ck_assert_float_eq(kp.z, -5.0f);
    physics_world_destroy(w);
}
END_TEST

START_TEST(test_sphere_collision_conserves_momentum)
{
    physics_config c = arena_config();
    c.fall_gravity = 0.0f;
    c.ground = 0;
    physics_world *w = physics_world_create(&c);
    physics_body_desc a = {.type = PHYSICS_DYNAMIC, .position = {-1, 2, 0}, .velocity = {4, 0.5f, 0},
                           .mass = 1.0f, .radius = 0.2f, .restitution = 0.8f};
    physics_body_desc b = {.type = PHYSICS_DYNAMIC, .position = {1, 2, 0.05f}, .velocity = {-2, 0, 0},
                           .mass = 3.0f, .radius = 0.2f, .restitution = 0.8f};
    int ia = physics_world_add(w, &a), ib = physics_world_add(w, &b);
    vector p0 = vector_add(vector_scale(a.velocity, a.mass), vector_scale(b.velocity, b.mass));
    for (int i = 0; i < 30; i++) physics_world_advance(w, 1.0f / 60.0f);
    vector va = physics_world_body_velocity(w, ia), vb = physics_world_body_velocity(w, ib);
    vector p1 = vector_add(vector_scale(va, a.mass), vector_scale(vb, b.mass));
    ck_assert_float_eq_tol(p1.x, p0.x, 1e-4f);
    ck_assert_float_eq_tol(p1.y, p0.y, 1e-4f);
    ck_assert_float_eq_tol(p1.z, p0.z, 1e-4f);
    ck_assert_float_lt(va.x, 0.0f);   /* the light one bounced back */
    physics_world_destroy(w);
}
END_TEST

START_TEST(test_contacts_reported)
{
    physics_column col = {3.0f, 0.0f, 0.5f, 0.5f};
    physics_config c = arena_config();
    contact_log log = {0};
    c.columns = &col;
    c.column_count = 1;
    c.on_contact = log_contact;
    c.contact_user = &log;
    physics_world *w = physics_world_create(&c);
    add_ball(w, (vector){0, 0.5f, 0}, (vector){20, 0, 0});    /* column */
    add_ball(w, (vector){0, 0.5f, 3}, (vector){0, 0, 30});    /* +z wall */
    for (int i = 0; i < 20; i++) physics_world_advance(w, 1.0f / 60.0f);
    ck_assert_int_ge(log.n[PHYSICS_CONTACT_COLUMN], 1);
    ck_assert_int_ge(log.n[PHYSICS_CONTACT_WALL], 1);
    ck_assert_int_ge(log.n[PHYSICS_CONTACT_GROUND], 1);
    physics_world_destroy(w);
}
END_TEST

START_TEST(test_disabled_body_is_ignored)
{
    physics_config c = arena_config();
    physics_world *w = physics_world_create(&c);
    int b = add_ball(w, (vector){0, 5, 0}, (vector){1, 0, 0});
    physics_world_set_enabled(w, b, 0);
    for (int i = 0; i < 60; i++) physics_world_advance(w, 1.0f / 60.0f);
    physics_body s = physics_world_body(w, b);
    ck_assert(s.alive && !s.enabled);
    ck_assert_float_eq(s.position.y, 5.0f);
    physics_world_set_enabled(w, b, 1);
    ck_assert_float_eq(physics_world_body(w, b).age, 0.0f);
    physics_world_advance(w, 1.0f / 60.0f);
    ck_assert_float_lt(physics_world_body_position(w, b).y, 5.0f);
    physics_world_destroy(w);
}
END_TEST

/* Same calls, same world: bit-identical state. */
START_TEST(test_deterministic)
{
    physics_world *w[2];
    for (int k = 0; k < 2; k++) {
        physics_config c = arena_config();
        w[k] = physics_world_create(&c);
        for (int i = 0; i < 40; i++)
            add_ball(w[k], (vector){(float)(i % 7) - 3, 1.0f + (float)i * 0.3f, (float)(i % 5) - 2},
                     (vector){(float)(i % 3) * 4 - 4, 0, (float)(i % 4) * 3 - 4});
        for (int s = 0; s < 300; s++) physics_world_advance(w[k], 1.0f / 60.0f);
    }
    for (int i = 0; i < 40; i++) {
        physics_body a = physics_world_body(w[0], i), b = physics_world_body(w[1], i);
        ck_assert_mem_eq(&a, &b, sizeof a);
    }
    physics_world_destroy(w[0]);
    physics_world_destroy(w[1]);
}
END_TEST

START_TEST(test_push_out_columns)
{
    physics_column col = {0.0f, 0.0f, 1.0f, 0.5f};
    physics_config c = arena_config();
    c.columns = &col;
    c.column_count = 1;
    physics_world *w = physics_world_create(&c);
    vector p = {0.5f, 0, 0};
    vector n = physics_world_push_out_columns(w, &p, 0.25f);
    ck_assert_float_eq_tol(p.x, 1.25f, 1e-5f);
    ck_assert_float_eq_tol(n.x, 1.0f, 1e-5f);
    vector q = {5, 0, 5};
    n = physics_world_push_out_columns(w, &q, 0.25f);
    ck_assert_float_eq(n.x, 0.0f);
    ck_assert_float_eq(q.x, 5.0f);
    physics_world_destroy(w);
}
END_TEST

/* --- Static boxes --- */

START_TEST(test_box_side_bounce)
{
    physics_box box = {{3, 0, -2}, {4, 2, 2}, 0.5f};
    physics_config c = arena_config();
    c.fall_gravity = 0.0f;
    c.boxes = &box;
    c.box_count = 1;
    contact_log log = {0};
    c.on_contact = log_contact;
    c.contact_user = &log;
    physics_world *w = physics_world_create(&c);
    int b = add_ball(w, (vector){0, 1, 0}, (vector){5, 0, 0});
    for (int i = 0; i < 60; i++) physics_world_advance(w, 1.0f / 60.0f);
    ck_assert_float_lt(physics_world_body_position(w, b).x, 3.0f - 0.1f);
    ck_assert_float_eq_tol(physics_world_body_velocity(w, b).x, -2.5f, 1e-4f);  /* min(1, 0.5) */
    ck_assert_int_eq(log.n[PHYSICS_CONTACT_BOX], 1);
    ck_assert_int_eq(log.last_other, 0);
    ck_assert_float_eq_tol(log.last_normal.x, -1.0f, 1e-6f);
    physics_world_destroy(w);
}
END_TEST

START_TEST(test_ball_rests_on_box_top)
{
    physics_box box = {{-1, 0, -1}, {1, 1, 1}, 0.5f};
    physics_config c = arena_config();
    c.boxes = &box;
    c.box_count = 1;
    contact_log log = {0};
    c.on_contact = log_contact;
    c.contact_user = &log;
    physics_world *w = physics_world_create(&c);
    int b = add_ball(w, (vector){-0.3f, 3, -0.2f}, (vector){0.2f, 0, 0});
    for (int i = 0; i < 5 * 60; i++) physics_world_advance(w, 1.0f / 60.0f);
    physics_body body = physics_world_body(w, b);
    ck_assert_int_eq(body.sleeping, 1);
    ck_assert_float_eq_tol(body.position.y, 1.0f + 0.1f, 1e-4f);
    ck_assert_int_gt(log.n[PHYSICS_CONTACT_BOX], 0);
    ck_assert_int_eq(log.n[PHYSICS_CONTACT_GROUND], 0);   /* never fell off */
    for (int i = 0; i < 60 * 60; i++) physics_world_advance(w, 1.0f / 60.0f);
    physics_body later = physics_world_body(w, b);
    ck_assert(later.position.x == body.position.x && later.position.y == body.position.y &&
              later.position.z == body.position.z);
    physics_world_destroy(w);
}
END_TEST

START_TEST(test_fast_body_never_tunnels_through_box)
{
    physics_box box = {{-5, 0, 5}, {5, 3, 5.25f}, 0.5f};   /* 25 cm thick */
    physics_config c = arena_config();
    c.fall_gravity = 0.0f;
    c.boxes = &box;
    c.box_count = 1;
    physics_world *w = physics_world_create(&c);
    int b = add_ball(w, (vector){0, 1, 0}, (vector){0, 0, 110});
    for (int i = 0; i < 8; i++) {
        physics_world_advance(w, 1.0f / 60.0f);
        ck_assert_float_le(physics_world_body_position(w, b).z, 5.0f - 0.1f + 1e-4f);
    }
    ck_assert_float_lt(physics_world_body_velocity(w, b).z, 0.0f);
    physics_world_destroy(w);
}
END_TEST

START_TEST(test_box_edge_normal)
{
    /* Aimed diagonally at a vertical edge: the normal points out of the
     * edge, not out of a face. */
    physics_box box = {{-1, 0, -1}, {1, 2, 1}, 1.0f};
    physics_config c = arena_config();
    c.fall_gravity = 0.0f;
    c.boxes = &box;
    c.box_count = 1;
    contact_log log = {0};
    c.on_contact = log_contact;
    c.contact_user = &log;
    physics_world *w = physics_world_create(&c);
    add_ball(w, (vector){4, 1, 4}, (vector){-3, 0, -3});
    for (int i = 0; i < 120 && log.n[PHYSICS_CONTACT_BOX] == 0; i++)
        physics_world_advance(w, 1.0f / 60.0f);
    ck_assert_int_eq(log.n[PHYSICS_CONTACT_BOX], 1);
    ck_assert_float_eq_tol(log.last_normal.x, 0.70710678f, 1e-3f);
    ck_assert_float_eq_tol(log.last_normal.z, 0.70710678f, 1e-3f);
    ck_assert_float_eq_tol(log.last_normal.y, 0.0f, 1e-6f);
    physics_world_destroy(w);
}
END_TEST

START_TEST(test_push_out_boxes)
{
    physics_box box = {{0, 0, 0}, {2, 1, 2}, 0.5f};
    physics_config c = arena_config();
    c.boxes = &box;
    c.box_count = 1;
    physics_world *w = physics_world_create(&c);
    vector p = {2.2f, 0, 1};                       /* overlapping the +x side */
    vector n = physics_world_push_out_boxes(w, &p, 0.5f);
    ck_assert_float_eq_tol(p.x, 2.5f, 1e-6f);
    ck_assert_float_eq_tol(n.x, 1.0f, 1e-6f);
    p = (vector){1.9f, 0, 1.2f};                   /* centre inside: nearest side */
    n = physics_world_push_out_boxes(w, &p, 0.5f);
    ck_assert_float_eq_tol(p.x, 2.5f, 1e-6f);
    ck_assert_float_eq_tol(p.z, 1.2f, 1e-6f);
    p = (vector){5, 0, 5};                         /* clear */
    n = physics_world_push_out_boxes(w, &p, 0.5f);
    ck_assert(p.x == 5 && p.z == 5 && n.x == 0 && n.z == 0);
    physics_world_destroy(w);
}
END_TEST

START_TEST(test_boxes_deterministic)
{
    physics_box boxes[3] = {{{-3, 0, -3}, {-1, 1, 3}, 0.4f},
                            {{1, 0, -1}, {4, 2, 0}, 0.6f},
                            {{-1, 0, 4}, {1, 0.5f, 6}, 0.2f}};
    vector out[2][40];
    for (int run = 0; run < 2; run++) {
        physics_config c = arena_config();
        c.boxes = boxes;
        c.box_count = 3;
        physics_world *w = physics_world_create(&c);
        for (int i = 0; i < 40; i++)
            add_ball(w, (vector){-8.0f + 0.4f * i, 2.0f + 0.1f * (i % 7), -6.0f + 0.3f * i},
                     (vector){(float)(i % 5) - 2.0f, 3.0f, (float)(i % 3) * 4.0f - 4.0f});
        for (int f = 0; f < 600; f++) physics_world_advance(w, 1.0f / 60.0f);
        for (int i = 0; i < 40; i++) out[run][i] = physics_world_body_position(w, i);
        physics_world_destroy(w);
    }
    ck_assert(memcmp(out[0], out[1], sizeof out[0]) == 0);
}
END_TEST

/* ---------- planets ---------- */

/* A planet world: no ground, no walls, no fall_gravity; ground-like
 * settings for landing. */
static physics_config planet_config(const physics_planet *pl, int n) {
    physics_config c = physics_default_config();
    c.max_bodies = 16;
    c.num_threads = 1;
    c.gravity = 0.0f;
    c.merge_on_contact = 0;
    c.collisions = 1;
    c.ground_settle_speed = 1.0f;
    c.ground_grip = 0.7f;
    c.roll_friction = 1.5f;
    c.sleep_speed = 0.1f;
    c.planets = pl;
    c.planet_count = n;
    c.max_substep_dist = 0.05f;
    c.min_substeps = 1;
    c.max_substeps = 256;
    return c;
}

/* Surface gravity at the surface, a quarter of it at twice the radius,
 * summed over planets (cancelling midway between two equal ones). */
START_TEST(test_planet_gravity_field)
{
    physics_planet pl[2] = {{{0, 0, 0}, 10.0f, 12.0f, 0.5f}, {{40, 0, 0}, 10.0f, 12.0f, 0.5f}};
    physics_config c = planet_config(pl, 1);
    physics_world *w = physics_world_create(&c);
    vector g = physics_world_planet_gravity(w, (vector){0, 10, 0});
    ck_assert_float_eq_tol(g.y, -12.0f, 1e-4f);
    g = physics_world_planet_gravity(w, (vector){0, 0, -20});
    ck_assert_float_eq_tol(g.z, 3.0f, 1e-4f);
    physics_world_destroy(w);
    c = planet_config(pl, 2);
    w = physics_world_create(&c);
    g = physics_world_planet_gravity(w, (vector){20, 0, 0});
    ck_assert_float_eq_tol(vector_magnitude(g), 0.0f, 1e-5f);
    physics_world_destroy(w);
    /* No planets: no pull. */
    c = planet_config(NULL, 0);
    w = physics_world_create(&c);
    g = physics_world_planet_gravity(w, (vector){1, 2, 3});
    ck_assert_float_eq_tol(vector_magnitude(g), 0.0f, 1e-9f);
    physics_world_destroy(w);
}
END_TEST

/* Dropped from above a planet (the planet has no up), a ball falls,
 * bounces, settles on the surface and sleeps there, reporting PLANET
 * contacts with the surface normal. */
START_TEST(test_planet_ball_lands_and_sleeps)
{
    physics_planet pl = {{3, -2, 5}, 8.0f, 10.0f, 0.4f};
    physics_config c = planet_config(&pl, 1);
    contact_log log = {0};
    c.on_contact = log_contact;
    c.contact_user = &log;
    physics_world *w = physics_world_create(&c);
    vector dir = vector_normalize((vector){-1, -2, 0.5f});
    int b = add_ball(w, vector_add(pl.center, vector_scale(dir, 12.0f)), (vector){0.5f, 0, 0.3f});
    for (int i = 0; i < 60 * 10; i++) physics_world_advance(w, 1.0f / 60.0f);
    physics_body s = physics_world_body(w, b);
    ck_assert(s.sleeping);
    ck_assert_float_eq_tol(vector_magnitude(vector_sub(s.position, pl.center)), 8.1f, 1e-3f);
    ck_assert_int_gt(log.n[PHYSICS_CONTACT_PLANET], 0);
    ck_assert_int_eq(log.last_other, 0);
    vector n = vector_normalize(vector_sub(s.position, pl.center));
    ck_assert_float_ge(vector_dot(log.last_normal, n), 0.99f);
    physics_world_destroy(w);
}
END_TEST

/* At circular-orbit speed, without collisions, a body keeps its distance
 * for a whole orbit and comes back to where it started. */
START_TEST(test_planet_orbit)
{
    physics_planet pl = {{0, 0, 0}, 10.0f, 12.0f, 0.4f};
    physics_config c = planet_config(&pl, 1);
    c.collisions = 0;
    physics_world *w = physics_world_create(&c);
    float r = 15.0f, mu = 12.0f * 10.0f * 10.0f;
    float v = sqrtf(mu / r), period = 2.0f * (float)M_PI * sqrtf(r * r * r / mu);
    int b = add_ball(w, (vector){r, 0, 0}, (vector){0, 0, v});
    int n = (int)(period * 240.0f + 0.5f);
    float lo = r, hi = r;
    for (int i = 0; i < n; i++) {
        physics_world_advance(w, 1.0f / 240.0f);
        float d = vector_magnitude(physics_world_body_position(w, b));
        lo = fminf(lo, d);
        hi = fmaxf(hi, d);
    }
    ck_assert_float_ge(lo, r * 0.99f);
    ck_assert_float_le(hi, r * 1.01f);
    ck_assert_float_le(vector_magnitude(vector_sub(physics_world_body_position(w, b),
                                                   (vector){r, 0, 0})), 0.3f);
    physics_world_destroy(w);
}
END_TEST

/* A ball set rolling on the surface follows it (stays on it, doesn't
 * lose speed to grip every substep), slows by rolling friction and
 * sleeps. */
START_TEST(test_planet_rolling)
{
    physics_planet pl = {{0, 0, 0}, 14.0f, 12.0f, 0.4f};
    physics_config c = planet_config(&pl, 1);
    physics_world *w = physics_world_create(&c);
    int b = add_ball(w, (vector){0, 14.1f, 0}, (vector){0, 0, 4.0f});
    physics_world_advance(w, 1.0f / 60.0f);
    float worst = 0.0f, travelled = 0.0f;
    vector last = physics_world_body_position(w, b);
    /* Rolling friction 1.5/s: 4 m/s falls to e^-1.5 * 4 = 0.9 in a second. */
    for (int i = 0; i < 60; i++) {
        physics_world_advance(w, 1.0f / 60.0f);
        vector p = physics_world_body_position(w, b);
        worst = fmaxf(worst, fabsf(vector_magnitude(p) - 14.1f));
        travelled += vector_magnitude(vector_sub(p, last));
        last = p;
    }
    ck_assert_float_le(worst, 0.01f);
    ck_assert_float_ge(travelled, 1.6f);   /* integral of 4 e^-1.5t over 1 s = 2.07 */
    ck_assert_float_le(travelled, 2.5f);
    for (int i = 0; i < 600; i++) physics_world_advance(w, 1.0f / 60.0f);
    ck_assert(physics_world_body(w, b).sleeping);
    physics_world_destroy(w);
}
END_TEST

/* Fast at a planet: never ends up inside it. */
START_TEST(test_planet_no_tunnelling)
{
    physics_planet pl = {{0, 0, 0}, 3.0f, 10.0f, 0.4f};
    physics_config c = planet_config(&pl, 1);
    physics_world *w = physics_world_create(&c);
    int b = add_ball(w, (vector){0, 0, 20}, (vector){0.2f, 0, -110.0f});
    for (int i = 0; i < 120; i++) {
        physics_world_advance(w, 1.0f / 60.0f);
        ck_assert_float_ge(vector_magnitude(physics_world_body_position(w, b)), 3.1f - 1e-3f);
    }
    physics_world_destroy(w);
}
END_TEST

/* Tides: a small planet next to a big one pulls a ball on the big one's
 * surface sideways. Speed-proportional rolling friction alone only slows
 * it to a terminal crawl; rolling resistance (pull pressing it in x k)
 * beats a weaker sideways pull and lets it come to rest. */
static int ends_asleep(float resistance, float seconds) {
    physics_planet pl[2] = {{{0, 0, 0}, 14.0f, 12.0f, 0.4f}, {{0, 25, 20}, 7.0f, 9.0f, 0.4f}};
    physics_config c = planet_config(pl, 2);
    c.roll_resistance = resistance;
    physics_world *w = physics_world_create(&c);
    /* On the big planet, off to the side of the small one. */
    vector n = vector_normalize((vector){1, 0.3f, 0});
    int b = add_ball(w, vector_scale(n, 14.1f), (vector){0, 0, 0.5f});
    for (int i = 0; i < (int)(seconds * 60.0f); i++) physics_world_advance(w, 1.0f / 60.0f);
    int asleep = physics_world_body(w, b).sleeping;
    physics_world_destroy(w);
    return asleep;
}

START_TEST(test_planet_tide_needs_resistance)
{
    ck_assert(!ends_asleep(0.0f, 20.0f));
    ck_assert(ends_asleep(0.15f, 5.0f));
}
END_TEST

Suite *physics_suite(void) {
    Suite *s = suite_create("Physics");

    TCase *tc_life = tcase_create("Lifecycle");
    tcase_add_test(tc_life, test_default_config);
    tcase_add_test(tc_life, test_create_destroy);
    tcase_add_test(tc_life, test_add_until_full);
    tcase_add_test(tc_life, test_remove_frees_slot);
    tcase_add_test(tc_life, test_clear);
    suite_add_tcase(s, tc_life);

    TCase *tc_sim = tcase_create("Simulation");
    tcase_add_test(tc_sim, test_two_body_attraction);
    tcase_add_test(tc_sim, test_merge_on_contact);
    tcase_add_test(tc_sim, test_softening_without_merge);
    tcase_add_test(tc_sim, test_boundary_reflection);
    suite_add_tcase(s, tc_sim);

    TCase *tc_col = tcase_create("Collisions");
    tcase_add_test(tc_col, test_ground_bounce_restitution);
    tcase_add_test(tc_col, test_rolling_grip_independent_of_substeps);
    tcase_add_test(tc_col, test_grip_applies_on_landing);
    tcase_add_test(tc_col, test_ball_comes_to_rest_and_stays);
    tcase_add_test(tc_col, test_fast_body_never_tunnels);
    tcase_add_test(tc_col, test_sphere_collision_conserves_momentum);
    tcase_add_test(tc_col, test_contacts_reported);
    tcase_add_test(tc_col, test_disabled_body_is_ignored);
    tcase_add_test(tc_col, test_deterministic);
    tcase_add_test(tc_col, test_push_out_columns);
    suite_add_tcase(s, tc_col);

    TCase *tc_box = tcase_create("Boxes");
    tcase_add_test(tc_box, test_box_side_bounce);
    tcase_add_test(tc_box, test_ball_rests_on_box_top);
    tcase_add_test(tc_box, test_fast_body_never_tunnels_through_box);
    tcase_add_test(tc_box, test_box_edge_normal);
    tcase_add_test(tc_box, test_push_out_boxes);
    tcase_add_test(tc_box, test_boxes_deterministic);
    suite_add_tcase(s, tc_box);

    TCase *tc_planet = tcase_create("planets");
    tcase_add_test(tc_planet, test_planet_gravity_field);
    tcase_add_test(tc_planet, test_planet_ball_lands_and_sleeps);
    tcase_add_test(tc_planet, test_planet_orbit);
    tcase_add_test(tc_planet, test_planet_rolling);
    tcase_add_test(tc_planet, test_planet_no_tunnelling);
    tcase_add_test(tc_planet, test_planet_tide_needs_resistance);
    suite_add_tcase(s, tc_planet);

    return s;
}

int main(void) {
    SRunner *sr = srunner_create(physics_suite());
    srunner_run_all(sr, CK_NORMAL);
    int nf = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (nf == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
