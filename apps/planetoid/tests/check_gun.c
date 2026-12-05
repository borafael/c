/* The sphere gun: firing spends ammo at the cooldown rate, shots leave
 * along the view at SHOT_SPEED, land and come to rest on the planet,
 * bounce off boulders, come back around the planet (and hit you: the
 * rules are the same for everyone), hurt and shove whoever they hit, are
 * picked up by walking into them, and lost or dropped ones stay in play:
 * the number of balls never changes. */
#include <check.h>
#include <math.h>
#include <stdlib.h>

#include "gun.h"

#define DT (1.0f / 60.0f)

static world w;
static gun g;

static void setup_bare(float r, float grav) {
    world_init_bare(&w, (vector){0, 0, 0}, r, grav, (vector){0, 1, 0}, (vector){0, 0, 1});
    ck_assert_int_eq(gun_init(&g, &w), 0);
}

static void step(int fire, float seconds) {
    input none = {0};
    for (int i = 0; i < (int)(seconds / DT + 0.5f); i++) {
        world_update(&w, &none, DT);
        gun_update1(&g, &w, fire, DT);
    }
}

static int out_in_world(void) {
    int n = 0;
    for (int i = 0; i < g.n_balls; i++) {
        vector p;
        int rest;
        n += gun_ball(&g, i, &p, &rest, NULL);
    }
    return n;
}

START_TEST(test_fire_rate_and_ammo)
{
    setup_bare(14.0f, 12.0f);
    w.pl.pitch = 0.6f;   /* up and away: nothing comes back within a second */
    ck_assert_int_eq(g.ammo[0], MAG_SIZE);
    step(1, 1.0f);
    /* One at once, then one per cooldown. */
    int expect = 1 + (int)(1.0f / FIRE_COOLDOWN);
    ck_assert_int_ge(g.shots, expect - 1);
    ck_assert_int_le(g.shots, expect + 1);
    ck_assert_int_eq(g.ammo[0], MAG_SIZE - g.shots);
    ck_assert_int_eq(out_in_world(), g.shots);
    gun_free(&g);
}
END_TEST

START_TEST(test_empty_gun_does_nothing)
{
    setup_bare(14.0f, 12.0f);
    w.pl.pitch = 1.2f;
    /* The cooldown runs in whole frames: 0.12 s is 8 frames at 60 Hz. */
    step(1, ceilf(FIRE_COOLDOWN / DT) * DT * (MAG_SIZE + 10));
    ck_assert_int_eq(g.shots, MAG_SIZE);
    ck_assert_int_le(g.ammo[0], 1);   /* maybe one came back down already */
    gun_free(&g);
}
END_TEST

/* The first shot leaves from the muzzle at SHOT_SPEED, aimed to cross
 * the crosshair line CONVERGE metres out. */
START_TEST(test_shot_velocity)
{
    setup_bare(14.0f, 12.0f);
    w.pl.pitch = 0.3f;
    vector look = player_look(&w), muzzle = gun_muzzle(&w);
    vector want = vector_normalize(vector_sub(vector_add(player_eye(&w), vector_scale(look, CONVERGE)), muzzle));
    gun_update1(&g, &w, 1, 0.0f);   /* fire without advancing time */
    int found = 0;
    for (int i = 0; i < g.n_balls; i++) {
        physics_body b = physics_world_body(g.phys, g.ball[i]);
        if (!b.enabled) continue;
        found = 1;
        ck_assert_float_le(vector_magnitude(vector_sub(b.position, muzzle)), 1e-4f);
        ck_assert_float_eq_tol(vector_magnitude(b.velocity), SHOT_SPEED, 1e-3f);
        ck_assert_float_ge(vector_dot(vector_normalize(b.velocity), want), cosf(SPREAD * 1.01f));
        /* And it's close to the view: within ~2 degrees. */
        ck_assert_float_ge(vector_dot(vector_normalize(b.velocity), look), cosf(0.035f));
    }
    ck_assert(found);
    gun_free(&g);
}
END_TEST

/* Shooting mid-jump: the shot goes where you point, not bent by your own
 * motion (regression: shots used to inherit the shooter's velocity, a
 * jump bent them ~27 degrees). */
START_TEST(test_jump_shot_goes_where_you_aim)
{
    setup_bare(14.0f, 12.0f);
    input hop = {.jump = 1, .move_f = 1};
    world_update(&w, &hop, DT);
    input fwd = {.move_f = 1};
    for (int k = 0; k < 10; k++) world_update(&w, &fwd, DT);
    ck_assert(!w.pl.grounded);
    ck_assert_float_gt(vector_magnitude(w.pl.v), 5.0f);
    vector look = player_look(&w);
    gun_update1(&g, &w, 1, 0.0f);
    for (int i = 0; i < g.n_balls; i++) {
        physics_body b = physics_world_body(g.phys, g.ball[i]);
        if (!b.enabled) continue;
        ck_assert_float_ge(vector_dot(vector_normalize(b.velocity), look), cosf(0.035f));
    }
    gun_free(&g);
}
END_TEST

/* Fired at the ground a few metres ahead: it lands, rolls, sleeps on the
 * surface; walking over to it picks it up. */
START_TEST(test_land_rest_and_pickup)
{
    setup_bare(14.0f, 12.0f);
    w.pl.pitch = -0.5f;
    gun_update1(&g, &w, 1, DT);
    step(0, 6.0f);
    vector p = {0};
    int rest = 0, idx = -1;
    for (int i = 0; i < g.n_balls && idx < 0; i++)
        if (gun_ball(&g, i, &p, &rest, NULL)) idx = i;
    ck_assert_int_ge(idx, 0);
    ck_assert(rest);
    ck_assert_float_eq_tol(vector_magnitude(p), 14.0f + BALL_R, 1e-3f);
    ck_assert_int_eq(g.ammo[0], MAG_SIZE - 1);
    /* Walk toward it (it's straight ahead) until it's picked up. */
    input walk = {.move_f = 1};
    for (int i = 0; i < 60 * 6 && g.ammo[0] < MAG_SIZE; i++) {
        world_update(&w, &walk, DT);
        gun_update1(&g, &w, 0, DT);
    }
    ck_assert_int_eq(g.ammo[0], MAG_SIZE);
    ck_assert_int_eq(g.pickups, 1);
    gun_free(&g);
}
END_TEST

/* What goes around comes around: a level shot (under escape speed) flies
 * an ellipse round the planet and back to where it was fired, after one
 * period: past the muzzle, or into your own head. Kepler:
 * period = 2 pi sqrt(a^3 / mu), 1/a = 2/r - v^2/mu. */
START_TEST(test_shot_comes_back_around)
{
    setup_bare(14.0f, 12.0f);
    vector m = gun_muzzle(&w);
    float r = vector_magnitude(m), mu = 12.0f * 14.0f * 14.0f;
    float a = 1.0f / (2.0f / r - SHOT_SPEED * SHOT_SPEED / mu);
    float period = 2.0f * (float)M_PI * sqrtf(a * a * a / mu);
    gun_update1(&g, &w, 1, DT);
    int k = -1;
    for (int i = 0; i < g.n_balls && k < 0; i++)
        if (physics_world_body(g.phys, g.ball[i]).enabled) k = i;
    ck_assert_int_ge(k, 0);
    float closest = 1e9f, when = 0.0f, t = DT;
    while (t < period * 1.2f && g.hit_count == 0) {
        step(0, DT);
        t += DT;
        if (t < period * 0.5f) continue;
        float d = vector_magnitude(vector_sub(physics_world_body(g.phys, g.ball[k]).position, m));
        if (d < closest) { closest = d; when = t; }
    }
    if (g.hit_count) {   /* it got you */
        ck_assert_int_eq(g.hits[0].victim, 0);
        ck_assert_int_eq(g.hits[0].shooter, 0);
        when = t;
    } else {
        ck_assert_float_le(closest, 0.5f);
    }
    ck_assert_float_ge(when, period * 0.95f);
    ck_assert_float_le(when, period * 1.05f);
    gun_free(&g);
}
END_TEST

/* Your own shot, once it's clear of the muzzle, hurts you like anyone's. */
START_TEST(test_own_shot_hurts)
{
    setup_bare(14.0f, 12.0f);
    w.pl.pitch = 0.4f;
    gun_update1(&g, &w, 1, DT);
    step(0, 0.5f);   /* older than SELF_SAFE_AGE now */
    int k = -1;
    for (int i = 0; i < g.n_balls && k < 0; i++)
        if (physics_world_body(g.phys, g.ball[i]).enabled) k = i;
    ck_assert_int_ge(k, 0);
    /* Bring it back at you. */
    vector body = agent_body(&w, 0), from = vector_add(body, (vector){0, 0, 3});
    physics_world_set_position(g.phys, g.ball[k], from);
    physics_world_set_velocity(g.phys, g.ball[k], (vector){0, 0, -12});
    for (int f = 0; f < 30 && g.hit_count == 0; f++) step(0, DT);
    ck_assert_int_eq(g.hit_count, 1);
    ck_assert_int_eq(g.hits[0].victim, 0);
    ck_assert_int_eq(g.hits[0].shooter, 0);
    ck_assert_float_lt(w.pl.hp, AGENT_HP - HIT_DAMAGE * 8.0f);
    gun_free(&g);
}
END_TEST

/* Two agents face to face on one planet: a shot hurts the other one
 * (about HIT_DAMAGE x speed), shoves it away, and names the shooter. */
START_TEST(test_hit_hurts_and_shoves)
{
    world_init_bare(&w, (vector){0, 0, 0}, 14.0f, 12.0f, (vector){0, 1, 0}, (vector){0, 0, 1});
    /* The other one 4 m ahead, facing back. */
    vector n = vector_normalize((vector){0, 14.0f, 4.0f});
    int b = world_add_agent(&w, 0, n, (vector){0, 0, -1});
    ck_assert_int_eq(gun_init(&g, &w), 0);
    ck_assert_int_eq(g.n_balls, 2 * MAG_SIZE);
    ck_assert_int_eq(g.ammo[b], MAG_SIZE);
    /* Aim at its body. */
    /* At its eye: the ball drops ~0.5 m over 4 m and hits the body. */
    vector to = vector_normalize(vector_sub(agent_eye(&w, b), gun_muzzle(&w)));
    w.pl.pitch = asinf(vector_dot(to, player_view_up(&w)));
    gun_update1(&g, &w, 1, DT);
    for (int k = 0; k < 60 && g.hit_count == 0; k++) step(0, DT);
    ck_assert_int_eq(g.hit_count, 1);
    ck_assert_int_eq(g.hits[0].victim, b);
    ck_assert_int_eq(g.hits[0].shooter, 0);
    ck_assert_float_le(w.ag[b].hp, AGENT_HP - HIT_DAMAGE * 10.0f);
    ck_assert_float_ge(w.ag[b].hp, AGENT_HP - HIT_DAMAGE * 16.0f);
    ck_assert_float_eq(w.pl.hp, AGENT_HP);
    /* Shoved away from the shooter. */
    vector away = vector_normalize(vector_sub(agent_body(&w, b), agent_body(&w, 0)));
    ck_assert_float_gt(vector_dot(w.ag[b].v, away), 0.0f);
    gun_free(&g);
}
END_TEST

/* A fresh shot can't hit the one who fired it while it leaves the
 * muzzle, even straight down at your own feet. */
START_TEST(test_no_self_hit_at_the_muzzle)
{
    setup_bare(14.0f, 12.0f);
    w.pl.pitch = -PITCH_LIMIT;
    for (int k = 0; k < 10; k++) step(1, DT);
    ck_assert_float_eq(w.pl.hp, AGENT_HP);
    gun_free(&g);
}
END_TEST

/* Anyone picks up a slow ball, not just whoever fired it; dropping
 * everything on death, and lost balls, keep the total. */
static int total_balls(void) {
    int n = 0;
    for (int i = 0; i < w.n_agents; i++) n += g.ammo[i];
    return n + out_in_world();
}

START_TEST(test_balls_are_conserved)
{
    world_init_bare(&w, (vector){0, 0, 0}, 14.0f, 12.0f, (vector){0, 1, 0}, (vector){0, 0, 1});
    vector n = vector_normalize((vector){0, 14.0f, 2.5f});
    int b = world_add_agent(&w, 0, n, (vector){0, 0, 1});
    ck_assert_int_eq(gun_init(&g, &w), 0);
    ck_assert_int_eq(total_balls(), 2 * MAG_SIZE);
    /* Agent 0 lobs some short shots that roll toward agent b. */
    w.pl.pitch = -0.35f;
    for (int k = 0; k < 30; k++) { step(k < 15, DT); ck_assert_int_eq(total_balls(), 2 * MAG_SIZE); }
    step(0, 8.0f);
    ck_assert_int_eq(total_balls(), 2 * MAG_SIZE);
    /* b dies: its balls fall out, still in play. */
    int carried = g.ammo[b];
    gun_drop_all(&g, &w, b);
    ck_assert_int_eq(g.ammo[b], 0);
    ck_assert_int_ge(out_in_world(), carried);
    ck_assert_int_eq(total_balls(), 2 * MAG_SIZE);
    step(0, 3.0f);
    ck_assert_int_eq(total_balls(), 2 * MAG_SIZE);
    gun_free(&g);
}
END_TEST

/* A boulder in the line of fire: the ball bounces off, never inside. */
START_TEST(test_balls_bounce_off_boulders)
{
    world_init_bare(&w, (vector){0, 0, 0}, 14.0f, 12.0f, (vector){0, 1, 0}, (vector){0, 0, 1});
    vector n = vector_normalize((vector){0, 14.0f, 4.0f});
    w.props[w.n_props++] = (prop){PROP_BOULDER, 0, vector_scale(n, 14.0f + 1.0f), n, 1.2f, 0};
    ck_assert_int_eq(gun_init(&g, &w), 0);
    w.pl.pitch = -0.02f;
    gun_update1(&g, &w, 1, DT);
    for (int k = 0; k < 120; k++) {
        step(0, DT);
        for (int i = 0; i < g.n_balls; i++) {
            vector p;
            int rest;
            if (!gun_ball(&g, i, &p, &rest, NULL)) continue;
            ck_assert_float_ge(vector_magnitude(vector_sub(p, w.props[0].p)), 1.2f + BALL_R - 1e-3f);
        }
    }
    ck_assert_int_gt(g.bounces, 0);
    gun_free(&g);
}
END_TEST

/* Escaping balls are dropped back on home, in play, not lost. */
START_TEST(test_lost_balls_come_home)
{
    setup_bare(14.0f, 12.0f);
    gun_update1(&g, &w, 1, DT);
    for (int i = 0; i < g.n_balls; i++)
        if (physics_world_body(g.phys, g.ball[i]).enabled)
            physics_world_set_velocity(g.phys, g.ball[i], (vector){0, 60, 0});
    step(0, 4.0f);
    ck_assert_int_eq(g.recycled, 1);
    ck_assert_int_eq(out_in_world() + g.ammo[0], MAG_SIZE);
    step(0, 6.0f);
    for (int i = 0; i < g.n_balls; i++) {
        vector p;
        int rest;
        if (gun_ball(&g, i, &p, &rest, NULL))
            ck_assert_float_eq_tol(vector_magnitude(p), 14.0f + BALL_R, 1e-2f);
    }
    gun_free(&g);
}
END_TEST

/* A ball put into a circular orbit never touches anything: after
 * BALL_AIR_MAX it's let down onto the planet beneath it, in play. */
START_TEST(test_orbiting_ball_comes_down)
{
    setup_bare(14.0f, 12.0f);
    w.pl.pitch = 1.0f;
    gun_update1(&g, &w, 1, DT);
    int k = -1;
    for (int i = 0; i < g.n_balls && k < 0; i++)
        if (physics_world_body(g.phys, g.ball[i]).enabled) k = i;
    float r = 25.0f, v = sqrtf(12.0f * 14.0f * 14.0f / r);
    physics_world_set_position(g.phys, g.ball[k], (vector){r, 0, 0});
    physics_world_set_velocity(g.phys, g.ball[k], (vector){0, 0, v});
    step(0, BALL_AIR_MAX - 1.0f);
    ck_assert_int_eq(g.grounded_out, 0);
    ck_assert_float_gt(vector_magnitude(physics_world_body(g.phys, g.ball[k]).position), 20.0f);
    step(0, 6.0f);
    ck_assert_int_eq(g.grounded_out, 1);
    ck_assert_float_eq_tol(vector_magnitude(physics_world_body(g.phys, g.ball[k]).position), 14.0f + BALL_R, 0.05f);
    ck_assert_int_eq(out_in_world() + g.ammo[0], MAG_SIZE);
    gun_free(&g);
}
END_TEST

static Suite *gun_suite(void) {
    Suite *s = suite_create("gun");
    TCase *tc = tcase_create("gun");
    tcase_set_timeout(tc, 60);
    tcase_add_test(tc, test_fire_rate_and_ammo);
    tcase_add_test(tc, test_empty_gun_does_nothing);
    tcase_add_test(tc, test_shot_velocity);
    tcase_add_test(tc, test_jump_shot_goes_where_you_aim);
    tcase_add_test(tc, test_land_rest_and_pickup);
    tcase_add_test(tc, test_shot_comes_back_around);
    tcase_add_test(tc, test_balls_bounce_off_boulders);
    tcase_add_test(tc, test_lost_balls_come_home);
    tcase_add_test(tc, test_own_shot_hurts);
    tcase_add_test(tc, test_hit_hurts_and_shoves);
    tcase_add_test(tc, test_no_self_hit_at_the_muzzle);
    tcase_add_test(tc, test_balls_are_conserved);
    tcase_add_test(tc, test_orbiting_ball_comes_down);
    suite_add_tcase(s, tc);
    return s;
}

int main(void) {
    SRunner *r = srunner_create(gun_suite());
    srunner_run_all(r, CK_NORMAL);
    int failed = srunner_ntests_failed(r);
    srunner_free(r);
    return failed == 0 ? 0 : 1;
}
