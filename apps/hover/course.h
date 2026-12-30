#ifndef HOVER_COURSE_H
#define HOVER_COURSE_H

/* The course: a world with real ground everywhere, and a road on it.
 *
 * Everything solid is one of two analytic shapes (oriented boxes and
 * spheres) plus the ground plane y = 0. The same list is drawn by the
 * renderer and is what the ship's hover rays and body collide with, so
 * what you see is exactly what you drive on.
 *
 * The road follows a closed centerline (Catmull-Rom through hand-placed
 * control points, resampled every COURSE_SAMPLE_STEP metres).
 *
 * A vertical loop sits on the start straight. Nothing holds you to it
 * but speed: at the top you need v^2/R >= g, or you fall off the ceiling.
 * It's a helix: the exit is shifted sideways (LOOP_SHIFT) from the entry
 * so the two roads don't overlap at the bottom.
 *
 * The centerline does NOT constrain the ship: it only answers "how far
 * round the lap are you" (progress, laps, respawn point, the bot's
 * line).
 *
 * Levels:
 *   COURSE_FIELD    the figure eight on grass (ground plane y = 0 is
 *                   drivable rough ground everywhere).
 *   COURSE_ISLANDS  a road on pillars over open sea between sand islands:
 *                   y = 0 is water, not ground. A jump (ramp, then a gap
 *                   with no road, then a lower landing) and the loop are
 *                   speed checks; too slow and you're in the sea. */

#include "vector.h"
#include "scene.h"

#define COURSE_ROAD_WIDTH    14.0f
#define COURSE_SAMPLE_STEP    1.0f
#define COURSE_MAX_SAMPLES 2048
#define COURSE_MAX_SOLIDS  2048
#define COURSE_GRID_CELL    12.0f
#define COURSE_LOOP_RADIUS  13.0f

typedef enum {
    COURSE_FIELD = 0,
    COURSE_ISLANDS,
    COURSE_LEVELS
} course_level;

typedef enum {
    SURF_ROUGH = 0,   /* grass, dirt, hills: drivable, slow */
    SURF_ROAD  = 1,   /* asphalt, curbs, ramps */
    SURF_WALL  = 2,   /* barriers, pillars: not meant to be driven on */
} surface_kind;

typedef enum {
    SOLID_BOX    = 0,
    SOLID_SPHERE = 1,
} solid_shape;

/* What a solid is for the renderer (its material); physics ignores it. */
typedef enum {
    LOOK_ROAD = 0, LOOK_CURB_RED, LOOK_CURB_WHITE, LOOK_KICKER,
    LOOK_PILLAR, LOOK_HILL, LOOK_ROCK, LOOK_BARRIER, LOOK_START, LOOK_RAIL, LOOK_LOOP,
    LOOK_SAND, LOOK_TRUNK, LOOK_LEAF, LOOK_COCONUT,
    LOOK_COUNT
} solid_look;

typedef struct {
    solid_shape  shape;
    surface_kind surface;
    solid_look   look;
    scene_box    box;      /* shape == SOLID_BOX (material unused) */
    scene_sphere sphere;   /* shape == SOLID_SPHERE (material unused) */
    vector       aabb_min, aabb_max;
} course_solid;

typedef struct {
    /* Centerline, uniformly resampled, closed (sample n wraps to 0). */
    vector pos[COURSE_MAX_SAMPLES];     /* road surface at the centre */
    vector tangent[COURSE_MAX_SAMPLES]; /* unit, 3D */
    vector up[COURSE_MAX_SAMPLES];      /* road surface normal (unit): world
                                         * up on flat road, radial in the loop */
    unsigned char in_loop[COURSE_MAX_SAMPLES];
    unsigned char gap[COURSE_MAX_SAMPLES];  /* no road here (jump gap) */
    int    n;
    float  length;                      /* n * COURSE_SAMPLE_STEP */

    course_level level;
    int          water;    /* y = 0 is sea (not solid), else ground */

    course_solid solids[COURSE_MAX_SOLIDS];
    int          solid_count;

    /* Uniform XZ grid over the map bounds: each cell lists the solids
     * whose AABB overlaps it, so a query touches a handful of solids. */
    vector map_min, map_max;
    int    grid_w, grid_h;
    int   *cell_start;   /* grid_w*grid_h + 1 offsets into cell_items */
    int   *cell_items;
    unsigned *stamp;     /* per-solid dedupe stamps for queries */
    unsigned  stamp_now;
} course;

/* Build a level. Returns 0 on allocation failure. */
int  course_build(course *c, course_level level);
const char *course_level_name(course_level level);
/* Level by name ("field", "islands"), or -1. */
int  course_level_parse(const char *name);
void course_free(course *c);

typedef struct {
    float  t;          /* distance along the ray, < 0 = no hit */
    vector normal;     /* unit, facing the ray origin */
    surface_kind surface;
} course_hit;

/* Closest hit along a ray (rd unit) within max_t, against the ground
 * plane (not on a water level) and every solid. Uses the raytracer's own intersectors. */
course_hit course_raycast(course *c, vector ro, vector rd, float max_t);

/* Push a sphere out of everything it overlaps. For each contact, calls
 * cb(user, normal, depth, surface) with normal pointing out of the solid
 * (towards the sphere centre). Returns the number of contacts. */
typedef void (*course_contact_fn)(void *user, vector normal, float depth,
                                  surface_kind surface);
int course_sphere_contacts(course *c, vector center, float radius,
                           course_contact_fn cb, void *user);

/* Index of the centerline sample nearest to p. With hint >= 0, searches
 * only +-window samples around it (cheap, and stable where the course
 * crosses itself); falls back to a full search if that is far off. */
int course_nearest(const course *c, vector p, int hint, int window);

/* Signed sample distance from a to b going forwards, in (-n/2, n/2]. */
int course_delta(const course *c, int a, int b);

#endif
