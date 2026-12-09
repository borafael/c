#ifndef SOCCER_REPLAY_H
#define SOCCER_REPLAY_H

#include "match.h"

/* Replays: every simulated tick the whole match struct (positions,
 * rotations, ball, score, phase; ~10 KB) is copied into a ring buffer,
 * and playback hands the renderer those copies instead of the live match.
 * Nothing in render.c touches the physics world, so a copy draws exactly
 * like the original did.
 *
 * Frames are numbered from the first one recorded (absolute, ever
 * increasing); the ring keeps the last `cap`. A "cut" is the latest frame
 * where players were teleported (kickoff, a restart being set): playback
 * never starts before it, so a replay doesn't jump across a reset. */

typedef struct {
    match *frames;
    int    cap;
    long   total;          /* frames recorded so far */
    long   cut;            /* earliest frame a replay may start at */
    match_phase last_phase;
    /* The last stretch of open play, kept when the ball goes dead (out,
     * foul, offside) so it can still be shown after the restart has been
     * set up: frames [play_first, play_end], -1 when there's none. */
    long   play_first, play_end;
    long   play_start;     /* first frame of the current open play */
    int    play_seen;      /* already replayed */

    /* Playback. */
    int    active;
    int    goal_side;      /* goal replay: +1 / -1 = the goal at +x / -x; 0 none */
    long   first, last;    /* frames played, inclusive */
    long   slow_from;      /* frames from here on play at `slow` speed */
    float  fast, slow;     /* playback speed (1 = real time) */
    double at;             /* current frame, fractional */
} replay;

int  replay_init(replay *r, float seconds);
void replay_free(replay *r);
/* Forget everything (a new match). */
void replay_clear(replay *r);
/* Copy the match after a tick. */
void replay_record(replay *r, const match *m);

/* Goal replay: the run-up to the goal scored at frame `goal` (the first
 * PHASE_GOAL frame) plus a moment after, slowing down near the goal. */
int  replay_start_goal(replay *r, long goal, int goal_side);
/* Instant replay of the last `seconds`. */
int  replay_start_last(replay *r, float seconds);
/* The play that just ended (the ball went dead): is there one not yet
 * shown, and show it (its last moments in slow motion). */
int  replay_play_available(const replay *r);
int  replay_start_play(replay *r);
/* Advance playback by dt real seconds; 0 once it has finished. */
int  replay_step(replay *r, float dt);
void replay_stop(replay *r);
/* The frame being shown (only while active). */
const match *replay_frame(const replay *r);
/* 0..1 through the replay. */
float replay_progress(const replay *r);

#endif
