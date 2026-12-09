#ifndef SOCCER_MATCH_H
#define SOCCER_MATCH_H

#include "vector.h"
#include <stdint.h>

/* Sphere soccer: every player is a sphere wearing its country's flag, the
 * ball is a much smaller sphere. Boards just behind the lines stop the
 * ball, but a ball wholly over a line is out of play:
 *   - over a touchline: throw-in to the side that didn't touch it last;
 *   - over a goal line (not a goal): corner kick if the defenders touched
 *     it last, goal kick (by the keeper) if the attackers did.
 * After a short dead-ball pause the taker is placed at the spot holding
 * the ball, frozen there until it plays it; rivals are kept back (2 m at
 * a throw-in, the centre-circle radius at a corner, out of the penalty
 * area at a goal kick). A throw is lofted and slow, and can't score
 * straight in. Touches include deflections off a player (keeper parries
 * give corners). In practice every restart is yours.
 *
 * Offside: at each kick (not from a throw-in, corner or goal kick) the
 * kicker's team-mates in an offside position are noted: in the rival
 * half, ahead of the ball and of the second-last opponent. If one of
 * them is the next to touch the ball before any opponent does, it's
 * offside: an indirect free kick to the defenders from where it
 * happened, rivals kept back like at a corner. No offside in practice.
 *
 * Possession: a player that touches a free ball meeting them slowly
 * enough (relative speed up to CONTROL_SPEED: the same for everyone,
 * whoever played it; faster ones bounce off) captures it and dribbles it: the ball sits at their feet in the direction they face
 * and swings round with them when they turn (a sharp turn leaves it
 * exposed for a moment). Any other sphere — rival or team-mate — that
 * touches the carried ball takes it.
 *
 * The goalkeeper is the same size as everyone (a little slower) but,
 * inside its own penalty area, has hands: longer reach, catches shots up
 * to KEEPER_CATCH (harder ones are parried) and cannot be robbed while
 * holding the ball there. It must release within KEEPER_HOLD_MAX seconds.
 * To cover the goal it dives: a shot about to pass out of reach makes it
 * leap on a ballistic arc at the ball's path (keeper_reflex), then lie on
 * the grass for a moment.
 *
 * World axes: x along the pitch (team 0 attacks +x), z across it, y up.
 * The playing surface is y = 0. */

#define TEAM_MAX        11
#define TEAM_MIN        3
#define TEAM_DEFAULT    5

#define PLAYER_RADIUS   0.62f
#define BALL_RADIUS     0.28f

#define SLIDE_TIME      0.38f   /* s of slide-tackle lunge */
#define FOUL_TIME       2.0f    /* s dead-ball pause after a foul */
#define FOUL_RESTART_AI 1.9f    /* s before an AI takes a foul's free kick (the
                                   fouled player is back together by then) */

#define SIM_HZ          120
#define SIM_DT          (1.0f / SIM_HZ)

typedef enum { ROLE_GK, ROLE_DEF, ROLE_MID, ROLE_FWD } player_role;

/* What a player's body is doing. Exactly one at a time; match.c changes
 * it only through set_state, and movement (move_players) and the figures
 * (anim.c) both switch on it. */
typedef enum {
    PS_RUN,          /* on its feet: steers, sprints, controls the ball */
    PS_SLIDE,        /* slide tackle: committed lunge along slide_dir (timed) */
    PS_AIRBORNE,     /* keeper dive: a ballistic arc (vel.y) until it lands */
    PS_LYING,        /* on the grass after a dive (timed) */
    PS_DOWN,         /* fouled: on the grass (timed) */
    PS_KICK,         /* winding up a kick in open play: steering locked,
                        slowing; the ball leaves when the backswing (timed)
                        is done and it has swung round to the kick angle */
} player_state;

/* Backswing before a kick of `power` (0 a tap .. 1 a full-power shot):
 * the harder the kick, the longer it shows (and can be blocked). */
static inline float match_backswing(float power) { return 0.04f + 0.16f * power; }

/* One-off moves the sphere figures animate (anim.c). A dive is to the
 * keeper's left or right (right = the +z side when facing +x). */
typedef enum { ACT_NONE, ACT_KICK, ACT_THROW, ACT_SLIDE, ACT_DIVE_L, ACT_DIVE_R, ACT_FOULED } player_action;

typedef struct {
    int         team;
    int         index;          /* within the team; 0 is the keeper */
    int         squad;          /* index into the country's squad (roster.c) */
    int         number;         /* shirt number */
    player_role role;
    float       radius;
    vector      pos;            /* centre; pos.y == radius (on the ground) */
    vector      vel;
    float       facing;         /* yaw, radians; 0 = +x (aiming, not drawing) */
    vector      rot[3];         /* body x / y / z axes in world: it rolls */
    vector      home;           /* formation slot, team frame: x in [-1,1] own goal -> rival goal, z in [-1,1] */
    float       no_capture;     /* seconds until this player may take the ball */
    int         absent;         /* not on the pitch (practice): ignored by everything */
    int         body;           /* physics body id (kinematic) */

    /* Intent, written by AI or by the human each tick, read by the
     * movement integrator. */
    vector      want_dir;       /* desired move direction (xz, unit or zero) */
    float       want_speed;     /* 0..1 of max speed */
    int         sprint;

    player_state state;
    float       state_left;     /* seconds left in a timed state */
    float       kick_power;     /* PS_KICK: 0..1, from the kick's speed */

    /* Slide tackle (PS_SLIDE), then a slow recovery on its feet. */
    float       sluggish;       /* seconds of post-slide sluggishness left */
    float       slide_cooldown; /* seconds until the next slide */
    vector      slide_dir;
    int         slide_won;      /* this slide has touched the ball */

    /* Fouled (PS_DOWN, slid into before the ball). */
    vector      hit_dir;        /* which way it was knocked (xz, unit) */
    vector      hit_at;         /* where it was standing then */
    float       hit_facing;     /*   and which way it faced */


    /* Animation inputs for the sphere figures (anim.c), kept in the match
     * so replays (copies of it) animate exactly like the live game. */
    float       stride;         /* run cycles so far (fractional) */
    float       gait;           /* running speed, smoothed (m/s) */
    player_action action;       /* the last one-off move started */
    float       action_t;       /* seconds since it started */
} player;

typedef enum {
    BALL_FREE,                  /* simulated by the physics world */
    BALL_HELD,                  /* dribbled by its carrier */
    BALL_WINDUP,                /* still held, swinging to the kick angle */
} ball_state;

typedef struct {
    ball_state state;
    vector     pos, vel;
    int        carrier;         /* global player id, or -1 */
    int        last_touch;      /* global player id, or -1 */
    float      orbit_angle;     /* radians around the carrier (its feet) */
    float      touch;           /* dribble stride phase, radians */
    float      held_time;       /* seconds with the current carrier */
    int        parried;         /* match.kicks of the last shot a keeper parried */
    float      protect;         /* seconds the carrier cannot be robbed */
    /* Pending kick (BALL_WINDUP). */
    vector     kick_vel;
    float      kick_angle;
    /* Orientation for the texture: body x / y / z axes in world space. */
    vector     rot[3];
    vector     spin;            /* angular velocity, rad/s (world axis * rate) */
    int        body;            /* physics body id (dynamic) */
} ball_t;

typedef enum {
    PHASE_KICKOFF,              /* frozen in formation, countdown */
    PHASE_PLAY,
    PHASE_GOAL,                 /* celebration, then kickoff */
    PHASE_OUT,                  /* ball out of play: short pause */
    PHASE_RESTART,              /* taker on the spot, waiting to play it */
    PHASE_FULLTIME,
} match_phase;

typedef enum {
    RESTART_NONE,
    RESTART_THROW_IN,
    RESTART_CORNER,
    RESTART_GOAL_KICK,
    RESTART_FREE_KICK,          /* indirect, after an offside */
} restart_kind;

typedef struct {
    /* Pitch geometry (all metres). */
    float half_len, half_wid;   /* touchline / goal line half-extents */
    float margin;               /* run-off between lines and the boards */
    float goal_half_w, goal_h, goal_depth;
    float box_depth, box_half_w;        /* penalty area */
    float six_depth, six_half_w;        /* goal area */
    float circle_r;
    float spot_dist;
} pitch;

typedef struct {
    int    country;             /* index into flags.c */
    int    score;
    int    human;               /* 1: one player follows the keyboard */
    int    active;              /* human-controlled player (team-local index) */
    int    seen_kick;           /* auto-switch bookkeeping (match.kicks / */
    int    seen_capture;        /*   stats.captures already reacted to)    */
} team_t;

/* Counters for headless runs and tuning. */
typedef struct {
    int passes, shots, steals, friendly_steals, saves, captures, slides, tackles, dives;
    int throw_ins, corners, goal_kicks, offsides, fouls, penalties;
} match_stats;

typedef struct match match;

typedef struct {
    int   team_size;            /* TEAM_MIN..TEAM_MAX, incl. keeper */
    int   home, away;           /* country indices */
    int   human_team;           /* 0, 1, or -1 for AI vs AI */
    float minutes;              /* match length (real time); <= 0 = endless */
    int   practice;             /* no opponents; team_size may be 1..TEAM_MAX */
    uint32_t seed;
} match_config;

/* Human input for one tick, in world xz (the app maps keys through the
 * camera). */
typedef struct {
    vector move;                /* xz, length <= 1 */
    int    sprint;
    int    pass;                /* edge: pressed this tick */
    int    shoot_held;          /* level: shoot key down (charging) */
    int    shoot_released;      /* edge: released, fire */
    int    switch_player;       /* edge */
    int    slide;               /* edge: slide tackle */
} match_input;

struct match {
    match_config cfg;
    pitch        p;
    team_t       team[2];
    player       pl[2 * TEAM_MAX];
    int          n_per_team;
    ball_t       ball;
    match_phase  phase;
    float        phase_time;    /* seconds in the current phase */
    float        clock;         /* seconds of play elapsed */
    int          kickoff_team;  /* who kicks off next */
    int          last_scorer_team;
    int          last_scorer;   /* pid who touched it last, -1 */
    float        charge;        /* human shot charge, 0..1 */
    float        time;          /* total simulated seconds (for animation) */
    match_stats  stats;
    int          kicks;         /* ball releases so far */
    int          pass_to;       /* pid a pass is on its way to, -1 none */
    float        pass_time;     /* seconds since that pass */
    vector       pass_target;   /* where it was aimed (to arrive at PASS_ARRIVE) */
    float        kick_age;      /* seconds since the ball was last kicked */
    /* Dead ball (PHASE_OUT / PHASE_RESTART). */
    restart_kind restart;       /* the one pending (or last taken) */
    int          restart_team;
    int          restart_taker; /* pid, -1 until placed */
    vector       restart_spot;
    int          restart_kicks; /* match.kicks when it was taken */
    int          restart_offside; /* the pending free kick is for offside */
    int          restart_foul;    /* ... for a foul (direct) */
    int          restart_penalty; /* ... a foul in the box: from the spot */
    /* Offside: team-mates of the last kicker who were offside when it was
     * played (bit per pid); cleared once an opponent touches the ball. */
    uint32_t     offside_mask;
    int          offside_team;  /* whose kick it was, -1 none */
    int          offside_kicker;
    uint64_t     rng;
    struct physics_world *world;
    /* AI scratch: per-team think timers. */
    float        think[2 * TEAM_MAX];
};

match *match_create(const match_config *cfg);
void   match_destroy(match *m);
/* Back to 0-0, kickoff for the home side. */
void   match_restart(match *m);
/* Advance one fixed SIM_DT tick. `in` may be NULL (no human input). */
void   match_tick(match *m, const match_input *in);

/* Helpers shared with the AI and the renderer. */
static inline player *match_player(match *m, int team, int i) {
    return &m->pl[team * m->n_per_team + i];
}
static inline int match_pid(const match *m, int team, int i) {
    return team * m->n_per_team + i;
}
static inline int match_present(const match *m, int pid) { return !m->pl[pid].absent; }
static inline float team_dir(int team) { return team == 0 ? 1.0f : -1.0f; }
/* Centre of the goal `team` attacks, on the goal line. */
vector match_attack_goal(const match *m, int team);
int    match_in_own_box(const match *m, int team, vector p);
/* The offside line for `team` attacking, as a distance up the pitch in
 * its own frame (x * team_dir): the second-last opponent or halfway,
 * whichever is further forward. */
float  match_offside_line(const match *m, int team);
/* Would `pid` be offside if a team-mate played the ball now? */
int    match_offside_position(const match *m, int pid);
float  match_rand(match *m);   /* [0, 1) */

/* Kicks, used by both the AI and the human. Return 1 if the kick was
 * started. Only the carrier can kick. */
int match_pass_to(match *m, int from_pid, int to_pid);
/* A pass for `to_pid` played to a point (into space ahead of a runner);
 * `chip` lifts it over whoever is in the way. */
int match_pass_at(match *m, int from_pid, int to_pid, vector target, int chip);
int match_kick(match *m, int pid, vector dir, float speed, float loft);
int match_shoot(match *m, int pid, float aim_z, float power01);
/* Slide tackle along `dir` (xz). Anyone but the carrier, off cooldown.
 * The slide reaches the ball with the sphere or the leg out in front
 * (SLIDE_LEG); touching it first knocks it loose (even through the
 * fresh-carrier protection; not off a keeper holding in its own box)
 * and pokes a free ball away. Hitting the carrier's sphere before the
 * ball is a foul: the victim goes down, the other side gets a direct
 * free kick there (a penalty in the slider's own box). */
int match_slide(match *m, int pid, vector dir);
/* What a slide along `dir` started now would meet first if everyone kept
 * going as they are: SLIDE_WINS the ball, SLIDE_FOULS the carrier, or
 * SLIDE_MISSES both. */
typedef enum { SLIDE_MISSES, SLIDE_WINS, SLIDE_FOULS } slide_outcome;
slide_outcome match_slide_predict(const match *m, int pid, vector dir);

/* ai.c */
void ai_think(match *m, int pid, float dt);
/* Best team-mate to receive a pass from `pid`, biased towards `prefer`
 * (xz, may be zero). -1 if nobody is worth it. */
int  ai_pick_receiver(match *m, int pid, vector prefer, int require_open);
/* Seconds for player `pid` to reach the free ball's path, and where. */
float ai_intercept(const match *m, int pid, vector *at);
/* Where an outfield player should run to win the ball: the interception
 * point of a free ball, or a beat ahead of a carrier (going round their
 * body when coming from behind). `ball_at` gets where the ball will be. */
vector ai_chase(const match *m, int pid, vector *ball_at);
/* Where the receiver of the pass on its way (match.pass_to) should be. */
vector ai_receive(const match *m, int pid);
/* Pass from `pid` to `to`: into the space ahead of them (a through ball)
 * when they're ahead, onside and have room, else to their feet. */
int  ai_pass(match *m, int pid, int to);
/* The restart taker (match.restart_taker, holding the ball) plays it. */
void ai_take_restart(match *m, int pid);

#endif
