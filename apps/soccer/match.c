#include "match.h"
#include "physics.h"
#include "anim.h"
#include "roster.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* --------------------------------------------------------------- Tuning */

#define GRAVITY          9.81f
#define ROLL_FRICTION    0.55f   /* 1/s: grass. A pass of v0 travels v0 / k */
#define PLAYER_SPEED     6.2f
#define KEEPER_SPEED     5.6f
#define CARRIER_FACTOR   0.88f
#define SPRINT_FACTOR    1.32f
#define PLAYER_ACCEL     24.0f
#define TURN_RATE        9.0f    /* rad/s, how fast the flag swings round */

#define DRIBBLE_TURN     7.0f    /* rad/s the ball swings round to the new
                                  * heading: a bit slower than the player
                                  * turns, so a sharp turn exposes it */
#define DRIBBLE_PUSH     0.30f   /* m the ball runs ahead between touches */
#define DRIBBLE_STRIDE   1.8f    /* m run per touch */
#define KICK_TAP_SPEED   12.0f   /* m/s: a kick this soft has the shortest backswing */
#define KICK_FULL_SPEED  34.0f   /*   and this hard the longest (a full shot) */
#define KICK_BRAKE       3.0f    /* 1/s the kicker slows while winding up */
#define WINDUP_REVS      5.0f    /* while swinging round to kick */
#define ORBIT_GAP        0.08f

#define CAPTURE_MARGIN   0.18f
#define KEEPER_HANDS     0.35f   /* extra reach inside the own box (dives) */
#define KEEPER_CATCH     27.0f   /* faster shots are parried, not held */
#define PARRY_BOUNCE     0.35f   /* a parry sends it back out at this share... */
#define PARRY_DAMP       0.6f    /* ... and takes the pace off it */
#define CONTROL_SPEED    12.0f   /* m/s, relative: faster balls bounce off
                                  * (anyone: team-mate, rival, keeper's feet) */
#define PASS_ARRIVE      6.5f    /* m/s a pass still has at its target */
#define CHIP_ROLL        0.25f   /* of a chipped pass's length run along the grass */
#define CHIP_MIN_LOFT    5.5f    /* m/s up: clears a player's head */
#define PASS_AUTO_TIME   2.5f    /* receiver runs onto a pass by itself */
#define PROTECT_TIME     0.45f   /* fresh carrier can't be robbed */
#define KICK_NO_CAPTURE  0.30f
#define ROBBED_NO_CAPTURE 0.55f
#define KEEPER_HOLD_MAX  5.0f

/* Keeper dives: the same size as everyone, so to cover the goal a keeper
 * leaps on a ballistic arc at a shot's path, hands out (KEEPER_HANDS). */
#define KEEPER_REACT     0.30f   /* s after a kick before a keeper can move */
#define DIVE_LEAD        0.65f   /* dive once the ball is this close in time */
#define DIVE_SPEED       5.0f    /* m/s, most sideways a keeper can launch */
#define JUMP_SPEED       4.6f    /* m/s, most upward (centre rises ~1.4 m) */
#define DIVE_MIN_UP      1.8f    /* even a low dive leaves the ground */
#define DIVE_RECOVER     0.6f    /* s on the grass after landing */

#define SLIDE_SPEED      11.5f
#define SLIDE_RECOVER    0.55f   /* then moves at SLIDE_SLUGGISH of top speed */
#define SLIDE_SLUGGISH   0.35f
#define SLIDE_COOLDOWN   1.4f
#define SLIDE_REACH      0.12f   /* extra reach on the ball while sliding */
#define SLIDE_LEG        0.9f    /* the leg out in front: reaches the ball here */
#define SLIDE_FOOT_R     0.42f   /*   within this (flat), below FOOT_HIGH */
#define FOOT_HIGH        0.9f
#define CLEAN_COS        0.0f    /* body hit with the ball on our half of them: clean */
#define FOUL_DOWN        1.6f    /* s the fouled player stays down */
#define TACKLED_NO_CAPTURE 0.45f

#define KICKOFF_TIME     1.6f
#define GOAL_TIME        2.8f

#define OUT_TIME         1.0f    /* dead-ball pause before the restart */
#define RESTART_AI_DELAY 1.1f    /* an AI taker plays it after this */
#define RESTART_WAIT     10.0f   /* a human taker too, if they dawdle */
#define THROW_SPEED_MAX  13.0f   /* m/s: throws are slow ... */
#define THROW_LOFT       3.8f    /* ... and lofted */
#define THROW_HEIGHT     1.7f    /* m: held up over the head, thrown from there */
#define THROW_KEEP_AWAY  2.0f
#define OFFSIDE_MARGIN   0.15f   /* m: level (or nearly) is onside */    /* rivals' distance at a throw-in */

/* ------------------------------------------------------------------ RNG */

float match_rand(match *m) {
    m->rng ^= m->rng << 13;
    m->rng ^= m->rng >> 7;
    m->rng ^= m->rng << 17;
    return (float)((m->rng >> 40) & 0xFFFFFF) / 16777216.0f;
}

/* ------------------------------------------------------------ Geometry */

static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

static vector flat(vector v) { return (vector){v.x, 0.0f, v.z}; }

static float flat_len(vector v) { return sqrtf(v.x * v.x + v.z * v.z); }

static void pitch_for_size(pitch *p, int n) {
    static const float LEN[TEAM_MAX + 1] = {0, 0, 0, 30, 34, 40, 50, 60, 70, 80, 92, 105};
    static const float WID[TEAM_MAX + 1] = {0, 0, 0, 17, 19, 22, 28, 36, 44, 52, 60, 68};
    /* Spheres are ~3x a real player's width, so the tables (real-ish
     * proportions) are stretched to give them room: 1.35x for the small
     * courts tapering to 1.1x at 11-a-side, where running time dominates. */
    float grow = 1.35f - 0.25f * (float)(n - TEAM_MIN) / (float)(TEAM_MAX - TEAM_MIN);
    float L = LEN[n] * grow, W = WID[n] * grow;
    p->half_len    = 0.5f * L;
    p->half_wid    = 0.5f * W;
    /* Goals ~1.5x the old size: next to the sphere players a to-scale goal
     * left the keeper filling most of it. */
    p->goal_half_w = 3.4f + 0.25f * (float)(n - TEAM_MIN);
    p->goal_h      = 2.9f + 0.06f * (float)(n - TEAM_MIN);
    p->goal_depth  = 2.0f;
    p->margin      = p->goal_depth;          /* the back net is the end board */
    p->box_depth   = 0.157f * L;
    p->six_depth   = 0.052f * L;
    p->six_half_w  = p->goal_half_w + p->six_depth;
    p->box_half_w  = fminf(fmaxf(0.296f * W, p->six_half_w + 1.5f), p->half_wid - 1.0f);
    p->circle_r    = 0.087f * L;
    p->spot_dist   = 0.105f * L;
}

vector match_attack_goal(const match *m, int team) {
    return (vector){team_dir(team) * m->p.half_len, 0.0f, 0.0f};
}

int match_in_own_box(const match *m, int team, vector p) {
    float gx = -team_dir(team) * m->p.half_len;
    return fabsf(p.x - gx) <= m->p.box_depth && fabsf(p.z) <= m->p.box_half_w &&
           fabsf(p.x) <= m->p.half_len + m->p.margin;
}

/* Horizontal distance from a carrier's centre to the carried ball, chosen
 * so the ball (on the ground) clears the sphere by ORBIT_GAP: it tucks in
 * under the sphere's belly rather than circling at its equator. */
static float orbit_radius(const player *p) {
    float d3 = p->radius + BALL_RADIUS + ORBIT_GAP;
    float dy = p->radius - BALL_RADIUS;
    return sqrtf(d3 * d3 - dy * dy);
}

/* ------------------------------------------------------------ Formation */

/* Rows of (defenders, midfielders, forwards) for 2..10 outfield players. */
static const int FORMATION[TEAM_MAX][3] = {
    {0, 0, 0}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {2, 0, 2}, {2, 1, 2},
    {2, 2, 2}, {3, 2, 2}, {3, 3, 2}, {4, 3, 2}, {4, 4, 2},
};

static void assign_formation(match *m, int team) {
    int outfield = m->n_per_team - 1;
    const int *rows = FORMATION[outfield];
    static const float ROW_X[3] = {-0.55f, -0.08f, 0.42f};
    static const player_role ROW_ROLE[3] = {ROLE_DEF, ROLE_MID, ROLE_FWD};
    player *gk = match_player(m, team, 0);
    gk->role = ROLE_GK;
    gk->home = (vector){-0.96f, 0.0f, 0.0f};
    int i = 1;
    for (int r = 0; r < 3; r++) {
        for (int k = 0; k < rows[r]; k++, i++) {
            player *p = match_player(m, team, i);
            p->role = ROW_ROLE[r];
            float z = rows[r] == 1 ? 0.0f
                    : -0.75f + 1.5f * (float)k / (float)(rows[r] - 1);
            /* Slight stagger so the middle of a row isn't a straight wall. */
            float x = ROW_X[r] + (rows[r] >= 3 && (k == 0 || k == rows[r] - 1) ? 0.06f : 0.0f);
            p->home = (vector){x, 0.0f, z};
        }
    }
}

/* Who plays: keeper first, then each formation slot by position. */
static void pick_squad(match *m, int team) {
    _Static_assert((int)POS_GK == (int)ROLE_GK && (int)POS_FWD == (int)ROLE_FWD, "roster_pos follows player_role");
    roster_pos want[TEAM_MAX];
    int got[TEAM_MAX];
    for (int i = 0; i < m->n_per_team; i++) want[i] = (roster_pos)match_player(m, team, i)->role;
    const squad *sq = roster_get(m->team[team].country);
    roster_pick(sq, want, m->n_per_team, got);
    for (int i = 0; i < m->n_per_team; i++) {
        player *p = match_player(m, team, i);
        p->squad = got[i];
        p->number = sq->p[got[i]].number;
    }
}

/* Team-frame slot -> world, squeezed into the own half for kickoffs. */
static vector kickoff_spot(const match *m, const player *p) {
    float d = team_dir(p->team);
    float tx = p->role == ROLE_GK ? -0.93f : -0.12f - 0.8f * (1.0f - p->home.x) * 0.5f;
    vector w = {tx * m->p.half_len * d, p->radius, p->home.z * m->p.half_wid * 0.85f};
    /* Stay out of the centre circle (the kicker is placed separately). */
    float r = flat_len(w), min_r = m->p.circle_r + p->radius + 0.3f;
    if (r < min_r) {
        if (r < 0.01f) w = (vector){-d * min_r, p->radius, 0.0f};
        else {
            w.x *= min_r / r;
            w.z *= min_r / r;
        }
    }
    return w;
}

/* ------------------------------------------------------------- Physics */

/* Deflections count as touches (who put it out; keeper parries). */
static void on_contact(void *user, physics_world *w, const physics_contact *c) {
    (void)w;
    match *m = user;
    if (c->kind != PHYSICS_CONTACT_BODY) return;
    int other = c->body == m->ball.body ? c->other : c->other == m->ball.body ? c->body : -1;
    if (other < 0) return;
    for (int i = 0; i < 2 * m->n_per_team; i++)
        if (m->pl[i].body == other && !m->pl[i].absent) { m->ball.last_touch = i; return; }
}

static physics_world *create_world(match *m) {
    const pitch *p = &m->p;
    physics_config c = physics_default_config();
    c.on_contact   = on_contact;
    c.contact_user = m;
    c.max_bodies       = 2 * TEAM_MAX + 1;
    c.gravity          = 0.0f;
    c.merge_on_contact = 0;
    c.num_threads      = 1;
    c.fall_gravity     = GRAVITY;
    c.collisions       = 1;
    c.ground           = 1;
    c.ground_y            = 0.0f;
    c.ground_restitution  = 0.55f;
    c.ground_grip         = 0.92f;   /* per real bounce; rolling uses roll_friction */
    c.ground_settle_speed = 0.35f;
    c.roll_friction       = ROLL_FRICTION;
    c.sleep_speed         = 0.05f;
    c.walls      = 1;
    c.wall_min_x = -(p->half_len + p->margin);
    c.wall_max_x =   p->half_len + p->margin;
    c.wall_min_z = -(p->half_wid + p->margin);
    c.wall_max_z =   p->half_wid + p->margin;
    c.wall_restitution = 0.7f;

    /* Goal frames: side nets, roof, posts and crossbar. The back net is
     * the end wall. Copied by physics_world_create. */
    physics_box boxes[16];
    int n = 0;
    const float t = 0.06f;
    for (int s = -1; s <= 1; s += 2) {
        float x0 = s > 0 ? p->half_len : -(p->half_len + p->margin);
        float x1 = s > 0 ? p->half_len + p->margin : -p->half_len;
        float gw = p->goal_half_w, gh = p->goal_h, gx = s * p->half_len;
        for (int side = -1; side <= 1; side += 2) {
            boxes[n++] = (physics_box){{x0, 0.0f, side * gw - t}, {x1, gh, side * gw + t}, 0.25f};
            boxes[n++] = (physics_box){{gx - t, 0.0f, side * gw - t}, {gx + t, gh, side * gw + t}, 0.8f};
        }
        boxes[n++] = (physics_box){{x0, gh, -gw - t}, {x1, gh + 2.0f * t, gw + t}, 0.25f};
        boxes[n++] = (physics_box){{gx - t, gh - t, -gw}, {gx + t, gh + t, gw}, 0.8f};
    }
    c.boxes     = boxes;
    c.box_count = n;
    c.max_substep_dist = 0.22f;
    c.min_substeps     = 1;
    c.max_substeps     = 16;
    return physics_world_create(&c);
}

/* ------------------------------------------------------------ Lifecycle */

static void ball_identity(ball_t *b) {
    b->rot[0] = (vector){1, 0, 0};
    b->rot[1] = (vector){0, 1, 0};
    b->rot[2] = (vector){0, 0, 1};
    b->spin   = (vector){0, 0, 0};
}

match *match_create(const match_config *cfg) {
    match *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->cfg = *cfg;
    int n = cfg->team_size;
    if (n < (cfg->practice ? 1 : TEAM_MIN)) n = cfg->practice ? 1 : TEAM_MIN;
    if (n > TEAM_MAX) n = TEAM_MAX;
    m->cfg.team_size = n;
    if (cfg->practice) m->cfg.human_team = 0;
    /* A one-player practice side is a lone forward: lay it out as keeper +
     * forward and leave the keeper off the pitch, so index 0 stays the
     * keeper slot everywhere. */
    m->n_per_team = n == 1 ? 2 : n;
    m->rng = 0x9E3779B97F4A7C15ull ^ ((uint64_t)cfg->seed * 0x2545F4914F6CDD1Dull);
    if (!m->rng) m->rng = 1;
    /* Practice keeps a normal-sized pitch even for a handful of players. */
    pitch_for_size(&m->p, cfg->practice && n < TEAM_DEFAULT ? TEAM_DEFAULT : n);

    m->world = create_world(m);
    if (!m->world) { free(m); return NULL; }

    m->team[0].country = cfg->home;
    m->team[1].country = cfg->away;
    for (int t = 0; t < 2; t++) {
        m->team[t].human = m->cfg.human_team == t;
        for (int i = 0; i < m->n_per_team; i++) {
            player *p = match_player(m, t, i);
            p->team   = t;
            p->index  = i;
            p->radius = PLAYER_RADIUS;
            physics_body_desc d = {
                .type = PHYSICS_KINEMATIC, .position = {0, p->radius, 0},
                .mass = i == 0 ? 90.0f : 75.0f, .radius = p->radius, .restitution = 0.45f,
            };
            p->body = physics_world_add(m->world, &d);
            p->absent = cfg->practice && (t == 1 || (n == 1 && i == 0));
            if (p->absent) physics_world_set_enabled(m->world, p->body, 0);
        }
        assign_formation(m, t);
        pick_squad(m, t);
    }
    physics_body_desc bd = {
        .type = PHYSICS_DYNAMIC, .position = {0, BALL_RADIUS, 0},
        .mass = 0.45f, .radius = BALL_RADIUS, .restitution = 0.78f,
    };
    m->ball.body = physics_world_add(m->world, &bd);
    match_restart(m);
    return m;
}

void match_destroy(match *m) {
    if (!m) return;
    physics_world_destroy(m->world);
    free(m);
}

static void sync_player_bodies(match *m) {
    for (int i = 0; i < 2 * m->n_per_team; i++) {
        if (m->pl[i].absent) continue;
        physics_world_set_position(m->world, m->pl[i].body, m->pl[i].pos);
        physics_world_set_velocity(m->world, m->pl[i].body, m->pl[i].vel);
    }
}

static void give_ball(match *m, int pid);
static void orient_facing(vector rot[3], float yaw);

/* The one place a player's state changes. `left`: seconds for a timed
 * state (PS_SLIDE, PS_LYING, PS_DOWN); ignored otherwise. */
static void set_state(player *p, player_state s, float left) {
    p->state = s;
    p->state_left = left;
}

static void setup_kickoff(match *m) {
    for (int t = 0; t < 2; t++) {
        for (int i = 0; i < m->n_per_team; i++) {
            player *p = match_player(m, t, i);
            if (p->absent) {
                p->pos = (vector){1000.0f + 10.0f * (float)(t * TEAM_MAX + i), -100.0f, 1000.0f};
                p->vel = (vector){0, 0, 0};
                continue;
            }
            p->pos = kickoff_spot(m, p);
            p->vel = (vector){0, 0, 0};
            p->facing = t == 0 ? 0.0f : (float)M_PI;
            p->no_capture = 0.0f;
            p->want_dir = (vector){0, 0, 0};
            p->want_speed = 0.0f;
            set_state(p, PS_RUN, 0.0f);
            p->sluggish = p->slide_cooldown = 0.0f;
            p->action = ACT_NONE;
            orient_facing(p->rot, p->facing);   /* flags face the rival half */
        }
    }
    /* The kicking side's most advanced player stands at the spot. */
    int kt = m->kickoff_team, best = 1;
    for (int i = 1; i < m->n_per_team; i++)
        if (match_player(m, kt, i)->home.x > match_player(m, kt, best)->home.x) best = i;
    player *k = match_player(m, kt, best);
    float d = team_dir(kt);
    k->pos = (vector){-d * (orbit_radius(k) + 0.05f), k->radius, 0.0f};
    sync_player_bodies(m);

    ball_t *b = &m->ball;
    ball_identity(b);
    b->pos = (vector){0, BALL_RADIUS, 0};
    b->vel = (vector){0, 0, 0};
    b->last_touch = -1;
    give_ball(m, match_pid(m, kt, best));
    b->orbit_angle = d > 0 ? 0.0f : (float)M_PI;   /* in front, toward the rival half */
    b->protect = PROTECT_TIME + KICKOFF_TIME;
    m->restart = RESTART_NONE;
    m->offside_mask = 0;
    m->offside_team = -1;
    m->restart_taker = -1;
    if (m->team[kt].human) m->team[kt].active = best;
    m->phase = PHASE_KICKOFF;
    m->phase_time = 0.0f;
}

void match_restart(match *m) {
    m->team[0].score = m->team[1].score = 0;
    m->clock = 0.0f;
    m->kickoff_team = 0;
    m->last_scorer_team = -1;
    m->last_scorer = -1;
    memset(&m->stats, 0, sizeof m->stats);
    for (int t = 0; t < 2; t++) m->team[t].active = m->n_per_team - 1;
    setup_kickoff(m);
}

/* ---------------------------------------------------------- Possession */

static void give_ball(match *m, int pid) {
    m->pass_to = -1;
    ball_t *b = &m->ball;
    player *p = &m->pl[pid];
    int stolen = b->state != BALL_FREE && b->carrier >= 0 && b->carrier != pid;
    if (stolen) {
        m->pl[b->carrier].no_capture = ROBBED_NO_CAPTURE;
        m->stats.steals++;
        if (m->pl[b->carrier].team == p->team) m->stats.friendly_steals++;
    }
    if (b->state == BALL_FREE) physics_world_set_enabled(m->world, b->body, 0);
    /* Trapped where it touched; it then swings round to the carrier's
     * front (update_held). */
    vector rel = vector_sub(b->pos, p->pos);
    b->orbit_angle = atan2f(rel.z, rel.x);
    b->touch = 0.0f;
    b->state = BALL_HELD;
    b->carrier = pid;
    b->last_touch = pid;
    b->held_time = 0.0f;
    b->protect = PROTECT_TIME;
    m->stats.captures++;
    team_t *tm = &m->team[p->team];
    if (tm->human) tm->active = p->index;
    m->think[pid] = 0.0f;
}

float match_offside_line(const match *m, int team) {
    /* Second-last opponent: the two deepest (keeper usually one). */
    float d = team_dir(team), first = -1e9f, second = -1e9f;
    for (int i = 0; i < m->n_per_team; i++) {
        const player *o = &m->pl[match_pid(m, 1 - team, i)];
        if (o->absent) continue;
        float x = o->pos.x * d;
        if (x > first) { second = first; first = x; }
        else if (x > second) second = x;
    }
    return fmaxf(second, 0.0f);
}

int match_offside_position(const match *m, int pid) {
    const player *q = &m->pl[pid];
    if (m->cfg.practice || q->absent) return 0;
    float d = team_dir(q->team), x = q->pos.x * d;
    return x > m->ball.pos.x * d + OFFSIDE_MARGIN &&
           x > match_offside_line(m, q->team) + OFFSIDE_MARGIN;
}

/* A kick by `kicker`: who is offside right now. Throw-ins, corners and
 * goal kicks can't give offside (free kicks can). */
static void note_offsides(match *m, int kicker) {
    m->offside_mask = 0;
    m->offside_team = -1;
    if (kicker < 0 || m->cfg.practice) return;
    if (m->phase == PHASE_RESTART && m->restart != RESTART_FREE_KICK) return;
    int t = m->pl[kicker].team;
    m->offside_team = t;
    m->offside_kicker = kicker;
    for (int i = 0; i < m->n_per_team; i++) {
        int pid = match_pid(m, t, i);
        if (pid != kicker && match_offside_position(m, pid)) m->offside_mask |= 1u << pid;
    }
}

static void release_ball(match *m) {
    ball_t *b = &m->ball;
    player *p = &m->pl[b->carrier];
    p->no_capture = KICK_NO_CAPTURE;
    if (p->state == PS_KICK) set_state(p, PS_RUN, 0.0f);
    p->action = m->phase == PHASE_RESTART && m->restart == RESTART_THROW_IN ? ACT_THROW : ACT_KICK;
    p->action_t = 0.0f;
    b->last_touch = b->carrier;
    b->carrier = -1;
    b->state = BALL_FREE;
    b->vel = b->kick_vel;
    m->kicks++;
    m->kick_age = 0.0f;
    note_offsides(m, b->last_touch);
    physics_world_set_enabled(m->world, b->body, 1);
    physics_world_set_position(m->world, b->body, b->pos);
    physics_world_set_velocity(m->world, b->body, b->vel);
}

static vector orbit_pos(const player *p, float angle) {
    float r = orbit_radius(p);
    return (vector){p->pos.x + r * cosf(angle), BALL_RADIUS, p->pos.z + r * sinf(angle)};
}

/* Where a dribbled ball sits: at the carrier's feet, pushed a little
 * ahead after each touch while running. */
static vector dribble_pos(const player *p, const ball_t *b) {
    float speed = flat_len(p->vel);
    float push = DRIBBLE_PUSH * fminf(speed / PLAYER_SPEED, 1.0f) * (0.5f - 0.5f * cosf(b->touch));
    float r = orbit_radius(p) + push;
    return (vector){p->pos.x + r * cosf(b->orbit_angle), BALL_RADIUS,
                    p->pos.z + r * sinf(b->orbit_angle)};
}

int match_kick(match *m, int pid, vector dir, float speed, float loft) {
    ball_t *b = &m->ball;
    if (b->state != BALL_HELD || b->carrier != pid) return 0;
    if (m->phase != PHASE_PLAY && m->phase != PHASE_KICKOFF && m->phase != PHASE_RESTART) return 0;
    if (m->phase == PHASE_RESTART && pid != m->restart_taker) return 0;
    dir = flat(dir);
    float l = flat_len(dir);
    if (l < 1e-4f) return 0;
    dir = vector_scale(dir, 1.0f / l);
    player *p = &m->pl[pid];
    /* The carrier's own run carries into the ball a little. */
    float run = vector_dot(p->vel, dir);
    if (run < 0.0f) run = 0.0f;
    speed += 0.4f * run;
    if (m->phase == PHASE_RESTART && m->restart == RESTART_THROW_IN) {
        speed = fminf(speed, THROW_SPEED_MAX);
        loft = fmaxf(loft, THROW_LOFT);
    }
    b->kick_vel = (vector){dir.x * speed, loft, dir.z * speed};
    b->kick_angle = atan2f(dir.z, dir.x);
    m->pass_to = -1;
    if (m->phase == PHASE_RESTART) {
        /* A dead ball is struck from its spot, no swing round the taker
         * (a throw-in taker stands outside: the swing would carry it out). */
        b->pos = m->restart_spot;
        if (m->restart == RESTART_THROW_IN) b->pos.y = THROW_HEIGHT;
        release_ball(m);
        return 1;
    }
    b->state = BALL_WINDUP;
    p->kick_power = clampf((speed - KICK_TAP_SPEED) / (KICK_FULL_SPEED - KICK_TAP_SPEED), 0.0f, 1.0f);
    set_state(p, PS_KICK, match_backswing(p->kick_power));
    return 1;
}

int match_pass_to(match *m, int from, int to) {
    player *a = &m->pl[from], *r = &m->pl[to];
    vector d = vector_sub(r->pos, a->pos);
    float dist = flat_len(d);
    /* Lead the runner: one estimate of the travel time is enough. */
    float v0 = clampf(PASS_ARRIVE + ROLL_FRICTION * dist, 8.0f, 24.0f);
    float t = logf(v0 / fmaxf(v0 - ROLL_FRICTION * dist, 1.0f)) / ROLL_FRICTION;
    vector target = vector_add(r->pos, vector_scale(flat(r->vel), clampf(t, 0.0f, 1.5f) * 0.8f));
    return match_pass_at(m, from, to, target, 0);
}

int match_pass_at(match *m, int from, int to, vector target, int chip) {
    player *a = &m->pl[from], *r = &m->pl[to];
    vector d = vector_sub(target, a->pos);
    float dist = flat_len(d);
    float v0, loft = 0.0f;
    if (dist > 20.0f || chip) {
        /* Long balls are chipped over the defence (short ones when asked):
         * in the air for most of the way, landing short of the target to
         * roll the rest and arrive there at PASS_ARRIVE like a ground pass
         * (in the air nothing slows it, so aiming it all the way there
         * would drop it in far too fast to control). */
        float roll = CHIP_ROLL * dist, air = dist - roll;
        float hv = PASS_ARRIVE + ROLL_FRICTION * roll;
        float t = air / hv;
        loft = fmaxf(0.5f * GRAVITY * t, CHIP_MIN_LOFT);   /* over a body */
        t = 2.0f * loft / GRAVITY;
        v0 = fminf(air / t, 24.0f);
    } else {
        v0 = clampf(PASS_ARRIVE + ROLL_FRICTION * dist, 7.0f, 24.0f);
    }
    /* match_kick adds some of the passer's run; take it back out. */
    float run = vector_dot(flat(a->vel), vector_scale(flat(d), 1.0f / fmaxf(dist, 1e-3f)));
    if (run > 0.0f) v0 = fmaxf(v0 - 0.4f * run, 3.0f);
    if (!match_kick(m, from, d, v0, loft)) return 0;
    m->stats.passes++;
    /* The human follows the ball to the receiver, who runs onto it on
     * their own until it's trapped (see apply_human): steering them with
     * the stick still held from aiming the pass would run them off. */
    m->pass_to = to;
    m->pass_time = 0.0f;
    m->pass_target = target;
    team_t *tm = &m->team[a->team];
    if (tm->human) tm->active = r->index;
    return 1;
}

int match_shoot(match *m, int pid, float aim_z, float power01) {
    player *p = &m->pl[pid];
    power01 = clampf(power01, 0.0f, 1.0f);
    vector g = match_attack_goal(m, p->team);
    float inner = m->p.goal_half_w - BALL_RADIUS - 0.25f;
    g.z = clampf(aim_z, -1.0f, 1.0f) * inner;
    vector d = vector_sub(g, p->pos);
    float dist = flat_len(d);
    /* Error grows with distance and power. */
    float err = (0.025f + 0.04f * power01) * (0.5f + dist / 20.0f);
    float a = atan2f(d.z, d.x) + (match_rand(m) * 2.0f - 1.0f) * err;
    /* A tap is a placed side-foot, a full gauge a rocket the keeper can
     * only parry (KEEPER_CATCH). */
    float speed = 13.0f + 21.0f * power01;
    /* Choose the height at which it should cross the line. */
    float h = 0.3f + match_rand(m) * (m->p.goal_h - 0.6f) * (0.4f + 0.6f * power01);
    float t = dist / speed;
    float loft = (h - BALL_RADIUS + 0.5f * GRAVITY * t * t) / fmaxf(t, 0.05f);
    loft = clampf(loft, 0.0f, 9.0f);
    if (!match_kick(m, pid, (vector){cosf(a), 0, sinf(a)}, speed, loft)) return 0;
    m->stats.shots++;
    return 1;
}

/* ------------------------------------------------------------ Rolling */

static vector rotate_axis(vector v, vector k, float c, float s) {
    vector kxv = vector_cross(k, v);
    float kd = vector_dot(k, v);
    return vector_add(vector_add(vector_scale(v, c), vector_scale(kxv, s)),
                      vector_scale(k, kd * (1.0f - c)));
}

/* Turn an orientation by angular velocity `spin` for dt. */
static void orient_spin(vector rot[3], vector spin, float dt) {
    float w = vector_magnitude(spin);
    if (w < 1e-4f) return;
    vector k = vector_scale(spin, 1.0f / w);
    float a = w * dt, c = cosf(a), s = sinf(a);
    for (int i = 0; i < 3; i++) rot[i] = rotate_axis(rot[i], k, c, s);
    /* Re-orthonormalise so float drift never skews the pattern. */
    rot[0] = vector_normalize(rot[0]);
    rot[2] = vector_normalize(vector_cross(rot[0], rot[1]));
    rot[1] = vector_cross(rot[2], rot[0]);
}

/* Rolling without slipping on the ground: w = up x v / r. */
static vector roll_spin(vector vel, float radius) {
    return vector_scale(vector_cross((vector){0, 1, 0}, flat(vel)), 1.0f / radius);
}

static void orient_facing(vector rot[3], float yaw) {
    rot[0] = (vector){cosf(yaw), 0, sinf(yaw)};
    rot[1] = (vector){0, 1, 0};
    rot[2] = vector_cross(rot[0], rot[1]);
}

/* ------------------------------------------------------------ Movement */

static void move_players(match *m, float dt, int frozen) {
    int n = 2 * m->n_per_team;
    for (int i = 0; i < n; i++) {
        player *p = &m->pl[i];
        if (p->absent) continue;
        if (p->no_capture > 0.0f) p->no_capture -= dt;
        p->action_t += dt;
        /* Being down counts even through a dead ball. */
        if (p->state == PS_DOWN && (p->state_left -= dt) <= 0.0f) set_state(p, PS_RUN, 0.0f);
        if (p->slide_cooldown > 0.0f) p->slide_cooldown -= dt;
        /* The restart taker stays on the spot until the ball is played. */
        if (frozen || (m->phase == PHASE_RESTART && i == m->restart_taker)) {
            p->vel = (vector){0, 0, 0};
            continue;
        }
        switch (p->state) {
        case PS_AIRBORNE:
            /* Diving: no steering until back on the ground. */
            p->vel.y -= GRAVITY * dt;
            p->pos = vector_add(p->pos, vector_scale(p->vel, dt));
            if (p->pos.y <= p->radius) {
                p->pos.y = p->radius;
                p->vel = (vector){0, 0, 0};
                set_state(p, PS_LYING, DIVE_RECOVER);
            }
            continue;
        case PS_LYING:
            if ((p->state_left -= dt) <= 0.0f) set_state(p, PS_RUN, 0.0f);
            p->vel = (vector){0, 0, 0};
            continue;
        case PS_DOWN:
            p->vel = (vector){0, 0, 0};
            continue;
        case PS_SLIDE: {
            /* Committed: no steering, speed bleeding off toward the end. */
            p->state_left -= dt;
            float k = 0.45f + 0.55f * fmaxf(p->state_left, 0.0f) / SLIDE_TIME;
            p->vel = vector_scale(p->slide_dir, SLIDE_SPEED * k);
            if (p->state_left <= 0.0f) {
                set_state(p, PS_RUN, 0.0f);
                p->sluggish = SLIDE_RECOVER;
            }
            p->pos = vector_add(p->pos, vector_scale(p->vel, dt));
            continue;
        }
        case PS_KICK:
            /* Planted for the kick: no steering, slowing down. Lost the
             * ball meanwhile (robbed, knocked away): back to running. */
            if (m->ball.carrier == i && m->ball.state == BALL_WINDUP) {
                p->state_left -= dt;
                p->vel = vector_scale(flat(p->vel), expf(-dt * KICK_BRAKE));
                p->pos = vector_add(p->pos, vector_scale(p->vel, dt));
                continue;
            }
            set_state(p, PS_RUN, 0.0f);
            break;
        case PS_RUN:
            break;
        }
        float vmax = p->role == ROLE_GK ? KEEPER_SPEED : PLAYER_SPEED;
        if (m->ball.carrier == i) vmax *= CARRIER_FACTOR;
        if (p->sprint) vmax *= SPRINT_FACTOR;
        if (p->sluggish > 0.0f) {
            p->sluggish -= dt;
            vmax *= SLIDE_SLUGGISH;
        }
        vector want = vector_scale(flat(p->want_dir), vmax * clampf(p->want_speed, 0.0f, 1.0f));
        vector dv = vector_sub(want, flat(p->vel));
        float dl = flat_len(dv), step = PLAYER_ACCEL * dt;
        if (dl > step) dv = vector_scale(dv, step / dl);
        p->vel = vector_add(flat(p->vel), dv);
        p->pos = vector_add(p->pos, vector_scale(p->vel, dt));
    }

    /* Spheres don't overlap: split the overlap and kill closing speed. */
    for (int i = 0; i < n; i++) {
        for (int j = i + 1; j < n; j++) {
            player *a = &m->pl[i], *b = &m->pl[j];
            if (a->absent || b->absent) continue;
            vector d = flat(vector_sub(b->pos, a->pos));
            float l = flat_len(d), min = a->radius + b->radius;
            if (l >= min) continue;
            vector nrm = l > 1e-4f ? vector_scale(d, 1.0f / l) : (vector){1, 0, 0};
            float push = 0.5f * (min - l);
            a->pos = vector_sub(a->pos, vector_scale(nrm, push));
            b->pos = vector_add(b->pos, vector_scale(nrm, push));
            float closing = vector_dot(vector_sub(a->vel, b->vel), nrm);
            if (closing > 0.0f) {
                a->vel = vector_sub(a->vel, vector_scale(nrm, 0.5f * closing));
                b->vel = vector_add(b->vel, vector_scale(nrm, 0.5f * closing));
            }
        }
    }

    for (int i = 0; i < n; i++) {
        player *p = &m->pl[i];
        if (p->absent) continue;
        float lx = m->p.half_len + m->p.margin - p->radius;
        float lz = m->p.half_wid + m->p.margin - p->radius;
        p->pos.x = clampf(p->pos.x, -lx, lx);
        p->pos.z = clampf(p->pos.z, -lz, lz);
        physics_world_push_out_boxes(m->world, &p->pos, p->radius);
        if (p->state != PS_AIRBORNE) p->pos.y = p->radius;
        orient_spin(p->rot, roll_spin(p->vel, p->radius), dt);
        if (p->state != PS_AIRBORNE && p->state != PS_SLIDE) {
            /* The run cycle follows a smoothed speed, so steering jitter
             * doesn't twitch the stride. */
            float v = flat_len(p->vel);
            p->gait += (v - p->gait) * (1.0f - expf(-dt * 5.0f));
            p->stride += v * dt * anim_cycles_per_metre(p->gait);
            if (p->stride > 1000.0f) p->stride -= 1000.0f;   /* only the fraction matters */
        }

        /* Face where we're going; idle players turn to watch the ball. */
        vector look = flat_len(p->vel) > 0.8f ? p->vel : vector_sub(m->ball.pos, p->pos);
        if (flat_len(look) > 0.05f) {
            float target = atan2f(look.z, look.x);
            float d = target - p->facing;
            while (d >  (float)M_PI) d -= 2.0f * (float)M_PI;
            while (d < -(float)M_PI) d += 2.0f * (float)M_PI;
            float s = TURN_RATE * dt;
            p->facing += clampf(d, -s, s);
        }
    }
    sync_player_bodies(m);
}

/* ---------------------------------------------------------------- Ball */

static void spin_ball(ball_t *b, float dt) {
    /* On the ground (or orbiting) it rolls; in the air it keeps its spin. */
    if (b->state != BALL_FREE || b->pos.y <= BALL_RADIUS + 0.04f)
        b->spin = roll_spin(b->vel, BALL_RADIUS);
    orient_spin(b->rot, b->spin, dt);
}

static int carrier_protected(const match *m) {
    const ball_t *b = &m->ball;
    if (b->protect > 0.0f || m->phase == PHASE_RESTART) return 1;
    const player *c = &m->pl[b->carrier];
    return c->role == ROLE_GK && match_in_own_box(m, c->team, c->pos);
}

static void update_held(match *m, float dt) {
    ball_t *b = &m->ball;
    player *c = &m->pl[b->carrier];
    b->held_time += dt;
    if (b->protect > 0.0f) b->protect -= dt;
    vector prev = b->pos;

    if (b->state == BALL_WINDUP) {
        float d = b->kick_angle - b->orbit_angle;
        while (d >  (float)M_PI) d -= 2.0f * (float)M_PI;
        while (d < -(float)M_PI) d += 2.0f * (float)M_PI;
        float step = 2.0f * (float)M_PI * WINDUP_REVS * dt;
        if (fabsf(d) <= step) {
            /* Round at the kick angle: struck once the backswing is done. */
            b->orbit_angle = b->kick_angle;
            b->pos = orbit_pos(c, b->orbit_angle);
            if (c->state == PS_KICK && c->state_left > 0.0f) return;
            b->vel = b->kick_vel;
            release_ball(m);
            return;
        }
        b->orbit_angle += d > 0.0f ? step : -step;
        b->pos = orbit_pos(c, b->orbit_angle);
    } else {
        /* Dribbling: the ball follows the carrier's heading round its
         * body, the short way, and is nudged ahead every stride. */
        float d = c->facing - b->orbit_angle;
        while (d >  (float)M_PI) d -= 2.0f * (float)M_PI;
        while (d < -(float)M_PI) d += 2.0f * (float)M_PI;
        float step = DRIBBLE_TURN * dt;
        b->orbit_angle += clampf(d, -step, step);
        b->touch += 2.0f * (float)M_PI * flat_len(c->vel) * dt / DRIBBLE_STRIDE;
        if (b->touch > 2.0f * (float)M_PI) b->touch -= 2.0f * (float)M_PI;
        b->pos = dribble_pos(c, b);
        /* A throw-in is held up over the line. */
        if (m->phase == PHASE_RESTART && m->restart == RESTART_THROW_IN) {
            b->pos = m->restart_spot;
            b->pos.y = THROW_HEIGHT;
        }
    }
    if (c->state == PS_AIRBORNE) b->pos.y = c->pos.y;   /* caught mid-dive */
    b->vel = vector_scale(vector_sub(b->pos, prev), 1.0f / dt);

    /* Anyone else touching the carried ball takes it: rivals and, yes,
     * team-mates too. */
    if (carrier_protected(m)) return;
    int best = -1;
    float best_d = 1e9f;
    for (int i = 0; i < 2 * m->n_per_team; i++) {
        if (i == b->carrier || m->pl[i].absent || m->pl[i].no_capture > 0.0f || m->pl[i].state == PS_SLIDE) continue;
        float d = vector_magnitude(vector_sub(m->pl[i].pos, b->pos));
        float reach = m->pl[i].radius + BALL_RADIUS + 0.04f;
        if (d < reach && d < best_d) { best = i; best_d = d; }
    }
    if (best >= 0) give_ball(m, best);
}

static void update_free(match *m, float dt) {
    ball_t *b = &m->ball;
    physics_world_advance(m->world, dt);
    b->pos = physics_world_body_position(m->world, b->body);
    b->vel = physics_world_body_velocity(m->world, b->body);

    /* Box tops act like the ground, so a ball dropping onto a goal's roof
     * net would sit there out of everyone's reach: roll it off the front. */
    if (fabsf(b->pos.x) > m->p.half_len && fabsf(b->pos.z) < m->p.goal_half_w + 0.3f &&
        b->pos.y > m->p.goal_h && flat_len(b->vel) < 1.5f && fabsf(b->vel.y) < 1.0f) {
        b->vel = (vector){(b->pos.x > 0.0f ? -1.0f : 1.0f) * 3.0f, 0.5f, b->vel.z};
        physics_world_set_velocity(m->world, b->body, b->vel);
    }
    if (m->phase != PHASE_PLAY) return;

    int best = -1;
    float best_d = 1e9f;
    for (int i = 0; i < 2 * m->n_per_team; i++) {
        player *p = &m->pl[i];
        if (p->absent || p->no_capture > 0.0f || p->state == PS_SLIDE) continue;   /* sliders poke, see resolve_slides */
        int hands = p->role == ROLE_GK && match_in_own_box(m, p->team, b->pos);
        float reach = p->radius + BALL_RADIUS + CAPTURE_MARGIN + (hands ? KEEPER_HANDS : 0.0f);
        float d = vector_magnitude(vector_sub(b->pos, p->pos));
        if (d > reach) continue;
        /* One rule for every player, whoever played it: control it if it
         * meets you slowly enough (its speed relative to yours), else it
         * comes off you. Only a keeper's hands, in the box, do better. */
        float rel = vector_magnitude(vector_sub(b->vel, p->vel));
        if (!hands && rel > CONTROL_SPEED) continue;   /* bounces off */
        if (hands && rel > KEEPER_CATCH) {
            /* Parried: the hands knock it away (off the body it would
             * bounce anyway; the hands reach well beyond it). */
            vector n = vector_sub(b->pos, p->pos);
            float nl = vector_magnitude(n);
            n = nl > 1e-4f ? vector_scale(n, 1.0f / nl) : (vector){-team_dir(p->team), 0, 0};
            vector rv = vector_sub(b->vel, p->vel);
            float vn = vector_dot(rv, n);
            if (vn < 0.0f) {
                if (b->last_touch >= 0 && m->pl[b->last_touch].team != p->team && b->parried != m->kicks) {
                    m->stats.saves++;
                    b->parried = m->kicks;
                }
                b->vel = vector_sub(b->vel, vector_scale(n, (1.0f + PARRY_BOUNCE) * vn));
                b->vel = vector_scale(b->vel, PARRY_DAMP);
                b->last_touch = i;
                physics_world_set_velocity(m->world, b->body, b->vel);
            }
            continue;
        }
        if (d < best_d) { best = i; best_d = d; }
    }
    if (best >= 0) {
        player *p = &m->pl[best];
        if (p->role == ROLE_GK && b->last_touch >= 0 &&
            m->pl[b->last_touch].team != p->team &&
            vector_magnitude(b->vel) > CONTROL_SPEED)
            m->stats.saves++;
        give_ball(m, best);
    }
}

/* --------------------------------------------------------------- Slides */

int match_slide(match *m, int pid, vector dir) {
    player *p = &m->pl[pid];
    if (m->phase != PHASE_PLAY || m->ball.carrier == pid) return 0;
    if (p->state != PS_RUN || p->sluggish > 0.0f || p->slide_cooldown > 0.0f) return 0;
    dir = flat(dir);
    float l = flat_len(dir);
    if (l < 1e-4f) dir = (vector){cosf(p->facing), 0, sinf(p->facing)};
    else dir = vector_scale(dir, 1.0f / l);
    set_state(p, PS_SLIDE, SLIDE_TIME);
    p->slide_cooldown = SLIDE_TIME + SLIDE_RECOVER + SLIDE_COOLDOWN;
    p->slide_dir = dir;
    p->facing = atan2f(dir.z, dir.x);
    p->slide_won = 0;
    p->action = ACT_SLIDE;
    p->action_t = 0.0f;
    m->stats.slides++;
    return 1;
}

/* The ball leaves its carrier (or is poked on) without a kick. */
static void knock_loose(match *m, int by, vector vel) {
    m->pass_to = -1;
    ball_t *b = &m->ball;
    if (b->state != BALL_FREE) {
        m->pl[b->carrier].no_capture = TACKLED_NO_CAPTURE;
        b->carrier = -1;
        b->state = BALL_FREE;
        physics_world_set_enabled(m->world, b->body, 1);
        physics_world_set_position(m->world, b->body, b->pos);
        m->stats.tackles++;
    }
    b->vel = vel;
    b->last_touch = by;
    physics_world_set_velocity(m->world, b->body, vel);
    m->kicks++;
}

/* Does a slider at `s` (going along `d`) reach the ball at `bp` (bit 1:
 * with its sphere, or the leg out in front, low enough) / the body of a
 * player at `cp` (bit 2)? */
static int slide_touch(vector s, vector d, float r, vector bp, vector cp, float cr) {
    int hit = 0;
    vector foot = vector_add(s, vector_scale(d, SLIDE_LEG));
    if (vector_magnitude(vector_sub(bp, s)) < r + BALL_RADIUS + SLIDE_REACH ||
        (bp.y < FOOT_HIGH && flat_len(vector_sub(bp, foot)) < SLIDE_FOOT_R))
        hit |= 1;
    if (flat_len(vector_sub(cp, s)) < r + cr + 0.02f) {
        /* Into the carrier's body: with the ball on the side of them our
         * leg is going in on, it gets it anyway; with it beyond them (from
         * behind, or behind and to the side) we only took the man. */
        vector cb = flat(vector_sub(bp, cp)), cs = flat(vector_sub(foot, cp));
        float c = vector_dot(cb, cs) / (flat_len(cb) * flat_len(cs) + 1e-6f);
        hit |= c > CLEAN_COS ? 1 : 2;
    }
    return hit;
}

static void dead_ball(match *m, restart_kind kind, int team, vector spot);

/* `by` slid into `victim` (the carrier) before getting the ball. */
static void foul(match *m, int by, int victim) {
    player *v = &m->pl[victim];
    const player *f = &m->pl[by];
    set_state(v, PS_DOWN, FOUL_DOWN);
    v->no_capture = FOUL_DOWN;
    v->hit_dir = f->slide_dir;
    v->hit_at = v->pos;
    v->hit_facing = v->facing;
    v->vel = (vector){0, 0, 0};
    v->action = ACT_FOULED;
    v->action_t = 0.0f;
    m->stats.fouls++;
    const pitch *pt = &m->p;
    int t = v->team, pen = match_in_own_box(m, f->team, v->pos);
    vector spot;
    if (pen) {
        spot = (vector){team_dir(t) * (pt->half_len - pt->spot_dist), BALL_RADIUS, 0.0f};
        m->stats.penalties++;
    } else {
        spot = (vector){clampf(m->ball.pos.x, -pt->half_len + 1.0f, pt->half_len - 1.0f), BALL_RADIUS,
                        clampf(m->ball.pos.z, -pt->half_wid + 1.0f, pt->half_wid - 1.0f)};
    }
    dead_ball(m, RESTART_FREE_KICK, t, spot);
    m->restart_foul = 1;
    m->restart_penalty = pen;
}

static void resolve_slides(match *m) {
    ball_t *b = &m->ball;
    for (int i = 0; i < 2 * m->n_per_team; i++) {
        player *p = &m->pl[i];
        if (p->state != PS_SLIDE || i == b->carrier) continue;
        vector poke = {p->slide_dir.x * SLIDE_SPEED * 0.8f, 1.2f, p->slide_dir.z * SLIDE_SPEED * 0.8f};
        if (b->state == BALL_FREE) {
            /* Only push it on if it isn't already running away from us. */
            if ((slide_touch(p->pos, p->slide_dir, p->radius, b->pos, p->pos, -1e3f) & 1) &&
                vector_dot(b->vel, p->slide_dir) < SLIDE_SPEED * 0.8f - 0.5f) {
                knock_loose(m, i, poke);
                p->slide_won = 1;
            }
            continue;
        }
        const player *c = &m->pl[b->carrier];
        if (c->role == ROLE_GK && match_in_own_box(m, c->team, c->pos)) continue;
        int hit = slide_touch(p->pos, p->slide_dir, p->radius, b->pos, c->pos, c->radius);
        if (hit & 1) {
            /* Got the ball first: it goes off along the slide, with some of
             * the carrier's run in it. */
            poke = vector_add(poke, vector_scale(flat(c->vel), 0.3f));
            knock_loose(m, i, poke);
            p->slide_won = 1;
        } else if (hit & 2) {
            if (c->team != p->team && !p->slide_won && !m->cfg.practice) {
                foul(m, i, b->carrier);
                return;
            }
            knock_loose(m, i, vector_add(poke, vector_scale(flat(c->vel), 0.3f)));
        }
    }
}

slide_outcome match_slide_predict(const match *m, int pid, vector dir) {
    const ball_t *b = &m->ball;
    if (b->state == BALL_FREE || b->carrier < 0) return SLIDE_MISSES;
    const player *p = &m->pl[pid], *c = &m->pl[b->carrier];
    if (c->team == p->team) return SLIDE_MISSES;
    float l = flat_len(dir);
    if (l < 1e-4f) return SLIDE_MISSES;
    vector d = vector_scale(flat(dir), 1.0f / l);
    vector s = p->pos, cp = c->pos, off = vector_sub(b->pos, c->pos), cv = flat(c->vel);
    for (float t = 0.0f; t < SLIDE_TIME; t += SIM_DT) {
        float k = 0.45f + 0.55f * (1.0f - t / SLIDE_TIME);
        s = vector_add(s, vector_scale(d, SLIDE_SPEED * k * SIM_DT));
        cp = vector_add(cp, vector_scale(cv, SIM_DT));
        int hit = slide_touch(s, d, p->radius, vector_add(cp, off), cp, c->radius);
        if (hit & 1) return SLIDE_WINS;
        if (hit & 2) return SLIDE_FOULS;
    }
    return SLIDE_MISSES;
}

/* ----------------------------------------------------------- Human side */

static int nearest_to_ball(match *m, int team, int allow_keeper) {
    int best = -1;
    float best_t = 1e9f;
    for (int i = allow_keeper ? 0 : 1; i < m->n_per_team; i++) {
        if (match_player(m, team, i)->absent) continue;
        vector at;
        float t = ai_intercept(m, match_pid(m, team, i), &at);
        if (t < best_t) { best_t = t; best = i; }
    }
    return best;
}

static void apply_human(match *m, int team, const match_input *in, float dt) {
    team_t *tm = &m->team[team];
    ball_t *b = &m->ball;
    int carrier_team = b->carrier >= 0 ? m->pl[b->carrier].team : -1;

    /* Follow the play: when a rival wins the ball or kicks it, jump to
     * whoever can get there soonest (once per event, so it never fights
     * the player's own choice). */
    int allow_gk = match_in_own_box(m, team, b->pos);
    /* A slide is a commitment: don't yank control away mid-lunge or while
     * getting up (the rival passing or scooping up the loose ball would
     * otherwise do it nearly every time). Events wait until it's over and
     * still only switch if they still apply. */
    const player *cur = &m->pl[match_pid(m, team, tm->active)];
    int committed = cur->state == PS_SLIDE || cur->sluggish > 0.0f;
    if (in->switch_player) {
        int n = nearest_to_ball(m, team, allow_gk);
        if (n >= 0) tm->active = n;
    } else if (!committed && carrier_team >= 0 && carrier_team != team &&
               tm->seen_capture != m->stats.captures) {
        tm->active = nearest_to_ball(m, team, 0);
    } else if (!committed && b->state == BALL_FREE && b->last_touch >= 0 &&
               m->pl[b->last_touch].team != team && tm->seen_kick != m->kicks) {
        tm->active = nearest_to_ball(m, team, allow_gk);
    }
    if (!committed || in->switch_player) {
        tm->seen_capture = m->stats.captures;
        tm->seen_kick = m->kicks;
    }

    int pid = match_pid(m, team, tm->active);
    player *p = &m->pl[pid];
    vector mv = flat(in->move);
    float ml = flat_len(mv);
    vector chase_ball = {0, 0, 0};
    int chasing = 0;
    if (m->pass_to == pid && m->pass_time < PASS_AUTO_TIME) {
        /* A pass is on its way to you: run onto it automatically. */
        vector d = flat(vector_sub(ai_receive(m, pid), p->pos));
        float dl = flat_len(d);
        p->want_dir = dl > 0.05f ? vector_scale(d, 1.0f / dl) : (vector){0, 0, 0};
        p->want_speed = clampf(dl / 2.5f, 0.0f, 1.0f);
        p->sprint = dl > 4.0f;
    } else if (in->sprint && b->carrier != pid && carrier_team != team) {
        /* SHIFT without the ball (loose, or a rival's): sprint after it,
         * on the same line the AI's chaser takes. */
        vector d = flat(vector_sub(ai_chase(m, pid, &chase_ball), p->pos));
        float dl = flat_len(d);
        p->want_dir = dl > 0.05f ? vector_scale(d, 1.0f / dl) : (vector){0, 0, 0};
        p->want_speed = 1.0f;
        p->sprint = 1;
        chasing = 1;
    } else {
        p->want_dir = ml > 1e-3f ? vector_scale(mv, 1.0f / ml) : (vector){0, 0, 0};
        p->want_speed = ml > 1.0f ? 1.0f : ml;
        p->sprint = in->sprint;
    }

    if (b->carrier == pid && b->state == BALL_HELD) {
        if (in->shoot_held) m->charge = clampf(m->charge + dt / 0.9f, 0.0f, 1.0f);
        vector facing = {cosf(p->facing), 0, sinf(p->facing)};
        vector aim = ml > 0.2f ? p->want_dir : facing;
        if (in->pass) {
            int to = ai_pick_receiver(m, pid, aim, 0);
            if (to >= 0) ai_pass(m, pid, to);
            else match_kick(m, pid, aim, 13.0f, 0.0f);
        } else if (in->shoot_released) {
            vector g = vector_sub(match_attack_goal(m, team), p->pos);
            float toward = vector_dot(vector_normalize(flat(g)), aim);
            if (toward > 0.2f) {
                /* Up/down on the stick picks the far or near corner. */
                float aim_z = clampf(mv.z * 1.2f, -1.0f, 1.0f);
                if (fabsf(aim_z) < 0.2f) aim_z = (match_rand(m) < 0.5f ? -0.7f : 0.7f);
                match_shoot(m, pid, aim_z, m->charge);
            } else {
                match_kick(m, pid, aim, 14.0f + 12.0f * m->charge, 2.0f + 5.0f * m->charge);
            }
            m->charge = 0.0f;
        }
    } else {
        m->charge = 0.0f;
        if (in->slide) {
            /* While chasing, a slide goes for the ball unless steered. */
            vector sd = ml > 0.2f ? vector_scale(mv, 1.0f / ml)
                      : chasing ? flat(vector_sub(chase_ball, p->pos)) : (vector){0, 0, 0};
            match_slide(m, pid, sd);
        }
        /* Asking for it: the team-mate on the ball passes to you. */
        if (in->pass && carrier_team == team && b->carrier != pid && b->state == BALL_HELD)
            match_pass_to(m, b->carrier, pid);
    }
}

/* ------------------------------------------------------------ Restarts */

static float signf(float v) { return v < 0.0f ? -1.0f : 1.0f; }

/* Wholly over a touchline or goal line (goals are checked first). */
static int ball_out(const match *m) {
    const ball_t *b = &m->ball;
    return fabsf(b->pos.z) > m->p.half_wid + BALL_RADIUS ||
           fabsf(b->pos.x) > m->p.half_len + BALL_RADIUS;
}

static void dead_ball(match *m, restart_kind kind, int team, vector spot);

/* Dead ball: note what restart it gives and pause. */
static void ball_went_out(match *m) {
    ball_t *b = &m->ball;
    const pitch *p = &m->p;
    int touched = b->last_touch >= 0 ? m->pl[b->last_touch].team : 1;
    restart_kind kind;
    int team;
    vector spot;
    if (fabsf(b->pos.x) > p->half_len + BALL_RADIUS) {
        /* Over a goal line: whose goal is it? Team 0 defends -x. */
        float s = signf(b->pos.x), sz = signf(b->pos.z);
        int defender = s > 0.0f ? 1 : 0, attacker = 1 - defender;
        if (m->cfg.practice) {
            kind = defender == 1 ? RESTART_CORNER : RESTART_GOAL_KICK;
            team = 0;
        } else if (touched == defender) {
            kind = RESTART_CORNER;
            team = attacker;
        } else {
            kind = RESTART_GOAL_KICK;
            team = defender;
        }
        if (kind == RESTART_CORNER)
            spot = (vector){s * (p->half_len - 0.4f), BALL_RADIUS, sz * (p->half_wid - 0.4f)};
        else
            spot = (vector){s * (p->half_len - p->six_depth), BALL_RADIUS, sz * 0.5f * p->six_half_w};
    } else {
        kind = RESTART_THROW_IN;
        team = m->cfg.practice ? 0 : 1 - touched;
        spot = (vector){clampf(b->pos.x, -p->half_len + 0.6f, p->half_len - 0.6f), BALL_RADIUS,
                        signf(b->pos.z) * p->half_wid};
    }

    dead_ball(m, kind, team, spot);
}

/* Stop play for a restart of `kind` by `team` at `spot`. */
static void dead_ball(match *m, restart_kind kind, int team, vector spot) {
    ball_t *b = &m->ball;
    /* A carried ball goes dead where it is. */
    if (b->state != BALL_FREE) {
        b->carrier = -1;
        b->state = BALL_FREE;
        physics_world_set_enabled(m->world, b->body, 1);
        physics_world_set_position(m->world, b->body, b->pos);
        physics_world_set_velocity(m->world, b->body, b->vel);
    }
    m->pass_to = -1;
    m->charge = 0.0f;
    m->restart = kind;
    m->restart_team = team;
    m->restart_spot = spot;
    m->restart_taker = -1;
    m->restart_offside = m->restart_foul = m->restart_penalty = 0;
    m->offside_mask = 0;
    m->offside_team = -1;
    if (kind == RESTART_THROW_IN) m->stats.throw_ins++;
    else if (kind == RESTART_CORNER) m->stats.corners++;
    else if (kind == RESTART_GOAL_KICK) m->stats.goal_kicks++;
    m->phase = PHASE_OUT;
    m->phase_time = 0.0f;
}

/* Put the taker on the spot with the ball, facing into the play. */
static void setup_restart(match *m) {
    const pitch *pt = &m->p;
    int t = m->restart_team;
    vector spot = m->restart_spot;
    int taker = -1;
    if (m->restart == RESTART_GOAL_KICK && !match_player(m, t, 0)->absent) {
        taker = match_pid(m, t, 0);
    } else {
        float best = 1e9f;
        for (int pass = 0; pass < 2 && taker < 0; pass++)   /* outfield first, then anyone */
            for (int i = pass ? 0 : 1; i < m->n_per_team; i++) {
                player *q = match_player(m, t, i);
                float d = flat_len(vector_sub(q->pos, spot));
                if (!q->absent && d < best) { best = d; taker = match_pid(m, t, i); }
            }
    }
    vector aim;
    if (m->restart == RESTART_THROW_IN)
        aim = (vector){0.6f * team_dir(t), 0, -signf(spot.z)};
    else if (m->restart == RESTART_FREE_KICK)
        aim = (vector){team_dir(t), 0, 0};
    else if (m->restart == RESTART_CORNER)
        aim = vector_sub((vector){signf(spot.x) * (pt->half_len - pt->spot_dist), 0, 0}, flat(spot));
    else
        aim = (vector){team_dir(t), 0, 0};
    aim = vector_scale(aim, 1.0f / flat_len(aim));

    player *k = &m->pl[taker];
    float face = atan2f(aim.z, aim.x);
    k->pos = vector_sub(spot, vector_scale(aim, orbit_radius(k)));
    k->pos.y = k->radius;
    k->vel = (vector){0, 0, 0};
    k->facing = face;
    orient_facing(k->rot, face);
    if (k->state == PS_SLIDE) set_state(k, PS_RUN, 0.0f);
    k->sluggish = 0.0f;
    k->no_capture = 0.0f;
    sync_player_bodies(m);

    ball_t *b = &m->ball;
    b->pos = spot;
    b->vel = (vector){0, 0, 0};
    if (b->state != BALL_FREE) { b->carrier = -1; b->state = BALL_FREE; }
    give_ball(m, taker);
    m->stats.captures--;          /* placing it isn't winning it */
    b->protect = 0.0f;
    m->restart_taker = taker;
    m->phase = PHASE_RESTART;
    m->phase_time = 0.0f;
}

/* Rivals stand back while a restart is pending. */
static void keep_back(match *m) {
    int rt = m->restart_team, t = 1 - rt;
    vector c = m->restart_spot;
    float keep = m->restart == RESTART_CORNER || m->restart == RESTART_FREE_KICK
                     ? clampf(m->p.circle_r, 5.0f, 9.15f) : THROW_KEEP_AWAY;
    if (m->restart_penalty) {
        /* Everyone out of the box but the taker and the defending keeper. */
        for (int i = 0; i < 2 * m->n_per_team; i++) {
            player *p = &m->pl[i];
            if (p->absent || i == m->restart_taker || (p->team == t && p->index == 0)) continue;
            if (match_in_own_box(m, t, p->pos))
                p->pos.x = -team_dir(t) * m->p.half_len + team_dir(t) * (m->p.box_depth + p->radius);
        }
    }
    for (int i = 0; i < m->n_per_team; i++) {
        player *p = match_player(m, t, i);
        if (p->absent) continue;
        if (m->restart == RESTART_GOAL_KICK) {
            /* Out of the taker's penalty area, through its front edge. */
            if (match_in_own_box(m, rt, p->pos))
                p->pos.x = -team_dir(rt) * m->p.half_len + team_dir(rt) * (m->p.box_depth + p->radius);
            continue;
        }
        vector d = flat(vector_sub(p->pos, c));
        float l = flat_len(d), min = keep + p->radius;
        if (l >= min) continue;
        vector n = l > 1e-3f ? vector_scale(d, 1.0f / l)
                             : vector_scale(flat(c), -1.0f / fmaxf(flat_len(c), 1e-3f));
        p->pos = vector_add(c, vector_scale(n, min));
        p->pos.y = p->radius;
    }
    sync_player_bodies(m);
}

/* The ball's latest toucher against the offside snapshot of the last
 * kick: an opponent clears it, a flagged team-mate is caught. */
static int check_offside(match *m) {
    int who = m->ball.last_touch;
    if (m->offside_team < 0 || who < 0) return 0;
    /* An opponent, or an onside team-mate receiving it, ends it. */
    int flagged = (m->offside_mask & (1u << who)) != 0;
    if (m->pl[who].team != m->offside_team || (!flagged && who != m->offside_kicker)) {
        m->offside_mask = 0;
        m->offside_team = -1;
        return 0;
    }
    if (!flagged) return 0;
    const pitch *p = &m->p;
    vector at = m->pl[who].pos;
    vector spot = {clampf(at.x, -p->half_len + 1.0f, p->half_len - 1.0f), BALL_RADIUS,
                   clampf(at.z, -p->half_wid + 1.0f, p->half_wid - 1.0f)};
    dead_ball(m, RESTART_FREE_KICK, 1 - m->pl[who].team, spot);
    m->restart_offside = 1;
    m->stats.offsides++;
    return 1;
}

/* ---------------------------------------------------------------- Tick */

static int ball_in_goal(const match *m, int *scoring_team) {
    const ball_t *b = &m->ball;
    if (fabsf(b->pos.z) > m->p.goal_half_w || b->pos.y > m->p.goal_h) return 0;
    if (b->pos.x > m->p.half_len + BALL_RADIUS) { *scoring_team = 0; return 1; }
    if (b->pos.x < -(m->p.half_len + BALL_RADIUS)) { *scoring_team = 1; return 1; }
    return 0;
}

/* A keeper's reflex (AI or human-controlled alike): once a ball heading
 * into the goal is about to arrive out of reach, launch at where it will
 * cross the keeper's line, taking off hard enough to get the hands there
 * in time if that's within DIVE_SPEED / JUMP_SPEED, else as far as it can. */
static void keeper_reflex(match *m, int team) {
    player *k = match_player(m, team, 0);
    const ball_t *b = &m->ball;
    if (k->absent || k->state != PS_RUN) return;
    if (b->state != BALL_FREE || m->kick_age < KEEPER_REACT) return;
    float d = team_dir(team), gx = -d * m->p.half_len;
    if (b->vel.x * d > -5.0f || !match_in_own_box(m, team, k->pos)) return;   /* not coming at us */
    float t = (k->pos.x - b->pos.x) / b->vel.x;
    if (t <= 0.0f || t > DIVE_LEAD) return;
    /* Only for balls on target (or near enough to be unsure). */
    float tg = (gx - b->pos.x) / b->vel.x;
    float zg = b->pos.z + b->vel.z * tg;
    float yg = b->pos.y + b->vel.y * tg - 0.5f * GRAVITY * tg * tg;
    if (fabsf(zg) > m->p.goal_half_w + 0.6f || yg > m->p.goal_h + 0.5f) return;
    vector q = {k->pos.x, fmaxf(b->pos.y + b->vel.y * t - 0.5f * GRAVITY * t * t, BALL_RADIUS),
                b->pos.z + b->vel.z * t};
    float reach = k->radius + BALL_RADIUS + CAPTURE_MARGIN + KEEPER_HANDS;
    vector off = vector_sub(q, k->pos);
    float dist = vector_magnitude(off);
    if (dist < reach - 0.3f) return;                 /* straight at us: just take it */
    /* Where the centre must be for the hands to meet it. */
    vector c = vector_sub(q, vector_scale(off, (reach - 0.35f) / dist));
    float vz = clampf((c.z - k->pos.z) / t, -DIVE_SPEED, DIVE_SPEED);
    float vy = clampf((c.y - k->pos.y + 0.5f * GRAVITY * t * t) / t, DIVE_MIN_UP, JUMP_SPEED);
    k->vel = (vector){0.0f, vy, vz};
    set_state(k, PS_AIRBORNE, 0.0f);
    k->facing = atan2f(-b->vel.z, -b->vel.x);       /* face the shot */
    k->action = vz * cosf(k->facing) >= 0.0f ? ACT_DIVE_R : ACT_DIVE_L;
    k->action_t = 0.0f;
    m->stats.dives++;
}

void match_tick(match *m, const match_input *in) {
    const float dt = SIM_DT;
    m->time += dt;
    m->phase_time += dt;
    m->pass_time += dt;
    m->kick_age += dt;
    ball_t *b = &m->ball;

    switch (m->phase) {
    case PHASE_KICKOFF:
        /* The human taking the kickoff can start it early by playing the
         * ball (otherwise the press would be swallowed by the countdown). */
        if (m->phase_time >= KICKOFF_TIME ||
            (in && m->team[m->kickoff_team].human && (in->pass || in->shoot_released))) {
            m->phase = PHASE_PLAY;
            m->phase_time = 0.0f;
        }
        break;
    case PHASE_GOAL:
        if (m->phase_time >= GOAL_TIME) {
            m->kickoff_team = m->cfg.practice ? 0 : 1 - m->last_scorer_team;
            if (m->cfg.minutes > 0.0f && m->clock >= m->cfg.minutes * 60.0f) {
                m->phase = PHASE_FULLTIME;
                m->phase_time = 0.0f;
            } else {
                setup_kickoff(m);
            }
        }
        break;
    case PHASE_OUT:
        if (m->phase_time >= (m->restart_foul ? FOUL_TIME : OUT_TIME)) setup_restart(m);
        break;
    case PHASE_RESTART:
        break;
    case PHASE_PLAY:
        m->clock += dt;
        if (m->cfg.minutes > 0.0f && m->clock >= m->cfg.minutes * 60.0f) {
            m->phase = PHASE_FULLTIME;
            m->phase_time = 0.0f;
        }
        break;
    case PHASE_FULLTIME:
        break;
    }

    int playing = m->phase == PHASE_PLAY;
    /* Everyone moves and thinks while a restart is set up, too. */
    int live = playing || m->phase == PHASE_RESTART;
    int n = 2 * m->n_per_team;
    for (int i = 0; i < n; i++) {
        player *p = &m->pl[i];
        team_t *tm = &m->team[p->team];
        if (p->absent) continue;
        p->sprint = 0;
        if (!live) {
            /* Dead ball, celebrations, full time: ease off. */
            p->want_dir = (vector){0, 0, 0};
            p->want_speed = 0.0f;
            continue;
        }
        if (tm->human && p->index == tm->active && in) continue;
        if (m->phase == PHASE_RESTART && i == m->restart_taker) continue;
        ai_think(m, i, dt);
    }
    if (m->phase == PHASE_RESTART) {
        /* The taker: an AI one after a beat, a human one when they like
         * (or the AI does it for them after RESTART_WAIT). */
        int k = m->restart_taker;
        const team_t *tm = &m->team[m->pl[k].team];
        int by_human = tm->human && tm->active == m->pl[k].index && in;
        if (m->phase_time > (by_human ? RESTART_WAIT : m->restart_foul ? FOUL_RESTART_AI : RESTART_AI_DELAY))
            ai_take_restart(m, k);
    }
    if (live && in) {
        for (int t = 0; t < 2; t++)
            if (m->team[t].human) apply_human(m, t, in, dt);
    }

    if (playing) {
        keeper_reflex(m, 0);
        keeper_reflex(m, 1);
    }
    move_players(m, dt, m->phase == PHASE_KICKOFF);
    if (m->phase == PHASE_RESTART) keep_back(m);
    if (playing) resolve_slides(m);

    if (b->state == BALL_FREE) {
        update_free(m, dt);
    } else {
        /* The keeper may not hold on forever: punt it upfield. */
        player *c = &m->pl[b->carrier];
        if (playing && c->role == ROLE_GK && b->state == BALL_HELD &&
            b->held_time > KEEPER_HOLD_MAX) {
            match_kick(m, b->carrier, (vector){team_dir(c->team), 0, 0}, 20.0f, 6.0f);
        }
        update_held(m, dt);
        /* Keep the physics world's clock (and kinematic contacts) moving. */
        physics_world_advance(m->world, dt);
    }
    spin_ball(b, dt);
    if (m->phase == PHASE_RESTART && b->state == BALL_FREE) {
        /* Taken: play on. */
        m->phase = PHASE_PLAY;
        m->phase_time = 0.0f;
        m->restart_kicks = m->kicks;
    }

    int scorer;
    if (m->phase != PHASE_PLAY) return;
    if (check_offside(m)) return;
    if (ball_in_goal(m, &scorer)) {
        /* Straight in from a throw-in doesn't count: it's just out. */
        if (m->restart == RESTART_THROW_IN && m->kicks == m->restart_kicks &&
            b->last_touch == m->restart_taker) {
            ball_went_out(m);
            return;
        }
        m->team[scorer].score++;
        m->last_scorer_team = scorer;
        m->last_scorer = b->last_touch;
        m->phase = PHASE_GOAL;
        m->phase_time = 0.0f;
    } else if (ball_out(m)) {
        ball_went_out(m);
    }
}
