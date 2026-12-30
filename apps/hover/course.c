#include "course.h"
#include "box.h"
#include "sphere.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------------
 * Field layout
 *
 * A figure eight: the start straight runs east at ground level; the east
 * lobe turns left (270 deg) over a crest; the road then runs south along
 * x = 0 on a bridge 7 m up, over the start straight; the west lobe turns
 * right (270 deg) back onto the start.
 *
 * The start line is on the east end of the start straight; the lap ends
 * with the west half of it, which goes through a vertical loop.
 * The loop is a helix: you enter at z = +LOOP_SHIFT/2 and leave at
 * z = -LOOP_SHIFT/2, so the straight is offset on either side of it.
 *
 * Control points are (x, y, z, flag); y is the road surface height above
 * the ground. flag marks the segment from that point to the next:
 * SEG_LOOP = the loop (entry point, exit point), SEG_GAP = no road (a
 * jump). Spacing ~35 m keeps uniform Catmull-Rom well behaved.
 * ------------------------------------------------------------------- */
#define SEG_LOOP 1
#define SEG_GAP  2
#define LOOP_X    -55.0f
static const float FIELD_CTRL[][4] = {
    {  40, 0.0f,  -8, 0 }, {  70, 0.0f,  -5, 0 },
    { 100, 1.5f,  12, 0 }, { 108, 4.0f,  45, 0 }, {  88, 2.0f,  78, 0 },
    {  52, 0.0f,  96, 0 }, {  18, 0.0f,  92, 0 },
    {   0, 2.0f,  62, 0 }, {   0, 5.5f,  30, 0 }, {   0, 7.0f,   0, 0 },
    {   0, 5.5f, -30, 0 }, {   0, 2.0f, -62, 0 },
    { -18, 0.0f, -92, 0 }, { -52, 0.0f, -96, 0 }, { -88, 0.0f, -78, 0 },
    {-110, 0.0f, -45, 0 }, {-112, 0.0f, -10, 0 },
    { -85, 0.0f,   8, 0 }, { LOOP_X, 0.0f, 8, 1 }, { LOOP_X, 0.0f, -8, 0 },
    { -25, 0.0f,  -8, 0 }, {  10, 0.0f,  -8, 0 },
};

/* ---------------------------------------------------------------------
 * Islands layout
 *
 * Three sand islands in open sea: A in the south (start), C in the
 * north-east, B in the north-west. The road stands on pillars 6-14 m
 * above the water the whole way round, anticlockwise:
 *
 *   start on A heading east -> swing north over the sea -> the JUMP
 *   (ramp, a 35 m gap, landing 3 m lower) -> over C, turning west ->
 *   a long bridge along the north with a crest -> over B, turning
 *   south -> curve east onto the loop straight -> the LOOP -> back
 *   onto A and the line.
 *
 * Jump: off a 0.2 rad ramp you need ~30 m/s (108 km/h) to clear it.
 * ------------------------------------------------------------------- */
static const float ISLANDS_CTRL[][4] = {
    {   -5,  8.0f, -120, 0 }, {   25,  8.5f, -122, 0 }, {   55,  9.0f, -118, 0 },
    {   85, 10.0f, -105, 0 }, {  110, 11.0f,  -80, 0 }, {  127, 12.0f,  -50, 0 },
    {  135, 12.5f,  -20, SEG_GAP }, {  141,  9.5f,   25, 0 },
    {  151,  9.5f,   52, 0 }, {  165, 10.0f,   80, 0 }, {  155, 10.5f,  110, 0 },
    {  125, 11.0f,  128, 0 }, {   90, 12.0f,  138, 0 }, {   50, 13.0f,  142, 0 },
    {   10, 14.0f,  142, 0 }, {  -30, 13.0f,  140, 0 }, {  -70, 12.0f,  135, 0 },
    { -110, 11.0f,  125, 0 }, { -145, 10.0f,  110, 0 }, { -178,  9.5f,   85, 0 },
    { -192,  9.0f,   50, 0 }, { -190,  8.5f,   10, 0 }, { -178,  8.0f,  -30, 0 },
    { -155,  8.0f,  -70, 0 }, { -128,  8.0f, -105, 0 }, { -105,  8.0f, -128, 0 },
    {  -85,  8.0f, -136, 0 }, {  -60,  8.0f, -136, SEG_LOOP }, {  -60,  8.0f, -120, 0 },
    {  -35,  8.0f, -120, 0 },
};

/* Islands: domes of sunk spheres {x, z, radius, height above the sea}. */
static const float ISLANDS[][4] = {
    {    0, -122, 70, 6.5f }, {  -38, -138, 50, 4.0f }, {   40, -142, 50, 4.0f },
    {  178,   48, 70, 6.5f }, {  158,   88, 50, 4.0f },
    { -168,   92, 70, 6.5f }, { -130,  122, 50, 4.0f },
};

/* The level being built (course_build sets it; the build is single-threaded). */
static const float (*CTRL)[4];
static int CTRL_N;
#define CTRL_MAX 64

/* Road surface sits a little above its nominal height so ground-level
 * road never coincides with the ground plane. */
#define ROAD_LIFT      0.12f
#define ROAD_THICK     0.60f
#define ROAD_SEG       4        /* samples per road slab (1 in the loop) */
#define CURB_W         0.9f
#define CURB_H         0.06f
#define RAIL_H         1.0f
/* Over the sea the loop's rails run on past it (and a little before it):
 * the ship leaves the loop's bottom with its springs loaded and a few
 * degrees of yaw, and nothing below would catch it. Taller there. */
#define RAIL_RUN_OUT   40
#define RAIL_RUN_IN    15
#define RAIL_RUN_H     1.6f

static vector V(float x, float y, float z) { return (vector){x, y, z}; }
static int wrap_ctrl(int i) { return ((i % CTRL_N) + CTRL_N) % CTRL_N; }
static vector ctrl(int i) {
    i = wrap_ctrl(i);
    return V(CTRL[i][0], CTRL[i][1], CTRL[i][2]);
}
static int is_loop_seg(int i) { return CTRL[wrap_ctrl(i)][3] == SEG_LOOP; }
static int is_gap_seg(int i)  { return CTRL[wrap_ctrl(i)][3] == SEG_GAP; }

static vector catmull(vector p0, vector p1, vector p2, vector p3, float t) {
    float t2 = t * t, t3 = t2 * t;
    vector r;
    r.x = 0.5f * (2*p1.x + (-p0.x + p2.x)*t + (2*p0.x - 5*p1.x + 4*p2.x - p3.x)*t2
                  + (-p0.x + 3*p1.x - 3*p2.x + p3.x)*t3);
    r.y = 0.5f * (2*p1.y + (-p0.y + p2.y)*t + (2*p0.y - 5*p1.y + 4*p2.y - p3.y)*t2
                  + (-p0.y + 3*p1.y - 3*p2.y + p3.y)*t3);
    r.z = 0.5f * (2*p1.z + (-p0.z + p2.z)*t + (2*p0.z - 5*p1.z + 4*p2.z - p3.z)*t2
                  + (-p0.z + 3*p1.z - 3*p2.z + p3.z)*t3);
    return r;
}

static float smooth(float t) { return t * t * (3.0f - 2.0f * t); }

enum { DENSE_PER = 200, DENSE_LOOP = 600 };
#define DENSE_MAX (CTRL_MAX * DENSE_PER + DENSE_LOOP + 1)

/* Dense polyline (positions, up hints, loop flags), then resample at
 * uniform arc length. */
static void build_centerline(course *c) {
    static vector dense[DENSE_MAX], dup[DENSE_MAX];
    static unsigned char dloop[DENSE_MAX], dgap[DENSE_MAX];
    static float  cum[DENSE_MAX];
    int nd = 0;
    for (int i = 0; i < CTRL_N; i++) {
        vector p1 = ctrl(i), p2 = ctrl(i + 1);
        if (is_loop_seg(i)) {
            /* Entry heading = from the previous point to the entry. */
            vector fwd = vector_sub(p1, ctrl(i - 1));
            fwd.y = 0;
            fwd = vector_normalize(fwd);
            vector shift = vector_sub(p2, p1);   /* sideways, entry -> exit */
            const float R = COURSE_LOOP_RADIUS;
            for (int k = 0; k < DENSE_LOOP; k++) {
                float th = 2.0f * (float)M_PI * k / DENSE_LOOP;
                vector p = vector_add(p1, vector_scale(fwd, R * sinf(th)));
                p.y += R * (1.0f - cosf(th));
                p = vector_add(p, vector_scale(shift, smooth((float)k / DENSE_LOOP)));
                dense[nd] = p;
                dup[nd] = vector_add(vector_scale(fwd, -sinf(th)), V(0, cosf(th), 0));
                dloop[nd] = 1;
                dgap[nd] = 0;
                nd++;
            }
            continue;
        }
        /* Neighbours of the loop are mirrored so the road meets the loop
         * heading straight along it. */
        vector p0 = is_loop_seg(i - 1) ? vector_sub(p1, vector_sub(p2, p1)) : ctrl(i - 1);
        vector p3 = is_loop_seg(i + 1) ? vector_add(p2, vector_sub(p2, p1)) : ctrl(i + 2);
        for (int k = 0; k < DENSE_PER; k++) {
            dense[nd] = catmull(p0, p1, p2, p3, (float)k / DENSE_PER);
            dup[nd] = V(0, 1, 0);
            dloop[nd] = 0;
            /* The gap's end points keep road: only its inside is open. */
            dgap[nd] = is_gap_seg(i) && k > 0;
            nd++;
        }
    }
    dense[nd] = dense[0];
    dup[nd] = dup[0];
    dloop[nd] = dloop[0];
    dgap[nd] = 0;
    cum[0] = 0;
    for (int i = 1; i <= nd; i++)
        cum[i] = cum[i - 1] + vector_magnitude(vector_sub(dense[i], dense[i - 1]));
    float total = cum[nd];

    int n = (int)(total / COURSE_SAMPLE_STEP);
    if (n > COURSE_MAX_SAMPLES) n = COURSE_MAX_SAMPLES;
    float step = total / n;
    int j = 0;
    for (int i = 0; i < n; i++) {
        float s = i * step;
        while (j < nd - 1 && cum[j + 1] < s) j++;
        float seg = cum[j + 1] - cum[j];
        float f = seg > 0 ? (s - cum[j]) / seg : 0;
        vector p = vector_add(dense[j], vector_scale(vector_sub(dense[j + 1], dense[j]), f));
        vector u = vector_normalize(vector_add(vector_scale(dup[j], 1.0f - f),
                                               vector_scale(dup[j + 1], f)));
        c->pos[i] = vector_add(p, vector_scale(u, ROAD_LIFT));
        c->up[i] = u;
        c->in_loop[i] = dloop[j] || dloop[j + 1];
        c->gap[i] = dgap[j] && dgap[j + 1];
    }
    c->n = n;
    c->length = total;
    for (int i = 0; i < n; i++) {
        vector d = vector_sub(c->pos[(i + 1) % n], c->pos[(i + n - 1) % n]);
        vector t = vector_normalize(d);
        c->tangent[i] = t;
        /* Make up exactly perpendicular to the tangent. */
        vector r = vector_normalize(vector_cross(c->up[i], t));
        c->up[i] = vector_cross(t, r);
    }
}

/* ----------------------------- solids ------------------------------ */

static void box_aabb(const scene_box *b, vector *mn, vector *mx) {
    vector e;
    e.x = fabsf(b->ux.x) * b->half_extents.x + fabsf(b->uy.x) * b->half_extents.y + fabsf(b->uz.x) * b->half_extents.z;
    e.y = fabsf(b->ux.y) * b->half_extents.x + fabsf(b->uy.y) * b->half_extents.y + fabsf(b->uz.y) * b->half_extents.z;
    e.z = fabsf(b->ux.z) * b->half_extents.x + fabsf(b->uy.z) * b->half_extents.y + fabsf(b->uz.z) * b->half_extents.z;
    *mn = vector_sub(b->center, e);
    *mx = vector_add(b->center, e);
}

static void add_box(course *c, scene_box b, surface_kind surf, solid_look look) {
    if (c->solid_count >= COURSE_MAX_SOLIDS) return;
    course_solid *s = &c->solids[c->solid_count++];
    memset(s, 0, sizeof(*s));
    s->shape = SOLID_BOX; s->surface = surf; s->look = look; s->box = b;
    box_aabb(&b, &s->aabb_min, &s->aabb_max);
}

static void add_sphere(course *c, vector center, float r, surface_kind surf, solid_look look) {
    if (c->solid_count >= COURSE_MAX_SOLIDS) return;
    course_solid *s = &c->solids[c->solid_count++];
    memset(s, 0, sizeof(*s));
    s->shape = SOLID_SPHERE; s->surface = surf; s->look = look;
    s->sphere.center = center; s->sphere.radius = r;
    /* Portal slots stay 0 (memset): they're 1-based, and anything else
     * makes the renderer treat the sphere as portal-straddling and keep it
     * out of its BVH. */
    vector e = V(r, r, r);
    s->aabb_min = vector_sub(center, e);
    s->aabb_max = vector_add(center, e);
}

/* Box with the given frame (right, up, fwd) whose TOP face centre is at
 * top_center. */
static scene_box frame_box(vector top_center, vector right, vector up, vector fwd,
                           vector half) {
    scene_box b;
    b.center = vector_sub(top_center, vector_scale(up, half.y));
    b.half_extents = half;
    b.ux = right; b.uy = up; b.uz = fwd;
    b.material = 0;
    return b;
}

static void road_frame(const course *c, int i, vector *right, vector *up, vector *fwd) {
    vector f = c->tangent[i % c->n];
    vector r = vector_normalize(vector_cross(c->up[i % c->n], f));
    *fwd = f; *right = r; *up = vector_cross(f, r);
}

/* Is the XZ point p clear of every stretch of road lower than max_y? */
static int clear_of_low_road(const course *c, vector p, float max_y, float clearance) {
    for (int i = 0; i < c->n; i++) {
        if (c->pos[i].y > max_y) continue;
        float dx = c->pos[i].x - p.x, dz = c->pos[i].z - p.z;
        if (dx * dx + dz * dz < clearance * clearance) return 0;
    }
    return 1;
}

/* Within the rail run-out / run-in of the loop (water levels only)? */
static int near_loop(const course *c, int i) {
    if (!c->water) return 0;
    for (int k = 1; k <= RAIL_RUN_OUT; k++)
        if (c->in_loop[((i - k) % c->n + c->n) % c->n]) return 1;
    for (int k = 1; k <= RAIL_RUN_IN; k++)
        if (c->in_loop[(i + k) % c->n]) return 1;
    return 0;
}

static void add_rails(course *c, vector mid, vector right, vector up, vector fwd,
                      float half_len, float h) {
    const float hw = COURSE_ROAD_WIDTH * 0.5f;
    for (int side = -1; side <= 1; side += 2) {
        vector top = vector_add(mid, vector_scale(right, side * (hw + 0.25f)));
        top = vector_add(top, vector_scale(up, h));
        add_box(c, frame_box(top, right, up, fwd, V(0.25f, (h + ROAD_THICK) * 0.5f, half_len)),
                SURF_WALL, LOOK_RAIL);
    }
}

static void build_road(course *c) {
    const float hw = COURSE_ROAD_WIDTH * 0.5f;
    int seg_idx = 0;
    for (int i = 0; i < c->n; seg_idx++) {
        if (c->gap[i]) { i++; continue; }
        int loop = c->in_loop[i];
        int step = loop ? 1 : ROAD_SEG;
        if (!loop) {   /* don't let a 4-sample slab run into the loop or a gap */
            while (step > 1 && (c->in_loop[(i + step) % c->n] || c->gap[(i + step) % c->n]))
                step--;
        }
        int i1 = i + step;
        if (i1 > c->n) i1 = c->n;
        vector p0 = c->pos[i], p1 = c->pos[i1 % c->n];
        vector mid = vector_scale(vector_add(p0, p1), 0.5f);
        vector chord = vector_sub(p1, p0);
        float len = vector_magnitude(chord);
        vector fwd = vector_normalize(chord);
        vector uh = vector_add(c->up[i], c->up[i1 % c->n]);
        vector right = vector_normalize(vector_cross(uh, fwd));
        vector up = vector_cross(fwd, right);
        /* Overlap neighbours by the outer-edge wedge gap in bends. */
        vector ta = c->tangent[i], tb = c->tangent[i1 % c->n];
        float turn = acosf(fminf(1.0f, fmaxf(-1.0f, vector_dot(ta, tb))));
        float extra = loop ? 0.05f : hw * turn * 0.5f + 0.25f;
        float half_len = len * 0.5f + extra;

        add_box(c, frame_box(mid, right, up, fwd, V(hw, ROAD_THICK * 0.5f, half_len)),
                SURF_ROAD, i == 0 ? LOOK_START : loop ? LOOK_LOOP : LOOK_ROAD);

        if (loop) {
            /* Rails on both edges guide you round; they can't hold you up. */
            add_rails(c, mid, right, up, fwd, half_len, RAIL_H);
        } else if (near_loop(c, i)) {
            add_rails(c, mid, right, up, fwd, half_len, RAIL_RUN_H);
        } else {
            /* Curbs: thin strips on both edges, alternating red / white. */
            solid_look curb = (seg_idx & 1) ? LOOK_CURB_RED : LOOK_CURB_WHITE;
            for (int side = -1; side <= 1; side += 2) {
                vector top = vector_add(mid, vector_scale(right, side * (hw - CURB_W * 0.5f)));
                top = vector_add(top, vector_scale(up, CURB_H));
                add_box(c, frame_box(top, right, up, fwd,
                                     V(CURB_W * 0.5f, (ROAD_THICK + CURB_H) * 0.5f, len * 0.5f)),
                        SURF_ROAD, curb);
            }
        }

        /* Pillars under raised road (and the bottom of a raised loop),
         * where they don't stand on lower road. */
        if ((!loop || up.y > 0.95f) && mid.y > 3.0f && seg_idx % 5 == 0) {
            for (int side = -1; side <= 1; side += 2) {
                vector base = vector_add(mid, vector_scale(right, side * (hw - 1.2f)));
                float top_y = base.y - ROAD_THICK;
                base.y = 0;
                if (!clear_of_low_road(c, base, top_y - 3.0f, hw + 1.5f)) continue;
                scene_box b = scene_box_aabb(V(base.x - 0.6f, -0.5f, base.z - 0.6f),
                                             V(base.x + 0.6f, top_y, base.z + 0.6f), 0);
                add_box(c, b, SURF_WALL, LOOK_PILLAR);
            }
        }
        i = i1;
    }
}

/* Kicker ramp: a box tilted up by `angle`, its low entry edge flush with
 * the road surface at sample i. */
static void add_kicker(course *c, int i, float length, float angle, float width) {
    vector right, up, fwd;
    road_frame(c, i, &right, &up, &fwd);
    float ca = cosf(angle), sa = sinf(angle);
    vector kz = vector_add(vector_scale(fwd, ca), vector_scale(up, sa));
    vector ky = vector_sub(vector_scale(up, ca), vector_scale(fwd, sa));
    float hy = 1.0f, hz = length * 0.5f;
    vector p0 = c->pos[i];
    scene_box b;
    b.center = vector_add(vector_sub(p0, vector_scale(ky, hy)), vector_scale(kz, hz));
    b.half_extents = V(width * 0.5f, hy, hz);
    b.ux = right; b.uy = ky; b.uz = kz;
    b.material = 0;
    add_box(c, b, SURF_ROAD, LOOK_KICKER);
}

static void build_field_scenery(course *c) {
    /* Infield hills: big spheres mostly underground. Drivable shortcuts,
     * but rough (slow) surface. */
    add_sphere(c, V(55, -32, 45), 40, SURF_ROUGH, LOOK_HILL);
    add_sphere(c, V(-60, -32, -50), 40, SURF_ROUGH, LOOK_HILL);
    add_sphere(c, V(-60, -60, 70), 70, SURF_ROUGH, LOOK_HILL);
    add_sphere(c, V(70, -60, -75), 70, SURF_ROUGH, LOOK_HILL);

    /* Rocks scattered off-road (only where they leave the road clear). */
    static const float ROCKS[][4] = {
        {  40, -0.8f,  22, 2.4f }, {  82, -1.0f,  40, 3.0f }, {  25, -0.5f,  70, 1.8f },
        { -40, -0.8f, -22, 2.4f }, { -84, -1.0f, -38, 3.2f }, { -28, -0.5f, -70, 1.8f },
        { 125, -1.5f,  60, 4.0f }, {-125, -1.5f, -60, 4.0f }, {  30, -1.0f, 112, 3.0f },
        { -30, -1.0f,-112, 3.0f }, { 118, -1.0f, -20, 3.5f }, {-118, -1.0f,  20, 3.5f },
    };
    for (size_t k = 0; k < sizeof(ROCKS) / sizeof(ROCKS[0]); k++) {
        vector p = V(ROCKS[k][0], ROCKS[k][1], ROCKS[k][2]);
        if (clear_of_low_road(c, p, 100.0f, COURSE_ROAD_WIDTH * 0.5f + ROCKS[k][3] + 1.0f))
            add_sphere(c, p, ROCKS[k][3], SURF_ROUGH, LOOK_ROCK);
    }

    /* Map boundary walls. */
    vector mn = c->map_min, mx = c->map_max;
    const float t = 2.0f, h = 3.0f;
    add_box(c, scene_box_aabb(V(mn.x, -1, mn.z), V(mx.x, h, mn.z + t), 0), SURF_WALL, LOOK_BARRIER);
    add_box(c, scene_box_aabb(V(mn.x, -1, mx.z - t), V(mx.x, h, mx.z), 0), SURF_WALL, LOOK_BARRIER);
    add_box(c, scene_box_aabb(V(mn.x, -1, mn.z), V(mn.x + t, h, mx.z), 0), SURF_WALL, LOOK_BARRIER);
    add_box(c, scene_box_aabb(V(mx.x - t, -1, mn.z), V(mx.x, h, mx.z), 0), SURF_WALL, LOOK_BARRIER);
}

/* Height of the island surface at (x, z), or -1 over open sea. */
static float island_height(float x, float z) {
    float best = -1.0f;
    for (size_t k = 0; k < sizeof(ISLANDS) / sizeof(ISLANDS[0]); k++) {
        float dx = x - ISLANDS[k][0], dz = z - ISLANDS[k][1], R = ISLANDS[k][2];
        float d2 = dx * dx + dz * dz;
        if (d2 >= R * R) continue;
        float y = ISLANDS[k][3] - R + sqrtf(R * R - d2);
        if (y > best) best = y;
    }
    return best;
}

/* Box of half extents `half` along axes (ux, uy, uz), centred at `center`. */
static scene_box axes_box(vector center, vector ux, vector uy, vector uz, vector half) {
    scene_box b;
    b.center = center; b.half_extents = half;
    b.ux = ux; b.uy = uy; b.uz = uz;
    b.material = 0;
    return b;
}

/* A palm: three trunk segments bending away along `lean`, a coconut
 * cluster and six drooping fronds. */
static void add_palm(course *c, vector base, float lean, float height) {
    vector ld = V(cosf(lean), 0, sinf(lean));
    float seg = height / 3.0f;
    vector p = base;
    vector a = V(0, 1, 0);
    for (int k = 0; k < 3; k++) {
        float tilt = 0.08f + 0.11f * (float)k;
        a = vector_normalize(vector_add(vector_scale(ld, sinf(tilt)), V(0, cosf(tilt), 0)));
        vector ux = vector_normalize(vector_cross(a, V(0, 0, 1)));
        vector uz = vector_cross(ux, a);
        add_box(c, axes_box(vector_add(p, vector_scale(a, seg * 0.5f)), ux, a, uz,
                            V(0.24f - 0.03f * (float)k, seg * 0.5f + 0.05f, 0.24f - 0.03f * (float)k)),
                SURF_WALL, LOOK_TRUNK);
        p = vector_add(p, vector_scale(a, seg));
    }
    add_sphere(c, vector_sub(p, V(0, 0.25f, 0)), 0.45f, SURF_WALL, LOOK_COCONUT);
    for (int k = 0; k < 6; k++) {
        float az = lean + (float)k * (2.0f * (float)M_PI / 6.0f) + 0.3f;
        vector d = V(cosf(az), 0, sinf(az));
        float droop = 0.35f + 0.08f * (float)(k & 1);
        vector fwd = vector_add(vector_scale(d, cosf(droop)), V(0, -sinf(droop), 0));
        vector up = vector_add(vector_scale(d, sinf(droop)), V(0, cosf(droop), 0));
        vector right = vector_cross(up, fwd);
        add_box(c, axes_box(vector_add(p, vector_scale(fwd, 1.9f)), right, up, fwd,
                            V(0.55f, 0.05f, 1.9f)),
                SURF_WALL, LOOK_LEAF);
    }
}

/* Horizontal distance from (x, z) to the nearest centerline sample. */
static float road_distance(const course *c, float x, float z) {
    float best = 1e30f;
    for (int i = 0; i < c->n; i++) {
        float dx = c->pos[i].x - x, dz = c->pos[i].z - z;
        float d2 = dx * dx + dz * dz;
        if (d2 < best) best = d2;
    }
    return sqrtf(best);
}

static void build_islands_scenery(course *c) {
    for (size_t k = 0; k < sizeof(ISLANDS) / sizeof(ISLANDS[0]); k++) {
        float R = ISLANDS[k][2];
        add_sphere(c, V(ISLANDS[k][0], ISLANDS[k][3] - R, ISLANDS[k][1]), R,
                   SURF_ROUGH, LOOK_SAND);
    }
    /* Palms on rings round each island's summit, clear of the road (the
     * fronds span ~4 m) and above the waterline. Deterministic jitter. */
    unsigned seed = 12345u;
    for (size_t k = 0; k < sizeof(ISLANDS) / sizeof(ISLANDS[0]); k++) {
        if (ISLANDS[k][2] < 60.0f) continue;   /* main domes only, 8 each */
        int palms = 0;
        for (int ring = 1; ring <= 3 && palms < 8; ring++) {
            int per = 3 + ring * 2;
            for (int j = 0; j < per; j++) {
                seed = seed * 1103515245u + 12345u;
                float jit = (float)((seed >> 16) & 1023) / 1023.0f;
                float ang = (float)j / per * 2.0f * (float)M_PI + jit;
                float rad = ring * 7.0f + jit * 3.0f;
                float x = ISLANDS[k][0] + rad * cosf(ang), z = ISLANDS[k][1] + rad * sinf(ang);
                float y = island_height(x, z);
                if (y < 0.8f) continue;
                if (road_distance(c, x, z) < COURSE_ROAD_WIDTH * 0.5f + 6.0f) continue;
                add_palm(c, V(x, y - 0.3f, z), ang + jit, 6.0f + 2.0f * jit);
                if (++palms >= 8) break;
            }
        }
    }
}

/* The jump: a ramp ending at the first sample of each gap. */
static void build_jumps(course *c) {
    for (int i = 1; i < c->n; i++)
        if (c->gap[i] && !c->gap[i - 1])
            add_kicker(c, i - 8, 8.2f, 0.2f, COURSE_ROAD_WIDTH);
}

static int build_grid(course *c) {
    float cs = COURSE_GRID_CELL;
    c->grid_w = (int)ceilf((c->map_max.x - c->map_min.x) / cs);
    c->grid_h = (int)ceilf((c->map_max.z - c->map_min.z) / cs);
    int cells = c->grid_w * c->grid_h;
    c->cell_start = calloc((size_t)cells + 1, sizeof(int));
    c->stamp = calloc((size_t)c->solid_count + 1, sizeof(unsigned));
    if (!c->cell_start || !c->stamp) return 0;

    for (int pass = 0; pass < 2; pass++) {
        int *fill = NULL;
        if (pass == 1) {
            for (int i = 0; i < cells; i++) c->cell_start[i + 1] += c->cell_start[i];
            c->cell_items = malloc(sizeof(int) * (size_t)(c->cell_start[cells] + 1));
            fill = calloc((size_t)cells, sizeof(int));
            if (!c->cell_items || !fill) { free(fill); return 0; }
        }
        for (int s = 0; s < c->solid_count; s++) {
            const course_solid *so = &c->solids[s];
            int x0 = (int)floorf((so->aabb_min.x - c->map_min.x) / cs);
            int x1 = (int)floorf((so->aabb_max.x - c->map_min.x) / cs);
            int z0 = (int)floorf((so->aabb_min.z - c->map_min.z) / cs);
            int z1 = (int)floorf((so->aabb_max.z - c->map_min.z) / cs);
            if (x0 < 0) x0 = 0;
            if (z0 < 0) z0 = 0;
            if (x1 >= c->grid_w) x1 = c->grid_w - 1;
            if (z1 >= c->grid_h) z1 = c->grid_h - 1;
            for (int z = z0; z <= z1; z++)
                for (int x = x0; x <= x1; x++) {
                    int cell = z * c->grid_w + x;
                    if (pass == 0) c->cell_start[cell + 1]++;
                    else c->cell_items[c->cell_start[cell] + fill[cell]++] = s;
                }
        }
        free(fill);
    }
    return 1;
}

static const char *const LEVEL_NAMES[COURSE_LEVELS] = { "field", "islands" };

const char *course_level_name(course_level level) {
    return level >= 0 && level < COURSE_LEVELS ? LEVEL_NAMES[level] : "?";
}

int course_level_parse(const char *name) {
    for (int k = 0; k < COURSE_LEVELS; k++)
        if (!strcmp(name, LEVEL_NAMES[k])) return k;
    return -1;
}

int course_build(course *c, course_level level) {
    memset(c, 0, sizeof(*c));
    c->level = level;
    if (level == COURSE_ISLANDS) {
        CTRL = ISLANDS_CTRL;
        CTRL_N = (int)(sizeof(ISLANDS_CTRL) / sizeof(ISLANDS_CTRL[0]));
        c->water = 1;
        c->map_min = V(-230, 0, -190);
        c->map_max = V(230, 0, 190);
    } else {
        CTRL = FIELD_CTRL;
        CTRL_N = (int)(sizeof(FIELD_CTRL) / sizeof(FIELD_CTRL[0]));
        c->map_min = V(-140, 0, -130);
        c->map_max = V(140, 0, 130);
    }
    build_centerline(c);
    build_road(c);
    if (level == COURSE_ISLANDS) {
        build_jumps(c);
        build_islands_scenery(c);
    } else {
        /* Kicker on the start straight, just past the bridge. */
        add_kicker(c, course_nearest(c, V(15, ROAD_LIFT, -8), -1, 0), 6.0f, 0.12f, 8.0f);
        build_field_scenery(c);
    }
    return build_grid(c);
}

void course_free(course *c) {
    free(c->cell_start); free(c->cell_items); free(c->stamp);
    c->cell_start = NULL; c->cell_items = NULL; c->stamp = NULL;
}

/* ----------------------------- queries ----------------------------- */

typedef void (*solid_visit_fn)(course *c, int s, void *user);

/* Visit each solid whose grid cells overlap the XZ box once. */
static void visit_region(course *c, float x0f, float z0f, float x1f, float z1f,
                         solid_visit_fn fn, void *user) {
    float cs = COURSE_GRID_CELL;
    int x0 = (int)floorf((x0f - c->map_min.x) / cs), x1 = (int)floorf((x1f - c->map_min.x) / cs);
    int z0 = (int)floorf((z0f - c->map_min.z) / cs), z1 = (int)floorf((z1f - c->map_min.z) / cs);
    if (x0 < 0) x0 = 0;
    if (z0 < 0) z0 = 0;
    if (x1 >= c->grid_w) x1 = c->grid_w - 1;
    if (z1 >= c->grid_h) z1 = c->grid_h - 1;
    if (++c->stamp_now == 0) {
        memset(c->stamp, 0, sizeof(unsigned) * (size_t)c->solid_count);
        c->stamp_now = 1;
    }
    for (int z = z0; z <= z1; z++)
        for (int x = x0; x <= x1; x++) {
            int cell = z * c->grid_w + x;
            for (int k = c->cell_start[cell]; k < c->cell_start[cell + 1]; k++) {
                int s = c->cell_items[k];
                if (c->stamp[s] == c->stamp_now) continue;
                c->stamp[s] = c->stamp_now;
                fn(c, s, user);
            }
        }
}

typedef struct { vector ro, rd; float max_t; course_hit hit; } ray_q;

static void ray_visit(course *c, int s, void *user) {
    ray_q *q = user;
    const course_solid *so = &c->solids[s];
    float t;
    vector n;
    /* The intersectors return the exit hit for an origin inside the
     * solid; for a hover ray that means "fully compressed", so report a
     * hit at the origin pushing straight back up the ray. */
    int inside;
    if (so->shape == SOLID_BOX) {
        vector d = vector_sub(q->ro, so->box.center);
        inside = fabsf(vector_dot(d, so->box.ux)) < so->box.half_extents.x &&
                 fabsf(vector_dot(d, so->box.uy)) < so->box.half_extents.y &&
                 fabsf(vector_dot(d, so->box.uz)) < so->box.half_extents.z;
    } else {
        vector d = vector_sub(q->ro, so->sphere.center);
        inside = vector_dot(d, d) < so->sphere.radius * so->sphere.radius;
    }
    if (inside) {
        q->hit.t = 0.0f;
        q->hit.normal = vector_scale(q->rd, -1.0f);
        q->hit.surface = so->surface;
        return;
    }
    if (q->hit.t == 0.0f) return;
    if (so->shape == SOLID_BOX) {
        t = rt_intersect_box(q->ro, q->rd, &so->box);
        if (t <= 0 || t >= q->max_t || (q->hit.t >= 0 && t >= q->hit.t)) return;
        n = rt_normal_box(vector_add(q->ro, vector_scale(q->rd, t)), &so->box);
    } else {
        t = rt_intersect_sphere(q->ro, q->rd, &so->sphere);
        if (t <= 0 || t >= q->max_t || (q->hit.t >= 0 && t >= q->hit.t)) return;
        n = rt_normal_sphere(vector_add(q->ro, vector_scale(q->rd, t)), &so->sphere);
    }
    if (vector_dot(n, q->rd) > 0) n = vector_scale(n, -1.0f);
    q->hit.t = t;
    q->hit.normal = n;
    q->hit.surface = so->surface;
}

course_hit course_raycast(course *c, vector ro, vector rd, float max_t) {
    ray_q q = { ro, rd, max_t, { -1.0f, V(0, 1, 0), SURF_ROUGH } };
    /* Ground plane y = 0 (an origin below it is fully compressed). The
     * sea isn't solid: the game catches you when you touch it. */
    if (c->water) {
        /* no ground */
    } else if (ro.y < 0) {
        q.hit.t = 0.0f; q.hit.normal = V(0, 1, 0); q.hit.surface = SURF_ROUGH;
        return q.hit;
    }
    if (!c->water && rd.y < -1e-6f) {
        float t = -ro.y / rd.y;
        if (t < max_t) { q.hit.t = t; q.hit.normal = V(0, 1, 0); q.hit.surface = SURF_ROUGH; }
    }
    vector end = vector_add(ro, vector_scale(rd, max_t));
    visit_region(c, fminf(ro.x, end.x), fminf(ro.z, end.z),
                 fmaxf(ro.x, end.x), fmaxf(ro.z, end.z), ray_visit, &q);
    return q.hit;
}

typedef struct { vector c; float r; course_contact_fn cb; void *user; int count; } sph_q;

static void sphere_visit(course *c, int s, void *user) {
    sph_q *q = user;
    const course_solid *so = &c->solids[s];
    if (so->shape == SOLID_SPHERE) {
        vector d = vector_sub(q->c, so->sphere.center);
        float dist = vector_magnitude(d);
        float depth = so->sphere.radius + q->r - dist;
        if (depth <= 0 || dist < 1e-6f) return;
        q->cb(q->user, vector_scale(d, 1.0f / dist), depth, so->surface);
        q->count++;
        return;
    }
    const scene_box *b = &so->box;
    vector d = vector_sub(q->c, b->center);
    float lx = vector_dot(d, b->ux), ly = vector_dot(d, b->uy), lz = vector_dot(d, b->uz);
    float hx = b->half_extents.x, hy = b->half_extents.y, hz = b->half_extents.z;
    float cx = fmaxf(-hx, fminf(hx, lx));
    float cy = fmaxf(-hy, fminf(hy, ly));
    float cz = fmaxf(-hz, fminf(hz, lz));
    float ex = lx - cx, ey = ly - cy, ez = lz - cz;
    float dist2 = ex * ex + ey * ey + ez * ez;
    vector n;
    float depth;
    if (dist2 > 1e-10f) {
        float dist = sqrtf(dist2);
        depth = q->r - dist;
        if (depth <= 0) return;
        n = vector_normalize(vector_add(vector_add(vector_scale(b->ux, ex),
                                                   vector_scale(b->uy, ey)),
                                        vector_scale(b->uz, ez)));
    } else {
        /* Centre inside the box: leave by the nearest face. */
        float px = hx - fabsf(lx), py = hy - fabsf(ly), pz = hz - fabsf(lz);
        if (px <= py && px <= pz) { n = vector_scale(b->ux, lx < 0 ? -1.0f : 1.0f); depth = px + q->r; }
        else if (py <= pz)        { n = vector_scale(b->uy, ly < 0 ? -1.0f : 1.0f); depth = py + q->r; }
        else                      { n = vector_scale(b->uz, lz < 0 ? -1.0f : 1.0f); depth = pz + q->r; }
    }
    q->cb(q->user, n, depth, so->surface);
    q->count++;
}

int course_sphere_contacts(course *c, vector center, float radius,
                           course_contact_fn cb, void *user) {
    sph_q q = { center, radius, cb, user, 0 };
    if (!c->water && center.y < radius) {
        cb(user, V(0, 1, 0), radius - center.y, SURF_ROUGH);
        q.count++;
    }
    visit_region(c, center.x - radius, center.z - radius,
                 center.x + radius, center.z + radius, sphere_visit, &q);
    return q.count;
}

int course_nearest(const course *c, vector p, int hint, int window) {
    int best = 0;
    float best_d = 1e30f;
    if (hint >= 0) {
        for (int k = -window; k <= window; k++) {
            int i = ((hint + k) % c->n + c->n) % c->n;
            vector d = vector_sub(c->pos[i], p);
            float d2 = vector_dot(d, d);
            if (d2 < best_d) { best_d = d2; best = i; }
        }
        if (best_d < 30.0f * 30.0f) return best;
    }
    for (int i = 0; i < c->n; i++) {
        vector d = vector_sub(c->pos[i], p);
        float d2 = vector_dot(d, d);
        if (d2 < best_d) { best_d = d2; best = i; }
    }
    return best;
}

int course_delta(const course *c, int a, int b) {
    int d = ((b - a) % c->n + c->n) % c->n;
    if (d > c->n / 2) d -= c->n;
    return d;
}
