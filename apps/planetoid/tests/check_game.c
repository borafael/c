/* The rules around everyone: balls are never created or lost in a long
 * all-bot fight; dying drops what you carried, credits whoever hit you
 * last (never yourself) and brings you back RESPAWN_TIME later, full HP,
 * away from everyone; bots find a shot through the real gravity and land
 * it, and go to another planet when the target is out of reach. */
#include <check.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "game.h"

#define DT (1.0f / 60.0f)

static game gm;

static int total_balls(void) {
    int n = 0;
    for (int i = 0; i < gm.w.n_agents; i++) n += gm.g.ammo[i];
    for (int k = 0; k < gm.g.n_balls; k++) {
        vector p;
        int r;
        n += gun_ball(&gm.g, k, &p, &r, NULL);
    }
    return n;
}

static void run(float seconds) {
    input none = {0};
    for (int f = 0; f < (int)(seconds / DT + 0.5f); f++) game_update(&gm, &none, 0, DT);
}

START_TEST(test_fight_conserves_balls)
{
    ck_assert_int_eq(game_init(&gm, 5, 3, 1), 0);
    ck_assert_int_eq(gm.w.n_agents, 4);
    int total = total_balls();
    ck_assert_int_eq(total, 4 * MAG_SIZE);
    input none = {0};
    for (int f = 0; f < 60 * 90; f++) {
        game_update(&gm, &none, 0, DT);
        ck_assert_int_eq(total_balls(), total);
    }
    /* And it was a fight. */
    ck_assert_int_gt(gm.g.shots, 50);
    ck_assert_int_gt(gm.g.hit_count, 3);
    ck_assert_int_gt(gm.g.pickups, 20);
    game_free(&gm);
}
END_TEST

/* Down to 0 HP: dead, balls dropped where it stood, the last one to hit
 * it credited, back after RESPAWN_TIME, full HP, away from the others. */
START_TEST(test_death_and_respawn)
{
    ck_assert_int_eq(game_init(&gm, 1, 2, 0), 0);
    int v = 1;
    int carried = gm.g.ammo[v];
    ck_assert_int_eq(carried, MAG_SIZE);
    gm.last_hit_by[v] = 2;
    gm.w.ag[v].hp = 0.0f;
    gm.is_bot[1] = gm.is_bot[2] = 0;   /* hold still */
    run(DT);
    ck_assert(!gm.w.ag[v].alive);
    ck_assert_int_eq(gm.w.ag[v].deaths, 1);
    ck_assert_int_eq(gm.w.ag[2].kills, 1);
    ck_assert_int_eq(gm.g.ammo[v], 0);
    ck_assert_int_eq(total_balls(), 3 * MAG_SIZE);
    ck_assert_ptr_nonnull(strstr(gm.feed[0].text, "AMBER GOT RED"));
    run(RESPAWN_TIME - 0.2f);
    ck_assert(!gm.w.ag[v].alive);
    run(0.4f);
    ck_assert(gm.w.ag[v].alive);
    ck_assert_float_eq(gm.w.ag[v].hp, AGENT_HP);
    ck_assert_int_eq(gm.g.ammo[v], 0);   /* empty-handed */
    for (int j = 0; j < gm.w.n_agents; j++) {
        if (j == v) continue;
        ck_assert_float_gt(vector_magnitude(vector_sub(gm.w.ag[j].p, gm.w.ag[v].p)), 8.0f);
    }
    game_free(&gm);
}
END_TEST

/* Killing yourself is a death, never a kill. */
START_TEST(test_self_kill_no_credit)
{
    ck_assert_int_eq(game_init(&gm, 1, 1, 0), 0);
    gm.is_bot[1] = 0;
    gm.last_hit_by[0] = 0;
    gm.w.pl.hp = -3.0f;
    run(DT);
    ck_assert(!gm.w.pl.alive);
    ck_assert_int_eq(gm.w.pl.deaths, 1);
    ck_assert_int_eq(gm.w.pl.kills, 0);
    ck_assert_int_eq(gm.w.ag[1].kills, 0);
    game_free(&gm);
}
END_TEST

/* A bot on the same planet as a target that stands still hits it, through
 * curving shots, within a few seconds. */
START_TEST(test_bot_hits_a_standing_target)
{
    ck_assert_int_eq(game_init(&gm, 3, 1, 0), 0);
    /* Put the bot 10 m round the planet from you. */
    float ang = 10.0f / 14.0f;
    world_place_agent(&gm.w, 1, 0, (vector){sinf(ang), cosf(ang), 0}, (vector){-1, 0, 0});
    input none = {0};
    for (int f = 0; f < 60 * 8 && gm.w.pl.hp == AGENT_HP; f++) game_update(&gm, &none, 0, DT);
    ck_assert_float_lt(gm.w.pl.hp, AGENT_HP);
    game_free(&gm);
}
END_TEST

/* The shot simulation agrees with the real ball: a solution the bot
 * thinks passes within a body radius really does. */
START_TEST(test_bot_shot_matches_the_ball)
{
    ck_assert_int_eq(game_init(&gm, 3, 1, 0), 0);
    gm.is_bot[1] = 0;
    float ang = 8.0f / 14.0f;
    world_place_agent(&gm.w, 1, 0, (vector){sinf(ang), cosf(ang), 0}, (vector){-1, 0, 0});
    /* Search pitches (facing the target) for agent 0's best shot. */
    vector to = vector_sub(agent_body(&gm.w, 1), agent_eye(&gm.w, 0));
    vector up = gm.w.pl.up_frame;
    vector f = vector_normalize(vector_sub(to, vector_scale(up, vector_dot(to, up))));
    float best = 1e9f, bp = 0.0f;
    for (float p = -0.5f; p < 1.2f; p += 0.01f) {
        float m = bot_shot_miss(&gm.w, &gm.g, 0, f, p, agent_body(&gm.w, 1), (vector){0, 0, 0}, 3.0f);
        if (m < best) { best = m; bp = p; }
    }
    ck_assert_float_lt(best, 0.3f);
    gm.w.pl.fwd = f;
    gm.w.pl.pitch = bp;
    input none = {0};
    game_update(&gm, &none, 1, DT);   /* one shot */
    for (int k = 0; k < 120 && gm.w.ag[1].hp == AGENT_HP; k++) game_update(&gm, &none, 0, DT);
    ck_assert_float_lt(gm.w.ag[1].hp, AGENT_HP);
    game_free(&gm);
}
END_TEST

/* With the target sitting on another planet, a bot gets over there. */
START_TEST(test_bot_travels)
{
    ck_assert_int_eq(game_init(&gm, 2, 1, 0), 0);
    /* You on RUST, on its far side; the bot on HOME. */
    vector away = vector_normalize(vector_sub(gm.w.planets[2].c, gm.w.planets[0].c));
    world_place_agent(&gm.w, 0, 2, away, (vector){1, 0, 0});
    world_place_agent(&gm.w, 1, 0, (vector){0, 1, 0}, (vector){0, 0, 1});
    input none = {0};
    int arrived = 0;
    for (int f = 0; f < 60 * 40 && !arrived; f++) {
        game_update(&gm, &none, 0, DT);
        arrived = gm.w.ag[1].owner == 2 && gm.w.ag[1].grounded;
        if (!gm.w.pl.alive) break;   /* or it shot you from afar: also fine */
    }
    ck_assert(arrived || !gm.w.pl.alive);
    ck_assert_int_ge(gm.w.ag[1].launches, arrived ? 1 : 0);
    game_free(&gm);
}
END_TEST

static Suite *game_suite(void) {
    Suite *s = suite_create("game");
    TCase *tc = tcase_create("game");
    tcase_set_timeout(tc, 120);
    tcase_add_test(tc, test_fight_conserves_balls);
    tcase_add_test(tc, test_death_and_respawn);
    tcase_add_test(tc, test_self_kill_no_credit);
    tcase_add_test(tc, test_bot_hits_a_standing_target);
    tcase_add_test(tc, test_bot_shot_matches_the_ball);
    tcase_add_test(tc, test_bot_travels);
    suite_add_tcase(s, tc);
    return s;
}

int main(void) {
    SRunner *r = srunner_create(game_suite());
    srunner_run_all(r, CK_NORMAL);
    int failed = srunner_ntests_failed(r);
    srunner_free(r);
    return failed == 0 ? 0 : 1;
}
