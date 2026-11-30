#ifndef PLANETOID_WORLD_H
#define PLANETOID_WORLD_H
/* Planetoid's world: planets, props on them and the player who walks
 * them. Pure simulation: no SDL, no rendering, so it runs headless and in
 * the unit tests (tests/check_world.c).
 *
 * Walking on a sphere: the player has no fixed "up". Up is always the
 * direction from the planet's centre to the feet, and the heading (`fwd`)
 * is a unit vector in the tangent plane under them. Each step, after the
 * feet move, the heading is carried over to the new tangent plane by the
 * smallest rotation that takes the old up to the new one (parallel
 * transport), so walking straight ahead follows a great circle and the
 * heading never drifts. Mouse look turns the heading about up (yaw) and
 * tilts the view toward up (pitch). Nothing here ever refers to world +Y.
 *
 * Milestone 1: one planet holds you (pl.owner, always the home planet);
 * the others hang in the sky as scenery until transfers exist. */

#include "vector.h"
#include <stdint.h>

/* Player */
#define EYE_H         1.6f    /* eye above the feet */
#define PLAYER_R      0.45f   /* body radius, for props */
#define WALK_SPEED    5.0f
#define SPRINT_SPEED  8.0f
#define GROUND_ACCEL  40.0f   /* m/s^2 toward the wanted walking velocity */
#define AIR_ACCEL     4.0f    /* a little steering in the air */
#define JUMP_SPEED    7.0f    /* m/s straight up off the surface */
#define PITCH_LIMIT   1.40f
#define MAX_SUBSTEP   (1.0f / 240.0f)

/* World */
#define MAX_PLANETS   8
#define MAX_PROPS     96

typedef enum { LOOK_ROCK, LOOK_GAS, LOOK_ICE, LOOK_MOSS } planet_look;

typedef struct {
    vector c;           /* centre */
    float  r;           /* radius */
    float  g;           /* gravity at the surface (m/s^2), falls off as 1/d^2 */
    planet_look look;
    int    ring;        /* draw a ring around it (scenery) */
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
    vector p;           /* feet */
    vector v;
    vector fwd;         /* heading: unit, tangent to the surface under p */
    float  pitch;
    int    owner;       /* the planet that holds you */
    int    grounded;
    float  air_t;       /* seconds since leaving the ground */
    int    jumps, landings;
} player;

typedef struct {
    float move_f, move_s;   /* -1..1 */
    float look_dx, look_dy; /* radians this frame: right / up positive */
    int   jump;             /* pressed this frame */
    int   sprint;
} input;

typedef struct {
    planet  planets[MAX_PLANETS];
    int     n_planets;
    prop    props[MAX_PROPS];
    int     n_props;
    player  pl;
    float   t;
} world;

/* The milestone-1 world: a small home planet with boulders, crystals and
 * a beacon, and a few big planets in the sky. Deterministic per seed. */
void world_init(world *w, uint32_t seed);

/* A world with just one bare planet and the player standing on it (feet
 * at c + up * r, heading fwd): for tests. */
void world_init_bare(world *w, vector c, float r, float g, vector up, vector fwd);

void world_update(world *w, const input *in, float dt);

/* Unit "up" at the player's feet: away from the owner's centre. */
vector player_up(const world *w);
/* Eye position and view: forward (heading tilted by pitch) and the
 * camera's up hint. */
vector player_eye(const world *w);
vector player_look(const world *w);
/* Height of the feet above the owner's surface. */
float  player_altitude(const world *w);

/* Gravity of planet i at point x (vector toward its centre). */
vector planet_gravity(const planet *pl, vector x);

/* Rotate v about the unit axis k by angle a (Rodrigues). */
vector vec_rotate(vector v, vector k, float a);
/* Rotate v by the smallest rotation taking unit `from` onto unit `to`. */
vector vec_transport(vector v, vector from, vector to);

#endif
