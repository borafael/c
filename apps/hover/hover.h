#ifndef HOVER_HOVER_H
#define HOVER_HOVER_H

/* Hovercraft physics in world space, with real gravity.
 *
 * The ship is a rigid body (unit mass). Four hover points under the hull
 * each cast a ray down the ship's own -up axis into the course; a hit
 * closer than the rest height pushes back like a damped spring, at that
 * point, so the springs both carry the ship and tilt it to match slopes,
 * crests and ramps. Leave the ground (off a crest, a ramp, a bridge
 * edge) and nothing holds you up: you fall.
 *
 * Control is hovercraft-like: thrust along the nose, yaw for steering,
 * and a tunable lateral grip that bleeds off sideways slide. Two
 * spheres approximate the hull for collisions with walls, rocks and
 * hard landings.
 *
 * Fixed-step: call hover_step with dt <= HOVER_DT (hover_advance splits
 * any frame time into such steps). */

#include "course.h"

#define HOVER_DT        (1.0f / 240.0f)
#define HOVER_POINTS    4

typedef struct {
    float gravity;        /* m/s^2, world -Y */
    float rest_height;    /* spring length at which force reaches zero */
    float ray_length;     /* how far down the hover rays look */
    float spring_k;       /* per point, accel per metre of compression */
    float spring_c;       /* per point, damping per m/s */
    float spring_prog;    /* progressive term: force *= 1 + prog * x^2 */
    float thrust;         /* m/s^2 at full throttle, on the ground */
    float air_thrust;     /* fraction of thrust while airborne */
    float brake;          /* m/s^2 when braking forwards */
    float traction;       /* drive/brake limit per unit of spring load */
    float climb_full;     /* thrust is full up to this climb (sin angle) */
    float climb_zero;     /* ... and gone from this one */
    float reverse;        /* m/s^2 reversing */
    float drag_lin;       /* per second */
    float drag_quad;      /* per metre */
    float rough_drag;     /* extra linear drag on rough surface */
    float grip;           /* lateral slide decay per second, on road */
    float rough_grip;     /* same on rough ground */
    float turn_rate;      /* rad/s at full steer */
    float turn_response;  /* how fast yaw rate reaches its target, 1/s */
    float air_turn;       /* fraction of turn rate while airborne */
    float air_level;      /* torque gain levelling the ship in the air */
    float ang_damp;       /* angular velocity damping, 1/s */
    float body_radius;    /* collision sphere radius */
    float restitution;    /* bounce off solids */
    float wall_scrape;    /* fraction of along-wall speed lost per unit of
                           * impact steepness (head-on = 1) */
} hover_params;

hover_params hover_params_default(void);

typedef struct {
    float throttle;   /* -1 .. 1 (negative brakes, then reverses) */
    float steer;      /* -1 .. 1, positive = right */
} hover_input;

typedef struct {
    vector pos, vel;
    vector right, up, fwd;   /* orthonormal body frame */
    vector omega;            /* angular velocity, world space, rad/s */

    /* Read-outs from the last step. */
    int    contacts;         /* hover rays that found ground in range */
    int    on_road;          /* hover rays over road */
    float  ground_dist[HOVER_POINTS];
    float  air_time;         /* seconds since any hover ray touched */
    float  impact;           /* largest into-surface speed this step */
    int    hit_wall;         /* body touched a SURF_WALL this step */
} hover_ship;

/* Place the ship at rest at pos facing fwd (projected flat). */
void hover_place(hover_ship *s, vector pos, vector fwd);

void hover_step(hover_ship *s, const hover_params *p, course *c,
                hover_input in, float dt);

/* Run whole HOVER_DT steps over frame_dt, carrying the remainder in
 * *accum. Returns the steps run. impact / hit_wall cover all of them. */
int hover_advance(hover_ship *s, const hover_params *p, course *c,
                  hover_input in, float frame_dt, float *accum);

/* Body-frame hover point k (0..3) in world space. */
vector hover_point(const hover_ship *s, int k);

/* Speed along the nose, m/s. */
float hover_forward_speed(const hover_ship *s);

#endif
