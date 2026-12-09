#ifndef PLANETOID_WORLD_H
#define PLANETOID_WORLD_H
/* Planetoid's world: planets, props on them and the player who walks
 * them and jumps between them. Pure simulation: no SDL, no rendering, so
 * it runs headless and in the unit tests (tests/check_world.c).
 *
 * Walking on a sphere: the player has no fixed "up". The physical up is
 * the direction from the owner planet's centre to the feet; the heading
 * (`fwd`) is a unit vector in the tangent plane. Each step, after the feet
 * move, the heading is carried to the new tangent plane by the smallest
 * rotation taking the old up to the new one (parallel transport), so
 * walking straight ahead follows a great circle and the heading never
 * drifts. Nothing here refers to world +Y.
 *
 * Which planet holds you (sticky ownership): the player always belongs to
 * one planet (pl.owner) and only that planet pulls them. Standing on it,
 * that never changes. In the air another planet takes over only when the
 * player is inside its capture shell (CAPTURE_K x its radius) AND its pull
 * beats the owner's by HANDOFF_MARGIN; the margin is hysteresis, so the
 * handoff can't flicker at the boundary. Touching any planet also makes it
 * the owner. Outside every shell you keep the planet you had.
 *
 * The view frame (pl.up_frame) follows the physical up. Normally it IS
 * the physical up (walking, hopping). After a handoff the new up can point
 * almost the opposite way; then the frame turns toward it over a fraction
 * of a second, about the eye, keeping the look direction fixed in the
 * world: a planet that was above you ends up below you, still in view.
 *
 * Getting off a planet: SPACE hops straight up; holding the launch button
 * charges a launch along the view (lofted), released to fly; SPACE or the
 * cancel key while charging drops it (then the launch button has to be
 * let go before it charges again). A launch is
 * capped below the planet's escape speed, so it always comes back down
 * unless another planet catches you. One air burst per flight nudges you
 * along the view.
 *
 * Everyone plays by these rules: the world holds agents, and agent 0 is
 * you (w->pl is the same agent as w->ag[0]). Enemies are agents driven by
 * bot.c through the same input struct. HP and deaths live here too; what
 * hurts (balls) is in gun.c, the rules around dying in game.c. */

#include "vector.h"
#include <stdint.h>

/* Player */
#define EYE_H         1.6f    /* eye above the feet */
#define PLAYER_R      0.45f   /* body radius, for props */
#define WALK_SPEED    5.0f
#define SPRINT_SPEED  8.0f
#define GROUND_ACCEL  40.0f   /* m/s^2 toward the wanted walking velocity */
#define AIR_ACCEL     4.0f    /* a little steering in the air */
#define JUMP_SPEED    7.0f    /* hop: m/s straight up off the surface */
#define PITCH_LIMIT   1.40f
#define MAX_SUBSTEP   (1.0f / 240.0f)

/* Launch: hold to charge, release to fly along the view. */
#define LAUNCH_MIN     9.0f   /* m/s for a quick tap of the launch button ... */
#define LAUNCH_MAX     14.0f  /* ... and at full charge */
#define LAUNCH_CHARGE  1.0f   /* seconds from nothing to full */
#define LAUNCH_LOFT    0.45f  /* added to the view's up part: an arc */
#define LAUNCH_MIN_UP  0.30f  /* a launch always leaves at least this steeply */
#define ESCAPE_CAP     0.80f  /* launch speed <= this x the planet's escape speed: near
                               * escape a launch hangs in the sky for a minute */
#define CHARGE_MOVE    0.25f  /* walking speed while charging */
#define BURST_SPEED    5.0f   /* the one mid-air nudge, along the view */
#define LOST_TIME      20.0f  /* seconds adrift before you're brought home */

/* Planets holding you */
#define CAPTURE_K      2.2f   /* capture shell radius / planet radius */
#define HANDOFF_MARGIN 1.25f  /* a new planet must pull this much harder */
#define ALIGN_SNAP     0.002f /* rad: a leftover this small just snaps */
#define ALIGN_MIN_RATE 1.5f   /* the frame turns at (min + k x angle) rad/s: */
#define ALIGN_K        8.0f   /*   180 degrees in about a third of a second */

/* World */
#define MAX_PLANETS   8
#define MAX_PROPS     256
#define MAX_AGENTS    6
#define AGENT_HP      100.0f

typedef enum { LOOK_ROCK, LOOK_GAS, LOOK_ICE, LOOK_MOSS } planet_look;

typedef struct {
    vector c;           /* centre */
    float  r;           /* radius */
    float  g;           /* gravity at the surface (m/s^2), falls off as 1/d^2 */
    planet_look look;
    int    ring;        /* has rings (not drawn while the scene is spheres only) */
    float  capture;     /* capture shell radius; 0 = scenery (unreachable) */
    const char *name;
} planet;

typedef enum { PROP_BOULDER, PROP_CRYSTAL, PROP_BEACON } prop_kind;

/* Something standing on a planet. Boulders and the beacon block the
 * player (as a sphere at `p` of radius `r`); crystals are decoration. */
typedef struct {
    prop_kind kind;
    int    planet;
    vector p;           /* boulder: centre; crystal / beacon: base on the surface */
    vector n;           /* unit, the planet's up at the base */
    float  r;           /* blocking / visual radius */
    float  h;           /* crystal / beacon height */
} prop;

typedef struct {
    int    alive;       /* in play (a dead agent is skipped until respawned) */
    float  hp;
    float  hurt_t;      /* seconds since last hurt (for the flash) */
    vector p;           /* feet */
    vector v;
    vector fwd;         /* heading: unit, perpendicular to up_frame */
    vector up_frame;    /* the view's up: the physical up, or turning toward it */
    float  pitch;
    int    owner;       /* the planet that holds you */
    int    grounded;
    float  air_t;       /* seconds since leaving the ground */
    int    charging;    /* holding the launch button on the ground */
    float  charge;      /* seconds held */
    int    burst;       /* the mid-air burst is still available */
    int    prev_launch; /* launch button state last update */
    int    launch_block;/* cancelled: ignore the button until it's released */
    float  captured_t;  /* seconds since the last handoff (for the HUD) */
    int    jumps, launches, landings, handoffs, bursts, lost, cancels;
    int    kills, deaths;
} agent;

typedef agent player;   /* agent 0 */

typedef struct {
    float move_f, move_s;   /* -1..1 */
    float look_dx, look_dy; /* radians this frame: right / up positive */
    int   jump;             /* pressed this frame: hop, or the air burst */
    int   launch;           /* held: charge a launch; released: go */
    int   cancel;           /* pressed this frame: drop the charge (SPACE does too) */
    int   sprint;
} input;

typedef struct {
    planet  planets[MAX_PLANETS];
    int     n_planets;
    prop    props[MAX_PROPS];
    int     n_props;
    union {
        agent pl;               /* you: the same agent as ag[0] */
        agent ag[MAX_AGENTS];
    };
    int     n_agents;
    float   t;
} world;

/* The world: a small home planet with a beacon on its far side, an icy
 * moon and a rusty planet within launch range, and a ringed gas giant
 * and a far rock in the sky. Deterministic per seed. */
void world_init(world *w, uint32_t seed);

/* A world with just one bare planet and the player standing on it (feet
 * at c + up * r, heading fwd): for tests. Add more with world_add_planet. */
void world_init_bare(world *w, vector c, float r, float g, vector up, vector fwd);
int  world_add_planet(world *w, vector c, float r, float g);

/* Another agent, standing on planet `planet_i` at up, facing fwd, full HP.
 * Returns its index, or -1 if there's no room. */
int  world_add_agent(world *w, int planet_i, vector up, vector fwd);
/* Put agent i back in play there (respawn): full HP, counters kept. */
void world_place_agent(world *w, int i, int planet_i, vector up, vector fwd);

/* Every live agent takes its input from ins[i]. */
void world_update_agents(world *w, const input *ins, float dt);
/* You take `in`; everyone else stands still. */
void world_update(world *w, const input *in, float dt);

/* Agent i: unit physical up at the feet (away from the owner's centre);
 * the view (eye, look, the camera's up hint); feet above the surface; the
 * middle of the body (where balls hit). */
vector agent_up(const world *w, int i);
vector agent_eye(const world *w, int i);
vector agent_look(const world *w, int i);
vector agent_view_up(const world *w, int i);
float  agent_altitude(const world *w, int i);
vector agent_body(const world *w, int i);
vector agent_head(const world *w, int i);
/* An agent is two spheres, drawn and hit alike: a body resting on the
 * ground and a head on top of it (the eye, EYE_H, is near its crown). */
#define BODY_R 0.5f     /* body: centre BODY_R up, touching the ground */
#define HEAD_R 0.32f    /* head: sitting on the body */
#define HEAD_H (2.0f * BODY_R + HEAD_R - 0.04f)

/* The same for you (agent 0). */
vector player_up(const world *w);
vector player_eye(const world *w);
vector player_look(const world *w);
vector player_view_up(const world *w);
float  player_altitude(const world *w);

/* Gravity of a planet at point x (vector toward its centre). */
vector planet_gravity(const planet *pl, vector x);

/* What a launch with `charge` seconds held would do from here, now:
 * its speed (capped by the owner's escape speed) and velocity. */
float  agent_launch_speed(const world *w, int i, float charge);
vector agent_launch_velocity(const world *w, int i, float charge);
float  launch_speed(const world *w, float charge);       /* yours */
vector launch_velocity(const world *w, float charge);

/* Fly agent i's launch ahead (no steering, no burst; nobody else moves)
 * and record its feet every dt into pts (at most max). Returns the count;
 * *landed = the planet it comes down on, or -1 if still flying when the
 * points ran out. */
int world_predict_agent(const world *w, int i, float charge, float dt, vector *pts, int max,
                        int *landed);
int world_predict(const world *w, float charge, float dt, vector *pts, int max, int *landed);

/* Search for a launch from where agent i stands that lands on planet
 * `target`: how far to turn (yaw, radians, right positive), which pitch,
 * how much charge. Returns 1 if one was found. `coarse` searches a much
 * smaller grid (fast enough for a bot to plan during play). */
int world_plan_launch_agent(const world *w, int i, int target, int coarse,
                            float *yaw, float *pitch, float *charge);
int world_plan_launch(const world *w, int target, float *yaw, float *pitch, float *charge);

/* Rotate v about the unit axis k by angle a (Rodrigues). */
vector vec_rotate(vector v, vector k, float a);
/* Rotate v by the smallest rotation taking unit `from` onto unit `to`. */
vector vec_transport(vector v, vector from, vector to);

#endif
