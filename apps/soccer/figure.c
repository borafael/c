#include "figure.h"

#include <math.h>

#define D2R(a) ((a) * (float)M_PI / 180.0f)

/* ------------------------------------------------------------ Proportions
 * Local frame: x forward, y up, z to the player's right. Heights are for
 * a figure standing straight; the hips are the pivot for lean, pitch and
 * roll. */
#define HIP_Y        0.98f
#define HIPS_R       0.20f
#define CHEST_UP     0.46f   /* chest centre above the hips (along the spine) */
#define CHEST_R      0.29f
#define HEAD_UP      0.92f
#define HEAD_R       0.21f
#define SHOULDER_UP  0.62f
#define SHOULDER_Z   0.27f
#define SHOULDER_R   0.12f
#define UPPER_ARM    0.30f
#define FOREARM      0.28f
#define ELBOW_R      0.085f
#define HAND_R       0.085f
#define LEG_Z        0.12f
#define LEG_TOP_Y    0.92f
#define THIGH        0.44f
#define SHIN         0.42f
#define HIP_JOINT_R  0.12f
#define KNEE_R       0.11f
#define BOOT_R       0.11f

#define MAX_SPHERES  16

typedef struct { vector p; float r; int mat; } bone;

figure_pose figure_pose_lerp(const figure_pose *a, const figure_pose *b, float t) {
    const float *pa = (const float *)a, *pb = (const float *)b;
    figure_pose o;
    float *po = (float *)&o;
    for (int i = 0; i < (int)(sizeof o / sizeof(float)); i++) po[i] = pa[i] + (pb[i] - pa[i]) * t;
    return o;
}

/* ------------------------------------------------------------------ Kit */

static scene_color rgb(uint32_t v) {
    return (scene_color){(unsigned char)(v >> 16), (unsigned char)(v >> 8), (unsigned char)v};
}

static int add_mat(scene *s, scene_color c) {
    scene_material m = scene_material_default();
    m.albedo = c;
    return scene_add_material(s, m);
}

static float colour_dist(uint32_t a, uint32_t b) {
    float dr = (float)((a >> 16) & 255) - (float)((b >> 16) & 255);
    float dg = (float)((a >> 8) & 255) - (float)((b >> 8) & 255);
    float db = (float)(a & 255) - (float)(b & 255);
    return dr * dr + dg * dg + db * db;
}

figure_kit figure_kit_add(scene *s, const country *c) {
    /* Shirt in the team's colour; shorts in the flag colour furthest from
     * it, so the two always read apart (Brazil: yellow over blue). */
    uint32_t shorts = c->hud_rgb;
    float best = -1.0f;
    for (int y = 0; y < 5; y++)
        for (int x = 0; x < 5; x++) {
            uint32_t col = country_sample(c, (0.5f + (float)x) / 5.0f, (0.5f + (float)y) / 5.0f);
            float d = colour_dist(col, c->hud_rgb);
            if (d > best) { best = d; shorts = col; }
        }
    return (figure_kit){
        .head   = add_mat(s, (scene_color){228, 228, 234}),
        .shirt  = add_mat(s, rgb(c->hud_rgb)),
        .shorts = add_mat(s, rgb(shorts)),
        .hands  = add_mat(s, (scene_color){242, 242, 242}),
        .boots  = add_mat(s, (scene_color){26, 26, 30}),
    };
}

/* --------------------------------------------------------------- Skeleton */

/* Pitch forward about the local z axis: +x tips down. */
static vector pitch_fwd(vector v, float a) {
    float c = cosf(a), s = sinf(a);
    return (vector){v.x * c + v.y * s, -v.x * s + v.y * c, v.z};
}

/* Roll to the right about the local x axis: +y tips toward +z. */
static vector roll_right(vector v, float a) {
    float c = cosf(a), s = sinf(a);
    return (vector){v.x, v.y * c - v.z * s, v.y * s + v.z * c};
}

/* Unit direction of a limb segment swung `swing` degrees forward from
 * hanging straight down, then lifted out sideways by `splay` (side: -1
 * left, +1 right). */
static vector limb_dir(float swing, float splay, float side) {
    float a = D2R(swing), b = D2R(splay) * side;
    return (vector){sinf(a), -cosf(a) * cosf(b), cosf(a) * sinf(b)};
}

static vector along(vector from, vector dir, float len) {
    return vector_add(from, vector_scale(dir, len));
}

static int skeleton(bone *out, const figure_pose *ps, const figure_kit *kit, int chest_mat) {
    int n = 0;
    const vector hips = {0, HIP_Y, 0};
    const float lean = D2R(ps->lean);
#define UPPER(x, y, z) vector_add(hips, pitch_fwd((vector){(x), (y), (z)}, lean))
    out[n++] = (bone){vector_add(hips, (vector){0, 0.02f, 0}), HIPS_R, kit->shorts};
    out[n++] = (bone){UPPER(0, CHEST_UP, 0), CHEST_R, chest_mat};
    out[n++] = (bone){UPPER(0.02f, HEAD_UP, 0), HEAD_R, kit->head};
    for (int i = 0; i < 2; i++) {
        float side = i ? 1.0f : -1.0f;
        vector sh = UPPER(0, SHOULDER_UP, side * SHOULDER_Z);
        vector el = along(sh, limb_dir(ps->shoulder[i] + ps->lean, ps->splay[i], side), UPPER_ARM);
        vector ha = along(el, limb_dir(ps->shoulder[i] + ps->lean + ps->elbow[i], ps->splay[i], side), FOREARM);
        out[n++] = (bone){sh, SHOULDER_R, kit->shirt};
        out[n++] = (bone){el, ELBOW_R, kit->shirt};
        out[n++] = (bone){ha, HAND_R, kit->hands};

        vector top = {0, LEG_TOP_Y, side * LEG_Z};
        vector thigh = limb_dir(ps->hip[i], 0.0f, side);
        vector kn = along(top, thigh, THIGH);
        vector an = along(kn, limb_dir(ps->hip[i] - ps->knee[i], 0.0f, side), SHIN);
        out[n++] = (bone){along(top, thigh, 0.06f), HIP_JOINT_R, kit->shorts};
        out[n++] = (bone){kn, KNEE_R, kit->shorts};
        out[n++] = (bone){vector_add(an, (vector){0.09f, -0.02f, 0}), BOOT_R, kit->boots};
    }
#undef UPPER
    /* Tip the whole body around the hips, then stand it on the grass: the
     * lowest sphere touches y = 0, plus the pose's lift. A soft minimum,
     * so when the other foot takes over as the lowest the body eases
     * across instead of popping. */
    const float soft = 0.04f;
    float low = 1e9f, sum = 0.0f;
    for (int i = 0; i < n; i++) {
        vector v = vector_sub(out[i].p, hips);
        v = roll_right(pitch_fwd(v, D2R(ps->pitch)), D2R(ps->roll));
        out[i].p = vector_add(hips, v);
        low = fminf(low, out[i].p.y - out[i].r);
    }
    for (int i = 0; i < n; i++) sum += expf(-(out[i].p.y - out[i].r - low) / soft);
    low -= soft * logf(sum);
    for (int i = 0; i < n; i++) out[i].p.y += ps->lift - low;
    return n;
}

/* The skeleton's spheres in world space. */
static int world_bones(bone *b, const figure_pose *p, const figure_kit *kit, int chest_material,
                       float x, float z, float heading) {
    int n = skeleton(b, p, kit, chest_material);
    float c = cosf(heading), sn = sinf(heading);
    for (int i = 0; i < n; i++) {
        vector l = b[i].p;
        b[i].p = (vector){x + l.x * c - l.z * sn, l.y, z + l.x * sn + l.z * c};
    }
    return n;
}

void figure_add(scene *s, const figure_pose *p, const figure_kit *kit, int chest_material,
                float x, float z, float heading) {
    bone b[MAX_SPHERES];
    int n = world_bones(b, p, kit, chest_material, x, z, heading);
    for (int i = 0; i < n; i++)
        scene_add_sphere(s, (scene_sphere){.center = b[i].p, .radius = b[i].r, .material = b[i].mat});
}

/* ---------------------------------------------------------------- Scatter */

#define SCATTER_FLY    1.0f     /* s bursting out, bouncing, rolling */
#define SCATTER_DT     (1.0f / 120.0f)
#define SCATTER_G      9.8f
#define SCATTER_BOUNCE 0.45f    /* vertical speed kept per bounce */
#define SCATTER_SKID   0.7f     /* horizontal speed kept per bounce */
#define SCATTER_ROLL   2.5f     /* 1/s, rolling to a stop */

static float hash01(unsigned *st) {
    *st = *st * 1664525u + 1013904223u;
    return (float)(*st >> 8) / 16777216.0f;
}

/* Where sphere `b` has got to `t` s after the burst. */
static vector fly(const bone *b, float t, vector dir, unsigned seed) {
    unsigned st = seed * 2654435761u + 12345u;
    float push = 2.5f + 3.0f * hash01(&st);
    float side = (hash01(&st) * 2.0f - 1.0f) * 2.5f;
    float back = (hash01(&st) * 2.0f - 1.0f) * 1.0f;
    vector across = {-dir.z, 0, dir.x};
    vector v = vector_add(vector_scale(dir, push + back), vector_scale(across, side));
    v.y = 1.5f + 3.5f * hash01(&st);
    vector p = b->p;
    for (float s = 0.0f; s < t; s += SCATTER_DT) {
        v.y -= SCATTER_G * SCATTER_DT;
        p = vector_add(p, vector_scale(v, SCATTER_DT));
        if (p.y < b->r) {
            p.y = b->r;
            if (v.y < 0.0f) {
                v.y = -v.y * SCATTER_BOUNCE;
                v.x *= SCATTER_SKID;
                v.z *= SCATTER_SKID;
                if (v.y < 0.4f) v.y = 0.0f;
            }
        }
        if (p.y <= b->r + 1e-3f && v.y == 0.0f) {
            float k = fmaxf(0.0f, 1.0f - SCATTER_ROLL * SCATTER_DT);
            v.x *= k;
            v.z *= k;
        }
    }
    return p;
}

void figure_add_scattered(scene *s, const figure_pose *p, const figure_kit *kit, int chest_material,
                          float x, float z, float heading, float hx, float hz, float hheading,
                          float t, float back, vector dir, unsigned seed) {
    bone burst[MAX_SPHERES], b[MAX_SPHERES];
    world_bones(burst, p, kit, chest_material, hx, hz, hheading);
    int n = world_bones(b, p, kit, chest_material, x, z, heading);
    back = back <= 0.0f ? 0.0f : back >= 1.0f ? 1.0f : back * back * (3.0f - 2.0f * back);
    for (int i = 0; i < n; i++) {
        vector at = fly(&burst[i], fminf(t, SCATTER_FLY), dir, seed * 31u + (unsigned)i);
        /* Home again: a hop back up into place. */
        vector home = b[i].p;
        vector q = vector_add(at, vector_scale(vector_sub(home, at), back));
        q.y += 2.4f * back * (1.0f - back);
        scene_add_sphere(s, (scene_sphere){.center = q, .radius = b[i].r, .material = b[i].mat});
    }
}
