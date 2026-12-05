#ifndef PLANETOID_BOT_H
#define PLANETOID_BOT_H
/* The autopilot: drives any agent through the same input you use, under
 * the same rules. It
 *   - aims by flying candidate shots through the real planet gravity and
 *     picking the yaw / pitch whose ball passes closest to the target
 *     (leading it), so it lobs over horizons and across to other planets;
 *   - turns at a limited rate, with some aim noise, and takes a moment
 *     to react to a new target (all set by bot_skill): it can miss;
 *   - strafes and hops while it fights, more when it's been hurt;
 *   - goes for loose balls when its hands are empty;
 *   - when the target is out of reach, plans a launch (coarse
 *     world_plan_launch_agent) to the target's planet, turns, charges,
 *     releases and flies.
 * Agent 0's side and everyone else's are enemies; a bot targets the
 * nearest live agent of the other side. */

#include "gun.h"
#include "world.h"

/* How good the bots are, 0 (clumsy) .. 1 (sharp: the first version,
 * which killed a standing target 10 m away in ~2 s). Sets their aim
 * error, turning speed, reaction time, burst size and the pause between
 * bursts. (With 100 balls each they never run dry, so how much they
 * shoot matters as much as how well.)
 * --skill on the command line. */
extern float bot_skill;
#define BOT_SKILL_DEFAULT 0.35f

#define BOT_THINK      0.25f   /* seconds between decisions */
#define BOT_FIRE_TOL   0.04f   /* fire when this close to the solution */
#define BOT_HIT_RANGE  0.9f    /* a solution passing this close counts */
#define BOT_GATHER_TO  15      /* once out of balls, gather until this many */

typedef enum { BOT_FIGHT, BOT_GATHER, BOT_TRAVEL_AIM, BOT_TRAVEL_CHARGE, BOT_FLY } bot_mode;

typedef struct {
    bot_mode mode;
    int      target;          /* agent being fought, -1 none */
    float    think_t;         /* time to the next decision */
    vector   aim_fwd;         /* wanted heading (tangent) and pitch */
    float    aim_pitch;
    int      has_aim;
    float    miss;            /* how close the current solution passes */
    float    strafe, strafe_t;
    int      travel_to;       /* planet */
    float    charge_goal, charge_held;
    float    travel_cool;     /* seconds before trying another launch */
    int      burst_left;      /* shots left in this burst */
    float    burst_rest;      /* pause before the next one */
    int      fired_last;      /* trigger held last frame */
    float    react_t;         /* a new target / a new shot: wait before firing */
    int      last_target;
    uint32_t rng;
    int      plans, launches_tried;
} bot_state;

void bot_init(bot_state *b, uint32_t seed);

/* Agent i's input and trigger for this frame. */
void bot_think(bot_state *b, const world *w, const gun *g, int i, float dt, input *out, int *fire);

/* Fly a shot from agent i's eye along (fwd, pitch) under the planets'
 * pull for up to `seconds` and return how close it passes to `target`
 * moving at `target_v` (or a big number if it hits a planet first). */
float bot_shot_miss(const world *w, const gun *g, int i, vector fwd, float pitch,
                    vector target, vector target_v, float seconds);

#endif
