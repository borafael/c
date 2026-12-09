/* Computer players. Each tick ai_think writes a player's intent
 * (want_dir / want_speed / sprint) and, for the carrier, may start a
 * pass or a shot. Decisions that would jitter if re-taken every tick
 * (carrier choices) run on a short per-player think timer.
 *
 * Shape of the team:
 *   - one player presses the ball (the one who gets there soonest), a
 *     second covers goal-side when the rivals have it;
 *   - everyone else holds a formation slot that slides with the ball and
 *     pushes up when the team is in possession;
 *   - team-mates keep clear of their own carrier, since touching the
 *     carried ball would steal it (friendly fire is on);
 *   - restarts: short throws to a free mate, corners crossed towards the
 *     penalty spot, goal kicks played out or launched upfield. */

#include "match.h"

#include <math.h>
#include <stddef.h>

#define THINK_INTERVAL  0.12f
#define MATE_CLEARANCE  3.6f
#define PRESSURE_DIST   2.8f
#define LANE_CLEAR      1.3f
#define SLIDE_CHANCE    2.5f     /* per second, in range of a carrier, when it looks clean */
#define SLIDE_AIM_ERR   0.45f    /* radians, either side */
#define SLIDE_RECKLESS  0.04f    /* per second when it would be a foul (misjudged) */
#define SLIDE_SAFE_COS  0.5f     /* ball within 60 degrees of our side of the carrier */
#define PLAYER_SPEED_AI 7.0f     /* m/s, rough closing speed for leads */

static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static vector flat(vector v) { return (vector){v.x, 0.0f, v.z}; }
static float flat_len(vector v) { return sqrtf(v.x * v.x + v.z * v.z); }
static float flat_dist(vector a, vector b) { return flat_len(vector_sub(a, b)); }

static vector dir_to(vector from, vector to) {
    vector d = flat(vector_sub(to, from));
    float l = flat_len(d);
    return l > 1e-4f ? vector_scale(d, 1.0f / l) : (vector){0, 0, 0};
}

/* Drive toward a point, easing off as we arrive. */
static void seek(player *p, vector target, float urgency) {
    float d = flat_dist(p->pos, target);
    p->want_dir = dir_to(p->pos, target);
    p->want_speed = clampf(d / 2.5f, 0.0f, 1.0f) * urgency;
}

static float seg_dist(vector p, vector a, vector b) {
    vector ab = flat(vector_sub(b, a)), ap = flat(vector_sub(p, a));
    float l2 = vector_dot(ab, ab);
    float t = l2 > 1e-6f ? clampf(vector_dot(ap, ab) / l2, 0.0f, 1.0f) : 0.0f;
    return flat_len(vector_sub(ap, vector_scale(ab, t)));
}

/* Closest rival to the segment a-b (how open a passing / shooting lane is). */
static float lane_open(match *m, int team, vector a, vector b, int skip_keeper) {
    float best = 1e9f;
    for (int i = skip_keeper ? 1 : 0; i < m->n_per_team; i++) {
        player *o = match_player(m, 1 - team, i);
        if (o->absent) continue;
        float d = seg_dist(o->pos, a, b) - o->radius;
        if (d < best) best = d;
    }
    return best;
}

static float nearest_rival(match *m, int team, vector at, int *who) {
    float best = 1e9f;
    for (int i = 0; i < m->n_per_team; i++) {
        if (match_player(m, 1 - team, i)->absent) continue;
        float d = flat_dist(match_player(m, 1 - team, i)->pos, at);
        if (d < best) { best = d; if (who) *who = i; }
    }
    return best;
}

/* ------------------------------------------------------- Interception */

float ai_intercept(const match *m, int pid, vector *at) {
    const player *p = &m->pl[pid];
    const ball_t *b = &m->ball;
    float speed = p->role == ROLE_GK ? 5.6f : 6.2f;
    float reach = p->radius + BALL_RADIUS;
    if (b->state != BALL_FREE) {
        *at = b->pos;
        return fmaxf(flat_dist(p->pos, b->pos) - reach, 0.0f) / speed;
    }
    /* Free ball: exponential roll-out, sampled every 0.1 s. */
    const float k = 0.55f;
    for (int i = 1; i <= 30; i++) {
        float t = 0.1f * (float)i;
        float s = (1.0f - expf(-k * t)) / k;
        vector q = {b->pos.x + b->vel.x * s, BALL_RADIUS, b->pos.z + b->vel.z * s};
        float lim_x = m->p.half_len + m->p.margin, lim_z = m->p.half_wid + m->p.margin;
        q.x = clampf(q.x, -lim_x, lim_x);
        q.z = clampf(q.z, -lim_z, lim_z);
        float need = fmaxf(flat_dist(p->pos, q) - reach, 0.0f) / speed + 0.1f;
        if (need <= t) { *at = q; return t; }
    }
    float s = 1.0f / k;
    *at = (vector){b->pos.x + b->vel.x * s, BALL_RADIUS, b->pos.z + b->vel.z * s};
    at->x = clampf(at->x, -(m->p.half_len + m->p.margin), m->p.half_len + m->p.margin);
    at->z = clampf(at->z, -(m->p.half_wid + m->p.margin), m->p.half_wid + m->p.margin);
    return 3.0f + flat_dist(p->pos, *at) / speed;
}

/* Where the receiver of a pass should be: the spot it was aimed at (it
 * arrives there at PASS_ARRIVE), so long as the ball is still heading
 * there and we can make it in time; otherwise wherever we can meet it. */
vector ai_receive(const match *m, int pid) {
    const player *p = &m->pl[pid];
    const ball_t *b = &m->ball;
    vector at;
    ai_intercept(m, pid, &at);
    vector to_t = flat(vector_sub(m->pass_target, b->pos));
    float dt_ = flat_len(to_t), v = flat_len(b->vel);
    if (b->state != BALL_FREE || v < 1.0f || dt_ < 0.5f) return at;
    if (vector_dot(to_t, flat(b->vel)) < 0.9f * dt_ * v) return at;   /* deflected */
    const float k = 0.55f;                                           /* ROLL_FRICTION */
    float frac = k * dt_ / v;
    float t_ball = frac < 0.98f ? -logf(1.0f - frac) / k : 6.0f;
    float t_me = flat_dist(p->pos, m->pass_target) / (PLAYER_SPEED_AI * 1.3f);
    return t_me <= t_ball + 0.2f ? m->pass_target : at;
}

/* Where a chaser runs to win the ball (`ball_at`: where the ball will be;
 * the run itself may differ, to go round a carrier's body). */
vector ai_chase(const match *m, int pid, vector *ball_at) {
    const player *p = &m->pl[pid];
    const ball_t *b = &m->ball;
    vector at;
    ai_intercept(m, pid, &at);
    *ball_at = at;
    /* Against a carrier, aim at the ball itself, a beat ahead. */
    if (b->state != BALL_FREE) {
        const player *c = &m->pl[b->carrier];
        /* Cut it off: lead the run by roughly our time to get there. */
        float lead = clampf(flat_dist(p->pos, b->pos) / PLAYER_SPEED_AI, 0.25f, 1.0f);
        at = vector_add(b->pos, vector_scale(flat(c->vel), lead));
        *ball_at = at;
        /* The ball is in front of the carrier: from behind, go round
         * its body (on our side of it) instead of into its back. */
        vector to_at = flat(vector_sub(at, p->pos)), to_c = flat(vector_sub(c->pos, p->pos));
        float la = flat_len(to_at);
        if (la > 1e-3f) {
            vector u = vector_scale(to_at, 1.0f / la);
            float along = vector_dot(to_c, u);
            vector perp = vector_sub(to_c, vector_scale(u, along));
            float clear = p->radius + c->radius + 0.25f;
            if (along > 0.0f && along < la && flat_len(perp) < clear) {
                float pl = flat_len(perp);
                vector side = pl > 1e-3f ? vector_scale(perp, -1.0f / pl)
                                         : (vector){-u.z, 0, u.x};
                at = vector_add(c->pos, vector_scale(side, clear + 0.2f));
            }
        }
    }
    return at;
}

/* Team's outfield player who reaches the ball first (and second). */
static void chasers(match *m, int team, int *first, int *second) {
    float t1 = 1e9f, t2 = 1e9f;
    *first = *second = -1;
    for (int i = 1; i < m->n_per_team; i++) {
        int pid = match_pid(m, team, i);
        if (pid == m->ball.carrier || m->pl[pid].absent) continue;
        vector at;
        float t = ai_intercept(m, pid, &at);
        if (t < t1) { t2 = t1; *second = *first; t1 = t; *first = pid; }
        else if (t < t2) { t2 = t; *second = pid; }
    }
}

/* ---------------------------------------------------------- Formation */

static int team_has_ball(const match *m, int team) {
    return m->ball.carrier >= 0 && m->pl[m->ball.carrier].team == team;
}

/* Where a player wants to be, in its team's frame scaled to [-1, 1]
 * (own goal line -> rival goal line), then to world. */
static vector formation_spot(match *m, const player *p) {
    float d = team_dir(p->team), hl = m->p.half_len;
    float bx = clampf(m->ball.pos.x * d / hl, -1.0f, 1.0f);
    float bz = clampf(m->ball.pos.z / m->p.half_wid, -1.0f, 1.0f);
    int ours = team_has_ball(m, p->team);
    float tx, tz;
    if (ours) {
        /* Attacking: the shape moves up with the ball and past it.
         * Forwards run in behind, up to the offside line; midfielders
         * get level with or beyond the ball to offer passes; defenders
         * step up behind them. */
        tx = p->home.x * 0.5f + bx * 0.55f + 0.18f;
        if (p->role == ROLE_FWD) tx = fmaxf(tx, bx + 0.30f);
        else if (p->role == ROLE_MID) tx = fmaxf(tx, bx + 0.08f);
        else tx = fmaxf(tx, bx - 0.40f);
        /* Onside: a stride short of the line (the ball itself is never
         * offside, so a run level with the ball is always fine). */
        float line = fmaxf(match_offside_line(m, p->team), m->ball.pos.x * d) / hl;
        tx = fminf(tx, line - 0.8f / hl);
        tx = clampf(tx, -0.85f, 0.92f);
        /* Stretch the play: forwards wide, everyone else spread. */
        float wide = p->role == ROLE_FWD ? 1.0f : 0.9f;
        tz = clampf(p->home.z * wide + bz * 0.22f, -0.9f, 0.9f);
    } else {
        tx = clampf(p->home.x * 0.6f + bx * 0.42f - 0.10f, -0.88f, 0.9f);
        /* Defenders never sit higher than the ball when defending. */
        if (p->role == ROLE_DEF) tx = fminf(tx, bx - 0.05f);
        tz = clampf(p->home.z * 0.85f + bz * 0.28f, -0.9f, 0.9f);
    }
    return (vector){tx * hl * d, p->radius, tz * m->p.half_wid};
}

/* -------------------------------------------------------------- Passes */

int ai_pick_receiver(match *m, int pid, vector prefer, int require_open) {
    player *a = &m->pl[pid];
    float d = team_dir(a->team);
    float pl = flat_len(prefer);
    int best = -1;
    float best_s = -1e9f;
    for (int i = 0; i < m->n_per_team; i++) {
        int tid = match_pid(m, a->team, i);
        if (tid == pid || m->pl[tid].absent) continue;
        if (match_offside_position(m, tid)) continue;
        player *t = &m->pl[tid];
        float dist = flat_dist(a->pos, t->pos);
        if (dist < 3.5f || dist > 1.6f * m->p.half_len) continue;
        vector to = dir_to(a->pos, t->pos);
        float align = pl > 1e-3f ? vector_dot(to, vector_scale(prefer, 1.0f / pl)) : 0.0f;
        if (pl > 1e-3f && align < 0.3f) continue;
        float lane = lane_open(m, a->team, a->pos, t->pos, 0);
        /* Longer passes give rivals longer to get across. */
        if (require_open && lane < LANE_CLEAR + 0.05f * dist) continue;
        float fwd = (t->pos.x - a->pos.x) * d / m->p.half_len;
        float space = fminf(nearest_rival(m, a->team, t->pos, NULL), 8.0f);
        float s = 2.0f * fwd + 0.25f * space + 0.4f * fminf(lane, 4.0f) - 0.03f * dist + 3.0f * align;
        if (t->role == ROLE_GK) s -= 3.0f;
        if (s > best_s) { best_s = s; best = tid; }
    }
    return best;
}

/* Room ahead of a receiver for a through ball: the point to play it to,
 * if the receiver gets there before any rival. */
static int through_target(match *m, int pid, int to, vector *target) {
    const player *a = &m->pl[pid], *r = &m->pl[to];
    float d = team_dir(r->team);
    if ((r->pos.x - a->pos.x) * d < 3.0f || r->role == ROLE_GK) return 0;
    float room = m->p.half_len - r->pos.x * d - 5.0f;
    float lead = fminf(room, 10.0f);
    if (lead < 4.0f) return 0;
    vector t = {r->pos.x + d * lead, BALL_RADIUS, r->pos.z * 0.8f};
    /* The runner (at a sprint) must beat every rival to it. */
    float mine = flat_dist(r->pos, t) / (PLAYER_SPEED_AI * 1.2f);
    for (int i = 0; i < m->n_per_team; i++) {
        const player *o = match_player(m, 1 - r->team, i);
        if (o->absent) continue;
        float speed = o->role == ROLE_GK ? 6.5f : PLAYER_SPEED_AI;
        float reach = o->role == ROLE_GK ? 1.5f : 0.6f;
        if ((flat_dist(o->pos, t) - reach) / speed < mine + 0.15f) return 0;
    }
    *target = t;
    return 1;
}

int ai_pass(match *m, int pid, int to) {
    vector t;
    if (through_target(m, pid, to, &t)) {
        int chip = lane_open(m, m->pl[pid].team, m->pl[pid].pos, t, 1) < LANE_CLEAR;
        if (match_pass_at(m, pid, to, t, chip)) return 1;
    }
    return match_pass_to(m, pid, to);
}

/* A forward with room to run into behind the defence, if any. */
static int through_runner(match *m, int pid) {
    const player *a = &m->pl[pid];
    for (int i = 1; i < m->n_per_team; i++) {
        int tid = match_pid(m, a->team, i);
        if (tid == pid || m->pl[tid].absent || match_offside_position(m, tid)) continue;
        vector t;
        if (through_target(m, pid, tid, &t)) return tid;
    }
    return -1;
}

/* ------------------------------------------------------------- Roles */

static void think_carrier(match *m, int pid, float dt) {
    player *p = &m->pl[pid];
    ball_t *b = &m->ball;
    if (b->state != BALL_HELD) { p->want_speed = 0.3f; return; }
    float d = team_dir(p->team);
    vector goal = match_attack_goal(m, p->team);
    float dg = flat_dist(p->pos, goal);
    float pressure = nearest_rival(m, p->team, p->pos, NULL);

    m->think[pid] -= dt;
    if (m->think[pid] <= 0.0f) {
        m->think[pid] = THINK_INTERVAL;
        float range = clampf(0.62f * m->p.half_len, 9.0f, 32.0f);
        int angle_ok = fabsf(p->pos.z) < m->p.half_wid * 0.75f;
        if (dg < range && angle_ok) {
            /* Aim at the corner the keeper is furthest from. */
            player *gk = match_player(m, 1 - p->team, 0);
            float aim = gk->absent ? (match_rand(m) < 0.5f ? -0.8f : 0.8f)
                                   : (gk->pos.z > 0.0f ? -0.8f : 0.8f);
            vector tgt = {goal.x, 0, aim * m->p.goal_half_w};
            float lane = lane_open(m, p->team, p->pos, tgt, 1);
            float close = 1.0f - dg / range;
            float chance = lane > 0.6f ? 0.35f + 0.6f * close : 0.08f + 0.3f * close;
            if (match_rand(m) < chance) {
                match_shoot(m, pid, aim, clampf(0.45f + 0.5f * (dg / range), 0.0f, 1.0f));
                return;
            }
        }
        /* A team-mate with room behind the defence: put them through. */
        int runner = through_runner(m, pid);
        if (runner >= 0 && match_rand(m) < 0.35f) {
            ai_pass(m, pid, runner);
            return;
        }
        /* Every possession gets its own patience. */
        float patience = 0.9f + 1.8f * match_rand(m);
        /* With open grass ahead, keep running: patience only runs out
         * once someone is closing in (or after a long time on the ball). */
        int impatient = b->held_time > (pressure < 8.0f ? patience : 3.0f * patience);
        if ((pressure < PRESSURE_DIST && match_rand(m) < 0.55f) || impatient) {
            int to = ai_pick_receiver(m, pid, (vector){0, 0, 0}, 1);
            if (to >= 0) {
                ai_pass(m, pid, to);
                return;
            }
        }
    }

    /* Dribble at goal, bending away from rivals in front. */
    vector want = dir_to(p->pos, (vector){goal.x - d * 2.0f, 0, goal.z * 0.5f});
    for (int i = 0; i < m->n_per_team; i++) {
        player *o = match_player(m, 1 - p->team, i);
        if (o->absent) continue;
        vector off = flat(vector_sub(p->pos, o->pos));
        float l = flat_len(off);
        if (l > 6.0f || l < 1e-3f) continue;
        float ahead = -vector_dot(vector_scale(off, 1.0f / l), want);
        if (ahead < -0.2f) continue;
        want = vector_add(want, vector_scale(off, (6.0f - l) / (6.0f * l) * 1.4f));
    }
    /* Don't dribble into the boards. */
    float lz = m->p.half_wid - 2.0f;
    if (p->pos.z >  lz) want.z -= (p->pos.z - lz) * 0.6f;
    if (p->pos.z < -lz) want.z -= (p->pos.z + lz) * 0.6f;
    p->want_dir = dir_to((vector){0, 0, 0}, want);
    p->want_speed = 1.0f;
}

static void think_keeper(match *m, int pid, float dt) {
    player *p = &m->pl[pid];
    ball_t *b = &m->ball;
    float d = team_dir(p->team);
    vector goal = {-d * m->p.half_len, 0, 0};

    if (b->carrier == pid) {
        if (b->state != BALL_HELD) return;
        p->want_speed = 0.0f;
        if (b->held_time > 0.9f) {
            int to = ai_pick_receiver(m, pid, (vector){0, 0, 0}, 1);
            if (to >= 0) match_pass_to(m, pid, to);
            else match_kick(m, pid, (vector){d, 0, (match_rand(m) - 0.5f) * 0.8f}, 19.0f, 6.5f);
        }
        (void)dt;
        return;
    }

    /* Claim loose balls in the box if no team-mate is clearly closer. */
    if (b->state == BALL_FREE && match_in_own_box(m, p->team, b->pos)) {
        vector at;
        float mine = ai_intercept(m, pid, &at);
        int c1, c2;
        chasers(m, p->team, &c1, &c2);
        vector tmp;
        float theirs = c1 >= 0 ? ai_intercept(m, c1, &tmp) : 1e9f;
        if (mine <= theirs + 0.3f) {
            seek(p, at, 1.0f);
            p->want_speed = 1.0f;
            p->sprint = 1;
            return;
        }
    }
    /* Rival dribbling into the box: come out and smother it. */
    if (b->carrier >= 0 && m->pl[b->carrier].team != p->team &&
        match_in_own_box(m, p->team, b->pos) && flat_dist(p->pos, b->pos) < 7.0f) {
        seek(p, b->pos, 1.0f);
        p->want_speed = 1.0f;
        return;
    }

    /* Default: on the line between ball and goal centre, coming off the
     * line as the ball gets closer. */
    vector to_ball = flat(vector_sub(b->pos, goal));
    float dist = flat_len(to_ball);
    float off = clampf(0.14f * dist, 0.8f, m->p.box_depth * 0.45f);
    vector spot = dist > 1e-3f ? vector_add(goal, vector_scale(to_ball, off / dist))
                               : (vector){goal.x + d * off, 0, 0};
    spot.z = clampf(spot.z, -m->p.goal_half_w * 0.9f, m->p.goal_half_w * 0.9f);
    if (spot.x * d < -m->p.half_len + 0.6f) spot.x = d * (-m->p.half_len + 0.6f);

    /* A shot on the way: get across to where it crosses our line. */
    if (b->state == BALL_FREE && b->vel.x * d < -7.0f) {
        float t = (spot.x - b->pos.x) / b->vel.x;
        if (t > 0.0f && t < 1.5f) {
            float z = b->pos.z + b->vel.z * t;
            if (fabsf(z) < m->p.goal_half_w + 1.0f) {
                spot.z = clampf(z, -m->p.goal_half_w, m->p.goal_half_w);
                p->sprint = 1;
            }
        }
    }
    spot.y = p->radius;
    seek(p, spot, 1.0f);
}

void ai_think(match *m, int pid, float dt) {
    player *p = &m->pl[pid];
    ball_t *b = &m->ball;
    p->sprint = 0;
    if (p->role == ROLE_GK) { think_keeper(m, pid, dt); return; }
    if (b->carrier == pid) { think_carrier(m, pid, dt); return; }

    if (m->pass_to == pid && b->state == BALL_FREE) {
        /* A pass is coming: go and meet it. */
        /* A pass is coming: get to it and settle (not charging at it, which
         * would add our speed to the ball's and knock it off us). */
        vector at = ai_receive(m, pid);
        seek(p, at, 1.0f);
        p->sprint = flat_dist(p->pos, at) > 4.0f;
        return;
    }

    int ours = team_has_ball(m, p->team);
    vector spot = formation_spot(m, p);

    if (ours) {
        /* Support: offer an angle, but keep off the carrier's ball. */
        player *c = &m->pl[b->carrier];
        vector away = flat(vector_sub(spot, c->pos));
        float l = flat_len(away);
        if (l < MATE_CLEARANCE + 2.0f) {
            vector dirv = l > 1e-3f ? vector_scale(away, 1.0f / l)
                                    : (vector){0, 0, p->index & 1 ? 1.0f : -1.0f};
            spot = vector_add(c->pos, vector_scale(dirv, MATE_CLEARANCE + 2.0f));
        }
        seek(p, spot, 1.0f);
        /* Get forward to support: sprint when well short of the spot. */
        float d = team_dir(p->team);
        if ((spot.x - p->pos.x) * d > 4.0f && flat_dist(p->pos, spot) > 6.0f) p->sprint = 1;
        /* Never wander onto it by accident. */
        vector from_c = flat(vector_sub(p->pos, c->pos));
        float fl = flat_len(from_c);
        if (fl < MATE_CLEARANCE && fl > 1e-3f) {
            p->want_dir = vector_scale(from_c, 1.0f / fl);
            p->want_speed = 1.0f;
        }
        return;
    }

    int c1, c2;
    chasers(m, p->team, &c1, &c2);
    if (pid == c1) {
        vector ball_at, at = ai_chase(m, pid, &ball_at);
        seek(p, at, 1.0f);
        p->want_speed = 1.0f;
        p->sprint = flat_dist(p->pos, at) > 6.0f;
        /* Close on a carrier: now and then go to ground for it. */
        if (b->state != BALL_FREE && flat_dist(p->pos, b->pos) < p->radius + 2.4f) {
            /* Not every lunge is well judged. */
            vector to = vector_sub(ball_at, p->pos);
            float a = atan2f(to.z, to.x) + (match_rand(m) * 2.0f - 1.0f) * SLIDE_AIM_ERR;
            vector dir = {cosf(a), 0, sinf(a)};
            /* Go in when it looks like winning the ball; when it would take
             * the man first, hold off (mostly). */
            slide_outcome o = match_slide_predict(m, pid, dir);
            /* The carrier can still turn and shield it: only trust a ball
             * that's on our side of them. */
            const player *c = &m->pl[b->carrier];
            vector cb = flat(vector_sub(b->pos, c->pos)), cp = flat(vector_sub(p->pos, c->pos));
            float facing_us = vector_dot(cb, cp) / (flat_len(cb) * flat_len(cp) + 1e-6f);
            if (o == SLIDE_WINS && facing_us < SLIDE_SAFE_COS) o = SLIDE_FOULS;
            float rate = o == SLIDE_WINS ? SLIDE_CHANCE : o == SLIDE_FOULS ? SLIDE_RECKLESS : 0.0f;
            if (match_rand(m) < rate * dt)
                match_slide(m, pid, dir);
        }
        return;
    }
    if (pid == c2 && b->state != BALL_FREE) {
        /* Cover: goal-side of the ball. */
        vector goal = {-team_dir(p->team) * m->p.half_len, 0, 0};
        vector cover = vector_add(b->pos, vector_scale(dir_to(b->pos, goal), 4.5f));
        seek(p, cover, 1.0f);
        return;
    }
    /* Mark: if a rival is loitering near our slot, stand goal-side of them. */
    int who = -1;
    float nd = nearest_rival(m, p->team, spot, &who);
    if (who >= 0 && nd < 7.0f) {
        player *o = match_player(m, 1 - p->team, who);
        vector goal = {-team_dir(p->team) * m->p.half_len, 0, 0};
        vector mark = vector_add(o->pos, vector_scale(dir_to(o->pos, goal), 2.2f));
        spot = vector_scale(vector_add(spot, mark), 0.5f);
    }
    seek(p, spot, 0.85f);
}

/* ------------------------------------------------------------ Restarts */

void ai_take_restart(match *m, int pid) {
    player *p = &m->pl[pid];
    const ball_t *b = &m->ball;
    if (b->state != BALL_HELD || b->carrier != pid) return;
    float d = team_dir(p->team);
    vector into = {cosf(p->facing), 0, sinf(p->facing)};

    switch (m->restart) {
    case RESTART_THROW_IN: {
        /* Short, to a mate it can reach; down the line if nobody's free. */
        int to = ai_pick_receiver(m, pid, into, 1);
        if (to >= 0 && flat_dist(p->pos, m->pl[to].pos) < 18.0f) match_pass_to(m, pid, to);
        else match_kick(m, pid, (vector){d, 0, into.z * 0.6f}, 11.0f, 0.0f);
        return;
    }
    case RESTART_CORNER: {
        /* Cross: to a team-mate in the box near the spot if there is one,
         * else into the danger area, lofted. */
        vector goal = match_attack_goal(m, p->team);
        vector spot = {goal.x - d * m->p.spot_dist, 0, 0};
        int best = -1;
        float best_d = m->p.box_half_w;
        for (int i = 1; i < m->n_per_team; i++) {
            int tid = match_pid(m, p->team, i);
            if (tid == pid || m->pl[tid].absent) continue;
            float dd = flat_dist(m->pl[tid].pos, spot);
            if (dd < best_d) { best_d = dd; best = tid; }
        }
        vector tgt = best >= 0 ? m->pl[best].pos
                               : (vector){spot.x, 0, (match_rand(m) - 0.5f) * m->p.goal_half_w * 2.0f};
        vector to = flat(vector_sub(tgt, p->pos));
        float dist = flat_len(to);
        /* Rolled: v0 = k * dist + a bit; dropped in: flight time ~ dist / v. */
        float v = clampf(9.0f + 0.45f * dist, 10.0f, 22.0f);
        float t = dist / v;
        float loft = clampf(0.5f * 9.81f * t * 0.9f, 3.0f, 9.0f);
        match_kick(m, pid, to, v, loft);
        if (best >= 0) {
            m->pass_to = best;
            m->pass_time = 0.0f;
            m->pass_target = tgt;
        }
        return;
    }
    case RESTART_FREE_KICK: {
        if (m->restart_penalty) {
            /* Low and hard for one side of the goal. */
            float side = match_rand(m) < 0.5f ? -1.0f : 1.0f;
            match_shoot(m, pid, side * (0.45f + 0.4f * match_rand(m)), 0.8f);
            return;
        }
        /* A direct free kick in range: mostly have a go. */
        vector goal = match_attack_goal(m, p->team);
        float dg = flat_dist(p->pos, goal);
        if (m->restart_foul && dg < 26.0f && fabsf(p->pos.z) < 14.0f && match_rand(m) < 0.65f) {
            float side = match_rand(m) < 0.5f ? -1.0f : 1.0f;
            match_shoot(m, pid, side * (0.5f + 0.4f * match_rand(m)), 0.75f + 0.2f * match_rand(m));
            return;
        }
        /* Play it to a team-mate, forwards if possible; else
         * lift it towards the box for someone to run onto. */
        int to = ai_pick_receiver(m, pid, (vector){0, 0, 0}, 1);
        if (to >= 0) match_pass_to(m, pid, to);
        else match_kick(m, pid, dir_to(p->pos, match_attack_goal(m, p->team)), 18.0f, 6.0f);
        return;
    }
    case RESTART_GOAL_KICK:
    default: {
        int to = ai_pick_receiver(m, pid, (vector){0, 0, 0}, 1);
        if (to >= 0 && match_rand(m) < 0.6f) match_pass_to(m, pid, to);
        else match_kick(m, pid, (vector){d, 0, (match_rand(m) - 0.5f) * 0.8f}, 20.0f, 7.0f);
        return;
    }
    }
}
