#include "replay.h"
#include <stdlib.h>
#include <string.h>

#define GOAL_BEFORE  4.0f    /* seconds of run-up shown before a goal */
#define GOAL_AFTER   0.8f    /* ... and after it */
#define GOAL_SLOW    1.5f    /* the last seconds before it in slow motion */
#define SLOW_SPEED   0.4f
#define LAST_SPEED   0.6f    /* instant replays */
#define PLAY_BEFORE  7.0f    /* a dead-ball replay: seconds before play stopped */
#define PLAY_AFTER   0.6f    /*   ... and after */
#define PLAY_SLOW    1.5f    /*   the last seconds of play in slow motion */
#define PLAY_MIN     2.0f    /*   at least this much play to offer one */

int replay_init(replay *r, float seconds) {
    memset(r, 0, sizeof *r);
    r->cap = (int)(seconds * SIM_HZ);
    if (r->cap < 2) r->cap = 2;
    r->frames = malloc((size_t)r->cap * sizeof *r->frames);
    r->play_end = -1;
    return r->frames != NULL;
}

void replay_free(replay *r) {
    free(r->frames);
    r->frames = NULL;
}

void replay_clear(replay *r) {
    r->total = 0;
    r->cut = 0;
    r->active = 0;
    r->last_phase = PHASE_KICKOFF;
    r->play_end = -1;
}

static long earliest(const replay *r);

void replay_record(replay *r, const match *m) {
    if (!r->frames) return;
    if (m->phase != r->last_phase && (m->phase == PHASE_KICKOFF || m->phase == PHASE_RESTART))
        r->cut = r->total;
    if (m->phase == PHASE_KICKOFF) r->play_end = -1;
    if (m->phase == PHASE_PLAY && r->last_phase != PHASE_PLAY) r->play_start = r->total;
    if (m->phase == PHASE_OUT && r->last_phase == PHASE_PLAY) {
        /* From the kick that started this play (not the set-up before it). */
        long lo = earliest(r);
        r->play_first = r->play_start > lo ? r->play_start : lo;
        r->play_end = r->total;
        r->play_seen = 0;
    }
    r->last_phase = m->phase;
    memcpy(&r->frames[r->total % r->cap], m, sizeof *m);
    r->total++;
}

/* Oldest frame still held that a replay may start at. */
static long earliest(const replay *r) {
    long oldest = r->total > r->cap ? r->total - r->cap : 0;
    return r->cut > oldest ? r->cut : oldest;
}

static int start_from(replay *r, long lo, long first, long last) {
    long oldest = r->total > r->cap ? r->total - r->cap : 0;
    if (lo < oldest) lo = oldest;
    if (first < lo) first = lo;
    if (last > r->total - 1) last = r->total - 1;
    if (!r->frames || last - first < SIM_HZ / 2) return 0;   /* not worth it */
    r->first = first;
    r->last = last;
    r->at = (double)first;
    r->active = 1;
    return 1;
}

static int start(replay *r, long first, long last) {
    return start_from(r, earliest(r), first, last);
}

int replay_play_available(const replay *r) {
    long oldest = r->total > r->cap ? r->total - r->cap : 0;
    long lo = r->play_first > oldest ? r->play_first : oldest;
    return r->frames && r->play_end >= 0 && !r->play_seen && r->play_end - lo >= (long)(PLAY_MIN * SIM_HZ);
}

int replay_start_play(replay *r) {
    if (!replay_play_available(r)) return 0;
    long last = r->play_end + (long)(PLAY_AFTER * SIM_HZ);
    /* Never into the restart's teleport. */
    if (r->cut > r->play_end && last >= r->cut) last = r->cut - 1;
    r->goal_side = 0;
    r->fast = 1.0f;
    r->slow = SLOW_SPEED;
    r->slow_from = r->play_end - (long)(PLAY_SLOW * SIM_HZ);
    if (!start_from(r, r->play_first, r->play_end - (long)(PLAY_BEFORE * SIM_HZ), last)) return 0;
    r->play_seen = 1;
    return 1;
}

int replay_start_goal(replay *r, long goal, int goal_side) {
    r->goal_side = goal_side;
    r->fast = 1.0f;
    r->slow = SLOW_SPEED;
    r->slow_from = goal - (long)(GOAL_SLOW * SIM_HZ);
    return start(r, goal - (long)(GOAL_BEFORE * SIM_HZ), goal + (long)(GOAL_AFTER * SIM_HZ));
}

int replay_start_last(replay *r, float seconds) {
    r->goal_side = 0;
    r->fast = r->slow = LAST_SPEED;
    r->slow_from = r->total;
    return start(r, r->total - (long)(seconds * SIM_HZ), r->total - 1);
}

int replay_step(replay *r, float dt) {
    if (!r->active) return 0;
    float speed = r->at >= (double)r->slow_from ? r->slow : r->fast;
    r->at += (double)(dt * speed * SIM_HZ);
    if (r->at > (double)r->last) {
        r->active = 0;
        return 0;
    }
    return 1;
}

void replay_stop(replay *r) { r->active = 0; }

const match *replay_frame(const replay *r) {
    long f = (long)r->at;
    if (f < r->first) f = r->first;
    if (f > r->last) f = r->last;
    return &r->frames[f % r->cap];
}

float replay_progress(const replay *r) {
    if (r->last <= r->first) return 1.0f;
    return (float)((r->at - (double)r->first) / (double)(r->last - r->first));
}
