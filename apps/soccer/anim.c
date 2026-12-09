#include "anim.h"

#include <math.h>

#define TOP_SPEED   8.2f      /* sprinting outfielder, m/s: full run cycle */
#define TAU         6.2831853f

static float clamp01(float x) { return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x; }
static float smooth(float x) { x = clamp01(x); return x * x * (3.0f - 2.0f * x); }

/* ----------------------------------------------------------------- Clips
 * A clip is a few timed poses; between them the pose is interpolated, and
 * after `hold` seconds the whole clip fades back into whatever the player
 * is otherwise doing, by the last key's time. */

typedef struct { float t; figure_pose pose; } key;
typedef struct { const key *keys; int n; float hold; } clip;

#define CLIP(k, hold) {(k), (int)(sizeof(k) / sizeof((k)[0])), (hold)}

/* Right foot. Keyed from the moment the ball leaves (the swing before it
 * is the wind-up pose below). */
static const key KICK_KEYS[] = {
    {0.00f, {.lean = -6, .hip = {-8, 72}, .knee = {14, 12}, .shoulder = {30, -28},
             .elbow = {20, 20}, .splay = {45, 35}}},
    {0.16f, {.lean = -10, .hip = {-4, 92}, .knee = {18, 4}, .shoulder = {36, -34},
             .elbow = {24, 24}, .splay = {52, 42}}},
    {0.45f, {.lean = 2, .hip = {4, 10}, .knee = {8, 20}, .shoulder = {0, 0},
             .elbow = {15, 15}, .splay = {12, 12}}},
};
static const clip KICK = CLIP(KICK_KEYS, 0.24f);

/* Both hands from behind the head, over and forward. */
static const key THROW_KEYS[] = {
    {0.00f, {.lean = -4, .hip = {14, -10}, .knee = {6, 14}, .shoulder = {150, 150},
             .elbow = {12, 12}, .splay = {12, 12}}},
    {0.14f, {.lean = 12, .hip = {16, -12}, .knee = {8, 18}, .shoulder = {80, 80},
             .elbow = {8, 8}, .splay = {12, 12}}},
    {0.50f, {.lean = 4, .hip = {4, -4}, .knee = {6, 6}, .shoulder = {0, 0},
             .elbow = {15, 15}, .splay = {10, 10}}},
};
static const clip THROW = CLIP(THROW_KEYS, 0.25f);

/* Feet first along the grass, leaning back on one arm. */
static const figure_pose SLIDE_POSE = {
    .lean = -18, .hip = {82, 42}, .knee = {0, 80}, .shoulder = {-55, 25}, .elbow = {20, 35},
    .splay = {35, 40}, .pitch = -64,
};
#define SLIDE_GETUP 0.30f      /* s to get back up after the lunge */

/* Keeper dive, toward its right (mirrored for the left): body on its
 * side, arms stretched past the head, legs trailing. */
static const figure_pose DIVE_POSE = {
    .hip = {6, -6}, .knee = {12, 28}, .shoulder = {172, 165}, .elbow = {4, 4},
    .splay = {14, 14}, .roll = 80,
};
#define DIVE_TIP    0.12f      /* s to tip over after take-off */
#define DIVE_GETUP  0.25f      /* the last s of PS_LYING: getting up */

/* Held poses. */
static const figure_pose WINDUP_POSE = {     /* right leg drawn back */
    .lean = 6, .hip = {10, -42}, .knee = {16, 82}, .shoulder = {-18, 28}, .elbow = {25, 25},
    .splay = {35, 30},
};
static const figure_pose THROW_READY = {     /* ball behind the head */
    .lean = -10, .hip = {12, -8}, .knee = {6, 12}, .shoulder = {176, 176}, .elbow = {70, 70},
    .splay = {16, 16},
};

static figure_pose mirror(figure_pose p) {
    float t;
    t = p.hip[0];      p.hip[0] = p.hip[1];           p.hip[1] = t;
    t = p.knee[0];     p.knee[0] = p.knee[1];         p.knee[1] = t;
    t = p.shoulder[0]; p.shoulder[0] = p.shoulder[1]; p.shoulder[1] = t;
    t = p.elbow[0];    p.elbow[0] = p.elbow[1];       p.elbow[1] = t;
    t = p.splay[0];    p.splay[0] = p.splay[1];       p.splay[1] = t;
    p.roll = -p.roll;
    return p;
}

/* The clip's pose at t and how much of it to show (0..1). */
static float clip_sample(const clip *c, float t, figure_pose *out) {
    const key *k = c->keys;
    float end = k[c->n - 1].t;
    if (t >= end) return 0.0f;
    int i = 0;
    while (i + 1 < c->n && k[i + 1].t <= t) i++;
    if (i + 1 < c->n) {
        float span = k[i + 1].t - k[i].t;
        *out = figure_pose_lerp(&k[i].pose, &k[i + 1].pose, span > 0.0f ? (t - k[i].t) / span : 1.0f);
    } else {
        *out = k[i].pose;
    }
    return t <= c->hold ? 1.0f : 1.0f - smooth((t - c->hold) / (end - c->hold));
}

/* ---------------------------------------------------------------- Fouled */

#define REBUILD_AT   1.0f     /* s into the restart: pieces start back */
#define REBUILD_TIME 0.6f     /*   and are together this much later */

float anim_scatter(const match *m, int pid, float *since) {
    const player *p = &m->pl[pid];
    if (p->action != ACT_FOULED || !m->restart_foul) return -1.0f;
    /* Only for this foul's victim: its clock started with the dead ball. */
    float t;
    if (m->phase == PHASE_OUT) t = m->phase_time;
    else if (m->phase == PHASE_RESTART) t = FOUL_TIME + m->phase_time;
    else return -1.0f;
    if (fabsf(p->action_t - t) > 0.05f) return -1.0f;
    *since = p->action_t;
    float back = m->phase == PHASE_RESTART ? (m->phase_time - REBUILD_AT) / REBUILD_TIME : 0.0f;
    return back >= 1.0f ? -1.0f : back < 0.0f ? 0.0f : back;
}

/* --------------------------------------------------------------- Running */

static figure_pose run_cycle(float stride, float speed) {
    /* Ease in: a jog barely swings, only a sprint goes all out. */
    float a = smooth(speed / TOP_SPEED);
    float th[2] = {TAU * stride, TAU * stride + 0.5f * TAU};
    figure_pose p = {.lean = 2.0f + 11.0f * a};
    for (int i = 0; i < 2; i++) {
        float s = sinf(th[i]), c = cosf(th[i]);
        p.hip[i] = (4.0f + 34.0f * a) * s + 5.0f * a;
        /* The knee folds while the leg swings through (hip going forward):
         * a smooth bump rather than a hinge snapping open. */
        float swing = 0.5f + 0.5f * c;
        p.knee[i] = 6.0f + a * (12.0f + 58.0f * swing * swing);
        /* Arms opposite the legs. They swing further back than forward,
         * and back past the body's lean (shoulder angles ride on it). */
        float arm = -s;
        p.shoulder[i] = arm > 0.0f ? (4.0f + 30.0f * a) * arm
                                   : (6.0f + 52.0f * a) * arm - 0.8f * p.lean * -arm;
        p.elbow[i] = 18.0f + 55.0f * a;
        p.splay[i] = 10.0f;
    }
    return p;
}

/* ----------------------------------------------------------------- Pose */

static void upper_body(figure_pose *p, const figure_pose *from, float w) {
    for (int i = 0; i < 2; i++) {
        p->shoulder[i] += (from->shoulder[i] - p->shoulder[i]) * w;
        p->elbow[i]    += (from->elbow[i]    - p->elbow[i])    * w;
        p->splay[i]    += (from->splay[i]    - p->splay[i])    * w;
    }
}

figure_pose anim_pose(const match *m, int pid) {
    const player *p = &m->pl[pid];
    figure_pose pose = run_cycle(p->stride, p->state == PS_AIRBORNE ? 0.0f : p->gait);
    figure_pose c;
    float w;

    /* The body's state first. */
    figure_pose dive = p->action == ACT_DIVE_R ? DIVE_POSE : mirror(DIVE_POSE);
    switch (p->state) {
    case PS_AIRBORNE:   /* keeper dive: tip over in the air */
        dive.roll *= smooth(p->action_t / DIVE_TIP);
        dive.lift = p->pos.y - p->radius;
        return dive;
    case PS_LYING:      /* flat on the grass, getting up at the end */
        dive.roll *= 1.1f;
        return figure_pose_lerp(&pose, &dive, smooth(p->state_left / DIVE_GETUP));
    case PS_SLIDE:
        return figure_pose_lerp(&pose, &SLIDE_POSE, smooth(p->action_t / 0.08f));
    case PS_KICK: {     /* the leg drawn back, further for a harder kick */
        float go = 1.0f - p->state_left / match_backswing(p->kick_power);
        return figure_pose_lerp(&pose, &WINDUP_POSE, (0.4f + 0.6f * p->kick_power) * smooth(go * 1.6f));
    }
    case PS_DOWN:       /* in pieces: render.c draws it with anim_scatter */
    case PS_RUN:
        break;
    }

    /* Back on its feet after a slide: easing up out of the slide pose. */
    if (p->action == ACT_SLIDE && (w = 1.0f - smooth((p->action_t - SLIDE_TIME) / SLIDE_GETUP)) > 0.0f)
        return figure_pose_lerp(&pose, &SLIDE_POSE, w);

    /* Goal: the scorers celebrate, arms up and hopping; the others sag. */
    if (m->phase == PHASE_GOAL) {
        float t = m->phase_time;
        if (p->team == m->last_scorer_team) {
            figure_pose up = pose;
            for (int i = 0; i < 2; i++) {
                up.shoulder[i] = 160.0f + 14.0f * sinf(t * 9.0f + (float)i * 3.1f);
                up.elbow[i] = 10.0f;
                up.splay[i] = 28.0f;
            }
            up.lean = -6.0f;
            up.lift = 0.18f * fabsf(sinf(t * 5.0f + (float)pid));
            return figure_pose_lerp(&pose, &up, smooth(t / 0.4f));
        }
        figure_pose sag = pose;
        sag.lean = 22.0f;
        for (int i = 0; i < 2; i++) { sag.shoulder[i] = 6.0f; sag.elbow[i] = 8.0f; sag.splay[i] = 4.0f; }
        return figure_pose_lerp(&pose, &sag, smooth(t / 0.8f));
    }

    /* Throw-in taker waiting with the ball behind its head. */
    if (m->phase == PHASE_RESTART && m->restart == RESTART_THROW_IN && m->restart_taker == pid)
        return THROW_READY;

    const ball_t *b = &m->ball;
    if (b->carrier == pid) {
        /* A keeper with the ball in its hands holds it to the chest. */
        if (p->role == ROLE_GK && match_in_own_box(m, p->team, p->pos)) {
            figure_pose hold = pose;
            for (int i = 0; i < 2; i++) { hold.shoulder[i] = 72.0f; hold.elbow[i] = 55.0f; hold.splay[i] = 12.0f; }
            upper_body(&pose, &hold, 1.0f);
        }
    }

    if (p->action == ACT_KICK && (w = clip_sample(&KICK, p->action_t, &c)) > 0.0f)
        pose = figure_pose_lerp(&pose, &c, w);
    else if (p->action == ACT_THROW && (w = clip_sample(&THROW, p->action_t, &c)) > 0.0f)
        pose = figure_pose_lerp(&pose, &c, w);
    return pose;
}
