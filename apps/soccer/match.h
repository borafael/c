#ifndef SOCCER_MATCH_H
#define SOCCER_MATCH_H

#include "vector.h"
#include <stdint.h>

/* Sphere soccer: every player is a sphere wearing its country's flag, the
 * ball is a much smaller sphere. The court is walled (indoor rules: the
 * ball never goes out), so play only stops for goals.
 *
 * Possession: a player that touches a slow enough free ball captures it,
 * and the ball then orbits around them until they pass or shoot. Any other
 * sphere — rival or team-mate — that touches the orbiting ball takes it.
 *
 * The goalkeeper is a bigger, slower sphere that, inside its own penalty
 * area, catches shots of any speed (field players only control slow
 * balls: hard shots bounce off them) and cannot be robbed while holding
 * the ball there. It must release within KEEPER_HOLD_MAX seconds.
 *
 * World axes: x along the pitch (team 0 attacks +x), z across it, y up.
 * The playing surface is y = 0. */

#define TEAM_MAX        11
#define TEAM_MIN        3
#define TEAM_DEFAULT    5

#define PLAYER_RADIUS   0.62f
#define KEEPER_RADIUS   0.95f
#define BALL_RADIUS     0.28f

#define SIM_HZ          120
#define SIM_DT          (1.0f / SIM_HZ)

typedef enum { ROLE_GK, ROLE_DEF, ROLE_MID, ROLE_FWD } player_role;

typedef struct {
    int         team;
    int         index;          /* within the team; 0 is the keeper */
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

    /* Slide tackle: a short committed lunge, then a slow recovery. */
    float       slide;          /* seconds of lunge left */
    float       slide_recover;  /* seconds of sluggishness left */
    float       slide_cooldown; /* seconds until the next slide */
    vector      slide_dir;
} player;

typedef enum {
    BALL_FREE,                  /* simulated by the physics world */
    BALL_HELD,                  /* orbiting its carrier */
    BALL_WINDUP,                /* still held, swinging to the kick angle */
} ball_state;

typedef struct {
    ball_state state;
    vector     pos, vel;
    int        carrier;         /* global player id, or -1 */
    int        last_touch;      /* global player id, or -1 */
    float      orbit_angle;     /* radians around the carrier */
    float      orbit_dir;       /* +1 / -1 */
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
    PHASE_FULLTIME,
} match_phase;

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
    int passes, shots, steals, friendly_steals, saves, captures, slides, tackles;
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
    float        charge;        /* human shot charge, 0..1 */
    float        time;          /* total simulated seconds (for animation) */
    match_stats  stats;
    int          kicks;         /* ball releases so far */
    int          pass_to;       /* pid a pass is on its way to, -1 none */
    float        pass_time;     /* seconds since that pass */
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
float  match_rand(match *m);   /* [0, 1) */

/* Kicks, used by both the AI and the human. Return 1 if the kick was
 * started. Only the carrier can kick. */
int match_pass_to(match *m, int from_pid, int to_pid);
int match_kick(match *m, int pid, vector dir, float speed, float loft);
int match_shoot(match *m, int pid, float aim_z, float power01);
/* Slide tackle along `dir` (xz). Anyone but the carrier, off cooldown.
 * A sliding sphere that touches the ball or the carrier knocks the ball
 * loose (even through the fresh-carrier protection; not off a keeper
 * holding in its own box) and pokes a free ball away. */
int match_slide(match *m, int pid, vector dir);

/* ai.c */
void ai_think(match *m, int pid, float dt);
/* Best team-mate to receive a pass from `pid`, biased towards `prefer`
 * (xz, may be zero). -1 if nobody is worth it. */
int  ai_pick_receiver(match *m, int pid, vector prefer, int require_open);
/* Seconds for player `pid` to reach the free ball's path, and where. */
float ai_intercept(const match *m, int pid, vector *at);

#endif
