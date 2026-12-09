#ifndef PLANETOID_GUN_H
#define PLANETOID_GUN_H
/* The sphere gun and its balls, the same for every agent. Balls are
 * bodies in a libs/physics world with the planets as gravity sources
 * (summed: a shot feels every planet, so it curves, can orbit and come
 * back around), landing, rolling and sleeping on their surfaces. Boulders
 * and beacons are kinematic spheres the balls bounce off, and so is every
 * live agent's body (moved to it each frame).
 *
 * One pool of balls, MAG_SIZE per agent, shared by all: each agent starts
 * with MAG_SIZE in hand. A ball that meets a body faster than
 * HIT_MIN_SPEED (relative) hurts it, whoever fired it, the shooter too
 * once it's older than SELF_SAFE_AGE, and shoves it. A slower ball within
 * PICKUP_R of a body is that agent's to pick up. A ball that escapes too
 * far is dropped back onto the home planet, and one that stays up too
 * long (looping round the planets) onto the planet beneath it, so the
 * supply never leaks into the sky.
 *
 * Kept out of world.c on purpose: world_predict copies the world to fly
 * a launch ahead, and that must not drag a physics world along. */

#include "physics.h"
#include "world.h"

#define MAG_SIZE       100      /* balls each agent starts with */
#define MAX_BALLS      (MAG_SIZE * MAX_AGENTS)
#define BALL_R         0.13f
#define SHOT_SPEED     14.0f    /* slow on purpose: under home's escape speed
                                 * (17.5 m/s from the eye), so shots curve,
                                 * a level one circles back in ~13 s */
#define FIRE_COOLDOWN  0.12f    /* ~8 shots a second while held */
#define SPREAD         0.012f   /* radians of random cone per shot */
#define CONVERGE       12.0f    /* shots leave the muzzle (below and right of
                                 * the eye) aimed to cross the crosshair line
                                 * this far out. They don't carry the
                                 * shooter's velocity: a shot goes where you
                                 * point, jumping or not */
#define PICKUP_R       1.4f     /* from the middle of the body (0.5 m up):
                                 * a ball at your feet within ~1.3 m */
#define PICKUP_SPEED   5.0f     /* slower than this (relative): a pickup */
#define HIT_MIN_SPEED  5.0f     /* faster than this into a body: a hit */
#define HIT_DAMAGE     1.2f     /* HP per m/s of impact: a fresh shot ~17,
                                 * six to take you down */
#define KNOCKBACK      0.06f    /* m/s of shove per unit of impulse */
#define SELF_SAFE_AGE  0.35f    /* your own ball can't touch you this young */
#define LOST_DIST      150.0f   /* this far from home: dropped back on it */
#define BALL_AIR_MAX   20.0f    /* untouched this long (a long loop round
                                 * three planets can last minutes): dropped
                                 * onto the planet beneath it. Longer than a
                                 * level shot's ~13 s trip round home */
#define BALL_REST      0.40f
#define PLANET_REST    0.35f
#define SETTLE_SPEED   1.2f     /* slower impacts don't bounce */
#define MAX_HITS       32
#define MAX_BODY_IDS   (MAX_BALLS + 2 * MAX_AGENTS + MAX_PROPS * 4)  /* balls, bodies, props */

/* One ball hitting one body this frame. */
typedef struct {
    int   victim, shooter;      /* shooter -1: nobody's (a dropped ball) */
    float damage;
} gun_hit;

typedef struct {
    physics_world *phys;
    world *cur;                 /* during gun_update: for the contact callback */
    int   n_balls;              /* MAG_SIZE x agents at init */
    int   mag;                  /* MAG_SIZE */
    int   ammo[MAX_AGENTS];
    int   ball[MAX_BALLS];      /* body IDs; disabled while in someone's hand */
    int   shooter[MAX_BALLS];   /* who last fired it, -1 if nobody */
    float air_t[MAX_BALLS];     /* seconds since it last touched anything */
    int   body[MAX_AGENTS];     /* each agent's kinematic body and head IDs */
    int   head[MAX_AGENTS];
    int   ball_of_id[MAX_BODY_IDS];   /* body ID -> ball index, or -1 */
    int   agent_of_id[MAX_BODY_IDS];  /* body ID -> agent index, or -1 */
    float cooldown[MAX_AGENTS];
    float t;
    uint32_t rng;
    gun_hit hits[MAX_HITS];     /* this frame's */
    int   n_hits;
    int   shots, pickups, recycled, bounces, hit_count, grounded_out;
} gun;

/* Build the ball world for w (its agents must already be in it): its
 * reachable planets as gravity sources, boulders, beacons and agents as
 * kinematic spheres. Returns 0 on success. */
int  gun_init(gun *g, const world *w);
void gun_free(gun *g);
/* Every ball back in hand: MAG_SIZE each. */
void gun_reset(gun *g);

/* fire[i]: agent i holds its trigger. Fire (one ball per cooldown each,
 * if they have any), move the balls, apply hits (HP, shoves) to w's
 * agents, recycle lost balls, hand out pickups. This frame's hits are in
 * g->hits. */
void gun_update(gun *g, world *w, const int *fire, float dt);
/* Just you firing (everyone else holds still): for tests and scripts. */
void gun_update1(gun *g, world *w, int fire, float dt);

/* Agent i dies: every ball it carried falls out where it was. */
void gun_drop_all(gun *g, const world *w, int i);

/* Where agent i's shots leave from: in front of and below the eye, a
 * little to the right. */
vector gun_muzzle_agent(const world *w, int i);
vector gun_muzzle(const world *w);

/* The shot agent i would fire looking along `look` (unit): where it
 * starts and its velocity, before spread. Bots aim with this too. */
void gun_shot(const world *w, int i, vector look, vector *pos, vector *vel);

/* Ball k (0..n_balls-1) for drawing: 1 if it's out in the world. */
int gun_ball(const gun *g, int k, vector *p, int *resting, int *shooter);

#endif
