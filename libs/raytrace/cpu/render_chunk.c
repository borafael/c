#include "render_chunk.h"
#include "renderer.h"
#include "sphere.h"
#include "plane.h"
#include "disc.h"
#include "cylinder.h"
#include "cone.h"
#include "torus.h"
#include "triangle.h"
#include "box.h"
#include "sprite.h"
#include "heightfield.h"
#include "mesh.h"
#include "geodesic.h"
#include "scene_bvh.h"
#include <math.h>
#include <float.h>
#include <stddef.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static inline void tangent_basis(vector n, vector *t, vector *b) {
    vector up = (fabsf(n.y) < 0.999f) ? (vector){0,1,0} : (vector){1,0,0};
    *t = vector_normalize(vector_cross(up, n));
    *b = vector_cross(n, *t);
}

static inline void uv_sphere(vector hp, vector center, float *u, float *v) {
    vector n = vector_normalize(vector_sub(hp, center));
    *u = atan2f(n.z, n.x) / (2.0f * (float)M_PI) + 0.5f;
    float ny = n.y < -1.0f ? -1.0f : (n.y > 1.0f ? 1.0f : n.y);
    *v = acosf(ny) / (float)M_PI;
}

static inline void uv_planar(vector hp, vector anchor, vector normal,
                             float *u, float *v) {
    vector t, b;
    tangent_basis(normal, &t, &b);
    vector d = vector_sub(hp, anchor);
    *u = vector_dot(d, t);
    *v = vector_dot(d, b);
}

static inline void uv_cylinder(vector hp, const scene_cylinder *cyl,
                               float *u, float *v) {
    vector axis = vector_normalize(cyl->axis);
    vector ohp = vector_sub(hp, cyl->center);
    float h = vector_dot(ohp, axis);
    vector radial = vector_sub(ohp, vector_scale(axis, h));
    vector tan_a, tan_b;
    tangent_basis(axis, &tan_a, &tan_b);
    float x = vector_dot(radial, tan_a);
    float z = vector_dot(radial, tan_b);
    *u = atan2f(z, x) / (2.0f * (float)M_PI) + 0.5f;
    *v = (h + cyl->half_height) / (2.0f * cyl->half_height);
}

static inline void uv_cone(vector hp, const scene_cone *cone,
                           float *u, float *v) {
    vector cp = vector_sub(hp, cone->apex);
    float h = vector_dot(cp, cone->axis);
    vector radial = vector_sub(cp, vector_scale(cone->axis, h));
    vector tan_a, tan_b;
    tangent_basis(cone->axis, &tan_a, &tan_b);
    float x = vector_dot(radial, tan_a);
    float z = vector_dot(radial, tan_b);
    *u = atan2f(z, x) / (2.0f * (float)M_PI) + 0.5f;
    *v = (cone->height > 0.0f) ? (h / cone->height) : 0.0f;
}

static inline void uv_torus(vector hp, const scene_torus *torus,
                            float *u, float *v) {
    vector cp = vector_sub(hp, torus->center);
    float ax = vector_dot(cp, torus->axis);
    vector radial = vector_sub(cp, vector_scale(torus->axis, ax));
    vector tan_a, tan_b;
    tangent_basis(torus->axis, &tan_a, &tan_b);
    float x = vector_dot(radial, tan_a);
    float z = vector_dot(radial, tan_b);
    /* u: angle around the central axis. v: angle around the tube. */
    *u = atan2f(z, x) / (2.0f * (float)M_PI) + 0.5f;
    float radial_len = sqrtf(x*x + z*z);
    *v = atan2f(ax, radial_len - torus->major_radius)
         / (2.0f * (float)M_PI) + 0.5f;
}

/* Procedural-noise helpers (must match the GLSL versions in
 * libs/raytrace/opengl/renderer.c for backend parity). */

static inline uint32_t noise_hash(int x, int y, int z) {
    uint32_t n = ((uint32_t)x * 73856093U)
               ^ ((uint32_t)y * 19349663U)
               ^ ((uint32_t)z * 83492791U);
    n *= 2654435761U;
    n ^= n >> 13;
    n *= 2654435761U;
    return n;
}

static inline float noise_rand(int x, int y, int z) {
    return (float)(noise_hash(x, y, z) & 0xFFFFFFU) / 16777216.0f;
}

static inline float noise_smooth(float t) {
    return t * t * (3.0f - 2.0f * t);
}

static inline float noise_lerp(float a, float b, float t) {
    return a + (b - a) * t;
}

static inline float noise_smoothstep(float e0, float e1, float x) {
    float t = (x - e0) / (e1 - e0);
    if (t < 0.0f) t = 0.0f; else if (t > 1.0f) t = 1.0f;
    return t * t * (3.0f - 2.0f * t);
}

static float noise3d(vector p) {
    int ix = (int)floorf(p.x);
    int iy = (int)floorf(p.y);
    int iz = (int)floorf(p.z);
    float fx = p.x - (float)ix;
    float fy = p.y - (float)iy;
    float fz = p.z - (float)iz;
    float u = noise_smooth(fx);
    float v = noise_smooth(fy);
    float w = noise_smooth(fz);

    float n000 = noise_rand(ix,     iy,     iz);
    float n100 = noise_rand(ix + 1, iy,     iz);
    float n010 = noise_rand(ix,     iy + 1, iz);
    float n110 = noise_rand(ix + 1, iy + 1, iz);
    float n001 = noise_rand(ix,     iy,     iz + 1);
    float n101 = noise_rand(ix + 1, iy,     iz + 1);
    float n011 = noise_rand(ix,     iy + 1, iz + 1);
    float n111 = noise_rand(ix + 1, iy + 1, iz + 1);

    float nx00 = noise_lerp(n000, n100, u);
    float nx10 = noise_lerp(n010, n110, u);
    float nx01 = noise_lerp(n001, n101, u);
    float nx11 = noise_lerp(n011, n111, u);
    float nxy0 = noise_lerp(nx00, nx10, v);
    float nxy1 = noise_lerp(nx01, nx11, v);
    return noise_lerp(nxy0, nxy1, w);
}

static void voronoi3d(vector p, float *f1_out, float *f2_out) {
    int bx = (int)floorf(p.x);
    int by = (int)floorf(p.y);
    int bz = (int)floorf(p.z);
    float f1 = 1e20f, f2 = 1e20f;
    for (int dz = -1; dz <= 1; dz++) {
        for (int dy = -1; dy <= 1; dy++) {
            for (int dx = -1; dx <= 1; dx++) {
                int cx = bx + dx, cy = by + dy, cz = bz + dz;
                float ox = (float)cx + noise_rand(cx,        cy,        cz);
                float oy = (float)cy + noise_rand(cx + 1013, cy + 1013, cz + 1013);
                float oz = (float)cz + noise_rand(cx + 2027, cy + 2027, cz + 2027);
                float rx = ox - p.x, ry = oy - p.y, rz = oz - p.z;
                float d = sqrtf(rx*rx + ry*ry + rz*rz);
                if (d < f1)      { f2 = f1; f1 = d; }
                else if (d < f2) { f2 = d; }
            }
        }
    }
    *f1_out = f1;
    *f2_out = f2;
}

static float turbulence(vector p, int octaves) {
    float total = 0.0f;
    float amp = 1.0f;
    float sum = 0.0f;
    for (int i = 0; i < octaves; i++) {
        float f = (float)(1 << i);
        vector sp = { p.x * f, p.y * f, p.z * f };
        total += amp * noise3d(sp);
        sum += amp;
        amp *= 0.5f;
    }
    return total / sum;
}

static inline scene_color color_lerp(scene_color a, scene_color b, float t) {
    if (t < 0.0f) t = 0.0f; else if (t > 1.0f) t = 1.0f;
    scene_color c;
    c.r = (uint8_t)((float)a.r + ((float)b.r - (float)a.r) * t);
    c.g = (uint8_t)((float)a.g + ((float)b.g - (float)a.g) * t);
    c.b = (uint8_t)((float)a.b + ((float)b.b - (float)a.b) * t);
    return c;
}

static inline scene_color material_sample(const scene_material *m,
                                       const scene_texture *textures,
                                       vector p, float u, float v) {
    /* Procedural textures sample the hit point. Transform from world to
     * object space so textures follow the primitive's position/rotation.
     * world_to_obj = identity (default) → world-space texturing (backward
     * compatible). Image textures use (u,v) and are unaffected. */
    if (m->tex.kind != SCENE_TEX_NONE &&
        m->tex.kind != SCENE_TEX_IMAGE) {
        p = mat4_transform_point(m->world_to_obj, p);
    }
    if (m->tex.kind == SCENE_TEX_CHECKER) {
        float s = m->tex.scale > 0.0f ? m->tex.scale : 1.0f;
        /* Bias by a tiny epsilon so that tile boundaries (especially hits
         * on an axis-aligned plane where one coordinate is algebraically
         * zero) don't flip parity from float rounding noise. */
        const float eps = 1e-4f;
        int ix = (int)floorf(p.x / s + eps);
        int iy = (int)floorf(p.y / s + eps);
        int iz = (int)floorf(p.z / s + eps);
        return ((ix + iy + iz) & 1) ? m->tex.color2 : m->albedo;
    }
    if (m->tex.kind == SCENE_TEX_IMAGE && m->tex.index >= 0) {
        const scene_texture *t = &textures[m->tex.index];
        float s = m->tex.scale > 0.0f ? m->tex.scale : 1.0f;
        float uu = u / s; uu -= floorf(uu);
        float vv = v / s; vv -= floorf(vv);
        int ix = (int)(uu * (float)t->width);
        int iy = (int)(vv * (float)t->height);
        if (ix < 0) ix = 0; else if (ix >= t->width)  ix = t->width  - 1;
        if (iy < 0) iy = 0; else if (iy >= t->height) iy = t->height - 1;
        uint32_t pixel = t->pixels[iy * t->width + ix];
        scene_color c;
        c.r = (pixel >> 16) & 0xFF;
        c.g = (pixel >>  8) & 0xFF;
        c.b =  pixel        & 0xFF;
        return c;
    }
    if (m->tex.kind == SCENE_TEX_GRADIENT) {
        float s = m->tex.scale > 0.0f ? m->tex.scale : 1.0f;
        float t = p.y / s;
        return color_lerp(m->albedo, m->tex.color2, t);
    }
    if (m->tex.kind == SCENE_TEX_NOISE) {
        float s = m->tex.scale > 0.0f ? m->tex.scale : 1.0f;
        vector np = { p.x / s, p.y / s, p.z / s };
        float t = noise3d(np);
        return color_lerp(m->albedo, m->tex.color2, t);
    }
    if (m->tex.kind == SCENE_TEX_WOOD) {
        float s = m->tex.scale > 0.0f ? m->tex.scale : 1.0f;
        vector tp = { p.x * 0.5f, p.y * 0.5f, p.z * 0.5f };
        float turb = turbulence(tp, 4) * 0.8f;
        float r = sqrtf(p.x * p.x + p.z * p.z) / s;
        float rings = 0.5f + 0.5f * sinf((r + turb) * 6.2831853f);
        float t = rings * rings; /* sharpen dark/light contrast */
        return color_lerp(m->albedo, m->tex.color2, t);
    }
    if (m->tex.kind == SCENE_TEX_MARBLE) {
        float s = m->tex.scale > 0.0f ? m->tex.scale : 1.0f;
        float turb = turbulence(p, 5) * 5.0f;
        float t = 0.5f + 0.5f * sinf(p.x / s + turb);
        t = t * t * t * t; /* narrow, bright veins */
        return color_lerp(m->albedo, m->tex.color2, t);
    }
    if (m->tex.kind == SCENE_TEX_CELLS) {
        float s = m->tex.scale > 0.0f ? m->tex.scale : 1.0f;
        vector np = { p.x / s, p.y / s, p.z / s };
        float f1, f2;
        voronoi3d(np, &f1, &f2);
        return color_lerp(m->albedo, m->tex.color2, f1);
    }
    if (m->tex.kind == SCENE_TEX_CRACKS) {
        float s = m->tex.scale > 0.0f ? m->tex.scale : 1.0f;
        vector np = { p.x / s, p.y / s, p.z / s };
        float f1, f2;
        voronoi3d(np, &f1, &f2);
        float edge = f2 - f1;
        float e = edge / 0.12f;
        if (e < 0.0f) e = 0.0f; else if (e > 1.0f) e = 1.0f;
        float t = 1.0f - e * e * (3.0f - 2.0f * e); /* 0 inside, 1 at edge */
        return color_lerp(m->albedo, m->tex.color2, t);
    }
    if (m->tex.kind == SCENE_TEX_STRIPES) {
        float s = m->tex.scale > 0.0f ? m->tex.scale : 1.0f;
        int ix = (int)floorf(p.x / s + 1e-4f);
        float t = (ix & 1) ? 1.0f : 0.0f;
        return color_lerp(m->albedo, m->tex.color2, t);
    }
    if (m->tex.kind == SCENE_TEX_DOTS) {
        float s = m->tex.scale > 0.0f ? m->tex.scale : 1.0f;
        float ux = p.x / s; float uz = p.z / s;
        float lx = ux - floorf(ux) - 0.5f;
        float lz = uz - floorf(uz) - 0.5f;
        float d = sqrtf(lx * lx + lz * lz);
        float t = 1.0f - noise_smoothstep(0.26f, 0.30f, d);
        return color_lerp(m->albedo, m->tex.color2, t);
    }
    if (m->tex.kind == SCENE_TEX_BRICKS) {
        float s = m->tex.scale > 0.0f ? m->tex.scale : 1.0f;
        float bz = p.z / s;
        int row = (int)floorf(bz);
        float offset = (row & 1) ? 0.5f : 0.0f;
        float bx = p.x / (2.0f * s) + offset;
        float lx = bx - floorf(bx);
        float lz = bz - floorf(bz);
        float mortar = 0.04f;
        int in_mortar = (lx < mortar) || (lx > 1.0f - mortar)
                     || (lz < mortar) || (lz > 1.0f - mortar);
        float t = in_mortar ? 1.0f : 0.0f;
        return color_lerp(m->albedo, m->tex.color2, t);
    }
    if (m->tex.kind == SCENE_TEX_CLOUDS) {
        float s = m->tex.scale > 0.0f ? m->tex.scale : 1.0f;
        vector np = { p.x / s, p.y / s, p.z / s };
        float t = turbulence(np, 4);
        t = noise_smoothstep(0.40f, 0.70f, t);
        return color_lerp(m->albedo, m->tex.color2, t);
    }
    if (m->tex.kind == SCENE_TEX_SPOTS) {
        float s = m->tex.scale > 0.0f ? m->tex.scale : 1.0f;
        vector np = { p.x / s, p.y / s, p.z / s };
        float n = noise3d(np);
        float t = noise_smoothstep(0.55f, 0.60f, n);
        return color_lerp(m->albedo, m->tex.color2, t);
    }
    return m->albedo;
}

scene_color rt_material_color(const scene_material *m, const scene_texture *textures,
                              vector p, float u, float v) {
    return material_sample(m, textures, p, u, v);
}

#define RT_MAX_BOUNCES 4
#define RT_REFLECT_EPSILON 1e-4f

/* G-buffer object-id encoding. The high byte is the primitive kind, the
 * low 24 bits are the per-kind array index. RT_OBJ_KIND_* constants
 * live in renderer.h so post-process callers can filter by kind. The
 * encoding macro stays here — it's a renderer-internal detail. */
#define RT_OBJ_ID(kind, index) \
    (((uint32_t)(kind) << 24) | ((uint32_t)(index) & 0x00FFFFFFu))

typedef struct {
    int hit;
    vector point;
    vector normal;
    vector entry_center;  /* primitive's anchor for portal entry-frame math
                           * (e.g. disc.center). Only meaningful when
                           * portal_index >= 0; otherwise ignored. */
    vector entry_normal;  /* primitive's AUTHORED normal — not flipped to
                           * face the camera the way `normal` is. Used as
                           * the portal entry frame's normal so that
                           * back-side hits naturally produce back-side
                           * exits. Only meaningful when portal_index >= 0. */
    float  entry_u, entry_v;  /* normalized parametric coords of the hit
                               * on the entry primitive, range [-1, 1]
                               * centered. Disc: offset / radius. Sphere:
                               * (phi/PI, 2*theta/PI - 1). Used by PARAMETRIC
                               * portals to look up the matching point on the
                               * partner. Only meaningful when portal_index
                               * >= 0 and the entry primitive populates it. */
    scene_color albedo;
    float reflectivity;
    int unlit;
    int no_shadow;      /* material.no_shadow: doesn't block shadow rays */
    int portal_index;   /* -1 = not a portal; >= 0 indexes scene->portals */
    float distance;     /* closest_t at the primary hit; valid iff hit == 1 */
    uint32_t object_id; /* RT_OBJ_ID(kind, index); 0 on miss */
} hit_info;

/* Forward portal map P_AB(p) as a mat4: decomposes (p - entry.center)
 * in entry's tangent basis, flips the normal-axis component, and
 * recomposes in exit's tangent basis around exit.center.
 *
 *   M_linear = xtu_exit * etu_entry^T + xtv_exit * etv_entry^T
 *            - n_exit  * n_entry^T
 *   T        = exit.center - M_linear * entry.center
 *
 * Used by the mesh portal-traversal path: passing P_BA = forward(exit,
 * entry) as `world_inv` to rt_intersect_mesh pre-transforms the world
 * ray into the original mesh's frame, so the existing BVH traversal
 * intersects against unmodified vertex data — no per-frame vertex copy
 * needed. */
static inline mat4 build_portal_forward_map(const scene_disc *entry,
                                             const scene_disc *exit) {
    vector etu_e, etv_e;
    tangent_basis(entry->normal, &etu_e, &etv_e);
    vector xtu_x, xtv_x;
    tangent_basis(exit->normal, &xtu_x, &xtv_x);

    mat4 P = {0};
    P.m[15] = 1.0f;

    /* Linear part by row-col, expressed as outer-product sum. */
    P.m[ 0] = xtu_x.x * etu_e.x + xtv_x.x * etv_e.x - exit->normal.x * entry->normal.x;
    P.m[ 1] = xtu_x.x * etu_e.y + xtv_x.x * etv_e.y - exit->normal.x * entry->normal.y;
    P.m[ 2] = xtu_x.x * etu_e.z + xtv_x.x * etv_e.z - exit->normal.x * entry->normal.z;
    P.m[ 4] = xtu_x.y * etu_e.x + xtv_x.y * etv_e.x - exit->normal.y * entry->normal.x;
    P.m[ 5] = xtu_x.y * etu_e.y + xtv_x.y * etv_e.y - exit->normal.y * entry->normal.y;
    P.m[ 6] = xtu_x.y * etu_e.z + xtv_x.y * etv_e.z - exit->normal.y * entry->normal.z;
    P.m[ 8] = xtu_x.z * etu_e.x + xtv_x.z * etv_e.x - exit->normal.z * entry->normal.x;
    P.m[ 9] = xtu_x.z * etu_e.y + xtv_x.z * etv_e.y - exit->normal.z * entry->normal.y;
    P.m[10] = xtu_x.z * etu_e.z + xtv_x.z * etv_e.z - exit->normal.z * entry->normal.z;

    /* Translation: exit.center - M_linear * entry.center. */
    vector m_ec = mat4_transform_dir(P, entry->center);
    P.m[ 3] = exit->center.x - m_ec.x;
    P.m[ 7] = exit->center.y - m_ec.y;
    P.m[11] = exit->center.z - m_ec.z;
    return P;
}

/* Given an entry disc that carries a paired-rigid disc->disc portal,
 * return the partner (exit) disc. NULL on any kind of misauthored
 * scene — caller should treat as "no virtual copy for this slot." */
static inline const scene_disc *partner_disc_for_entry(
    const scene *sc, const scene_disc *entry_disc) {
    int mat_idx = entry_disc->material;
    if (mat_idx < 0 || mat_idx >= sc->material_count) return NULL;
    int portal_idx = sc->materials[mat_idx].portal_index;
    if (portal_idx < 0 || portal_idx >= sc->portal_count) return NULL;
    const scene_portal *pp = &sc->portals[portal_idx];
    if (pp->kind != SCENE_PORTAL_PAIRED_RIGID) return NULL;
    if (pp->partner_kind != SCENE_PRIM_DISC) return NULL;
    if (pp->partner_index < 0 ||
        pp->partner_index >= sc->disc_count) return NULL;
    return &sc->discs[pp->partner_index];
}

/* Same idea for sphere portals: entry sphere → paired-rigid partner
 * sphere, or NULL on a misauthored slot. */
static inline const scene_sphere *partner_sphere_for_entry(
    const scene *sc, const scene_sphere *entry_sphere) {
    int mat_idx = entry_sphere->material;
    if (mat_idx < 0 || mat_idx >= sc->material_count) return NULL;
    int portal_idx = sc->materials[mat_idx].portal_index;
    if (portal_idx < 0 || portal_idx >= sc->portal_count) return NULL;
    const scene_portal *pp = &sc->portals[portal_idx];
    if (pp->kind != SCENE_PORTAL_PAIRED_RIGID) return NULL;
    if (pp->partner_kind != SCENE_PRIM_SPHERE) return NULL;
    if (pp->partner_index < 0 ||
        pp->partner_index >= sc->sphere_count) return NULL;
    return &sc->spheres[pp->partner_index];
}

/* Step-5 de-dup: returns 1 if `hp_original` (the point on the original
 * object that corresponds to a hit on a virtual copy) is claimed by THIS
 * virtual slot, 0 if it belongs to a higher-priority slot instead.
 *
 * Slot priority is just the array index — slot 0 wins ties over slot 1,
 * disc slots always win over sphere slots. The check: hp_original must
 * be in front of every disc slot in [0, disc_limit) and outside every
 * sphere slot in [0, sphere_limit). For a disc virtual at slot p call
 * with (disc_limit = p, sphere_limit = 0); for a sphere virtual at slot p
 * call with (disc_limit = SCENE_MAX_PORTAL_TRAVERSALS, sphere_limit = p).
 *
 * Without this check, a region of the object that's behind multiple
 * portals appears at all of their partners (the step-2 / step-4
 * double-count). With the check, each region of the object lives at
 * exactly one partner. */
static inline int hit_claimed_by_virtual(
    const scene *sc, vector hp_original,
    const int *disc_slots, int disc_limit,
    const int *sphere_slots, int sphere_limit) {
    for (int i = 0; i < disc_limit; i++) {
        int trav = disc_slots[i] - 1;
        if (trav < 0 || trav >= sc->disc_count) continue;
        const scene_disc *d = &sc->discs[trav];
        if (vector_dot(vector_sub(hp_original, d->center),
                        d->normal) < 0.0f)
            return 0;   /* "behind" a higher-priority disc — that one owns it */
    }
    for (int i = 0; i < sphere_limit; i++) {
        int trav = sphere_slots[i] - 1;
        if (trav < 0 || trav >= sc->sphere_count) continue;
        const scene_sphere *s = &sc->spheres[trav];
        vector to = vector_sub(hp_original, s->center);
        if (vector_dot(to, to) < s->radius * s->radius)
            return 0;   /* "inside" a higher-priority sphere — that one owns it */
    }
    return 1;
}

/* Sphere portal virtual-center map: rigid-translation approximation of
 * the true radial-inversion + antipodal map.
 *
 *   dir     = (C - A.center) / |C - A.center|
 *   vcenter = B.center + (|C - A.center| - A.radius - B.radius) * dir
 *
 * Sends A's surface to B's antipodal surface, smoothly transitions
 * through the in/out crossing. The formula is only valid for r_C ≤
 * R_A + R_B — beyond that, vcenter crosses to the FAR side of B where
 * the "outside B" clip stops catching it (it'd render wrongly as a
 * floating ghost). The threshold is exactly where vcenter coincides
 * with B.center; past it we don't physically have a virtual to render.
 *
 * Returns 0 if the object is AT A's center (direction undefined) or
 * beyond the valid range; caller should skip the virtual. */
static inline int sphere_portal_virtual_center(
    vector C, const scene_sphere *entry, const scene_sphere *exit_sph,
    vector *out_vcenter) {
    vector to_C = vector_sub(C, entry->center);
    float  r_C  = vector_magnitude(to_C);
    if (r_C < 1e-6f) return 0;                                  /* singular */
    if (r_C > entry->radius + exit_sph->radius) return 0;       /* out of range */
    vector dir  = vector_scale(to_C, 1.0f / r_C);
    float  depth = r_C - entry->radius - exit_sph->radius;
    *out_vcenter = vector_add(exit_sph->center, vector_scale(dir, depth));
    return 1;
}

/* Fill a hit_info from a sphere intersection. Shared between the "normal"
 * sphere hit and the portal-traversal "virtual copy" hit — both have the
 * same fill logic, only the sphere data differs (the virtual copy passes
 * a sphere with a transformed center). `sphere_idx` is the index into
 * scene->spheres of the ORIGINAL sphere for object_id continuity (the
 * virtual copy shares the original's id so the G-buffer doesn't see a
 * seam). */
static inline void fill_sphere_hit(hit_info *h, const scene *sc,
                                    const scene_sphere *sph, int sphere_idx,
                                    vector hp, float t) {
    h->point  = hp;
    h->normal = rt_normal_sphere(hp, sph);
    float u, v;
    uv_sphere(hp, sph->center, &u, &v);
    const scene_material *m = &sc->materials[sph->material];
    h->albedo       = material_sample(m, sc->textures, hp, u, v);
    h->reflectivity = m->reflectivity;
    h->unlit        = m->unlit;
    h->no_shadow    = m->no_shadow;
    h->portal_index = m->portal_index;
    h->entry_center = sph->center;
    h->entry_normal = h->normal;
    {
        vector dA = h->normal;
        float ny = dA.y; if (ny < -1.0f) ny = -1.0f; if (ny > 1.0f) ny = 1.0f;
        float theta = acosf(ny);
        float phi   = atan2f(dA.z, dA.x);
        h->entry_u = phi   / (float)M_PI;
        h->entry_v = 2.0f * theta / (float)M_PI - 1.0f;
    }
    h->hit       = 1;
    h->distance  = t;
    h->object_id = RT_OBJ_ID(RT_OBJ_KIND_SPHERE, sphere_idx);
}

/* ---------------------------------------------------------------------
 * Per-primitive hit fills. Shared by the linear loops in closest_hit and
 * by the deferred fill of the scene-BVH winner, so both paths produce
 * byte-identical hit_info.
 * ------------------------------------------------------------------- */

static inline void fill_disc_hit(hit_info *h, const scene *sc, int i,
                                 vector ro, vector rd, float t) {
    const scene_disc *d = &sc->discs[i];
    vector hp = vector_add(ro, vector_scale(rd, t));
    h->point = hp;
    vector authored_n = rt_normal_disc(d);
    h->normal = authored_n;
    /* Discs are double-sided: flip the authored normal to face
     * the camera so the back side shades and reflects. */
    if (vector_dot(h->normal, rd) > 0.0f)
        h->normal = vector_scale(h->normal, -1.0f);
    float u, v;
    uv_planar(hp, d->center, h->normal, &u, &v);
    const scene_material *m = &sc->materials[d->material];
    h->albedo = material_sample(m, sc->textures, hp, u, v);
    h->reflectivity = m->reflectivity;
    h->unlit = m->unlit;
    h->no_shadow = m->no_shadow;
    h->portal_index = m->portal_index;
    h->entry_center = d->center;
    h->entry_normal = authored_n;
    {
        /* Normalized portal UV: project (hit - center) onto the
         * disc's tangent basis, divide by radius. Range [-1, 1]
         * within the disc; matches the convention used by
         * inverse_disc() in the PARAMETRIC dispatch. */
        vector etu, etv;
        tangent_basis(authored_n, &etu, &etv);
        vector offset = vector_sub(hp, d->center);
        float r = d->radius > 0.0f ? d->radius : 1.0f;
        h->entry_u = vector_dot(offset, etu) / r;
        h->entry_v = vector_dot(offset, etv) / r;
    }
    h->hit = 1;
    h->distance = t;
    h->object_id = RT_OBJ_ID(RT_OBJ_KIND_DISC, i);
}

static inline void fill_cylinder_hit(hit_info *h, const scene *sc, int i,
                                     vector ro, vector rd, float t) {
    const scene_cylinder *c = &sc->cylinders[i];
    vector hp = vector_add(ro, vector_scale(rd, t));
    h->point = hp;
    h->normal = rt_normal_cylinder(hp, c);
    /* Two-sided so inside-view (camera enclosed by the cylinder)
     * shades and reflects against the inner wall — matches the
     * disc convention above. Without this, racer-style tunnels
     * built from cylinders go pitch-black inside. */
    if (vector_dot(h->normal, rd) > 0.0f)
        h->normal = vector_scale(h->normal, -1.0f);
    float u, v;
    uv_cylinder(hp, c, &u, &v);
    const scene_material *m = &sc->materials[c->material];
    h->albedo = material_sample(m, sc->textures, hp, u, v);
    h->reflectivity = m->reflectivity;
    h->unlit = m->unlit;
    h->no_shadow = m->no_shadow;
    h->portal_index = m->portal_index;
    h->hit = 1;
    h->distance = t;
    h->object_id = RT_OBJ_ID(RT_OBJ_KIND_CYLINDER, i);
}

static inline void fill_cone_hit(hit_info *h, const scene *sc, int i,
                                 vector ro, vector rd, float t) {
    const scene_cone *c = &sc->cones[i];
    vector hp = vector_add(ro, vector_scale(rd, t));
    h->point = hp;
    h->normal = rt_normal_cone(hp, c);
    float u, v;
    uv_cone(hp, c, &u, &v);
    const scene_material *m = &sc->materials[c->material];
    h->albedo = material_sample(m, sc->textures, hp, u, v);
    h->reflectivity = m->reflectivity;
    h->unlit = m->unlit;
    h->no_shadow = m->no_shadow;
    h->portal_index = m->portal_index;
    h->hit = 1;
    h->distance = t;
    h->object_id = RT_OBJ_ID(RT_OBJ_KIND_CONE, i);
}

static inline void fill_torus_hit(hit_info *h, const scene *sc, int i,
                                  vector ro, vector rd, float t) {
    const scene_torus *tr = &sc->toruses[i];
    vector hp = vector_add(ro, vector_scale(rd, t));
    h->point = hp;
    h->normal = rt_normal_torus(hp, tr);
    float u, v;
    uv_torus(hp, tr, &u, &v);
    const scene_material *m = &sc->materials[tr->material];
    h->albedo = material_sample(m, sc->textures, hp, u, v);
    h->reflectivity = m->reflectivity;
    h->unlit = m->unlit;
    h->no_shadow = m->no_shadow;
    h->portal_index = m->portal_index;
    h->hit = 1;
    h->distance = t;
    h->object_id = RT_OBJ_ID(RT_OBJ_KIND_TORUS, i);
}

static inline void fill_triangle_hit(hit_info *h, const scene *sc, int i,
                                     vector ro, vector rd, float t) {
    const scene_triangle *tri = &sc->triangles[i];
    vector hp = vector_add(ro, vector_scale(rd, t));
    h->point = hp;
    h->normal = rt_normal_triangle(tri);
    /* Scene triangles are double-sided: flip the geometric normal
     * to face the camera so the back side shades and reflects. */
    if (vector_dot(h->normal, rd) > 0.0f)
        h->normal = vector_scale(h->normal, -1.0f);
    float u, v;
    uv_planar(hp, tri->v0, h->normal, &u, &v);
    const scene_material *m = &sc->materials[tri->material];
    h->albedo = material_sample(m, sc->textures, hp, u, v);
    h->reflectivity = m->reflectivity;
    h->unlit = m->unlit;
    h->no_shadow = m->no_shadow;
    h->portal_index = m->portal_index;
    h->hit = 1;
    h->distance = t;
    h->object_id = RT_OBJ_ID(RT_OBJ_KIND_TRIANGLE, i);
}

static inline void fill_box_hit(hit_info *h, const scene *sc, int i,
                                vector ro, vector rd, float t) {
    const scene_box *b = &sc->boxes[i];
    vector hp = vector_add(ro, vector_scale(rd, t));
    h->point = hp;
    h->normal = rt_normal_box(hp, b);
    float u, v;
    rt_box_uv(hp, b, &u, &v);
    const scene_material *m = &sc->materials[b->material];
    h->albedo = material_sample(m, sc->textures, hp, u, v);
    h->reflectivity = m->reflectivity;
    h->unlit = m->unlit;
    h->no_shadow = m->no_shadow;
    h->portal_index = m->portal_index;
    h->hit = 1;
    h->distance = t;
    h->object_id = RT_OBJ_ID(RT_OBJ_KIND_BOX, i);
}

/* ---------------------------------------------------------------------
 * Scene-BVH traversal.
 *
 * Ties: the linear closest_hit uses strict `<`, so on an exact t tie the
 * primitive visited first wins — kind order (sphere, plane, disc,
 * cylinder, cone, torus, triangle, mesh, box, sprite, heightfield), then
 * index. The BVH visits primitives in spatial order instead, so every
 * comparison against a BVH candidate breaks t ties with that same
 * (rank, index) key. Output therefore matches the linear path exactly.
 * ------------------------------------------------------------------- */

static const uint8_t SBVH_RANK[12] = {
    [RT_OBJ_KIND_SPHERE] = 0,   [RT_OBJ_KIND_PLANE] = 1,
    [RT_OBJ_KIND_DISC] = 2,     [RT_OBJ_KIND_CYLINDER] = 3,
    [RT_OBJ_KIND_CONE] = 4,     [RT_OBJ_KIND_TORUS] = 5,
    [RT_OBJ_KIND_TRIANGLE] = 6, [RT_OBJ_KIND_MESH] = 7,
    [RT_OBJ_KIND_BOX] = 8,      [RT_OBJ_KIND_SPRITE] = 9,
    [RT_OBJ_KIND_HEIGHTFIELD] = 10,
};

static inline uint32_t sbvh_order_key(int kind, int index) {
    return ((uint32_t)SBVH_RANK[kind] << 24) | ((uint32_t)index & 0x00FFFFFFu);
}

static inline float sbvh_intersect(const scene *sc, uint32_t ref,
                                   vector ro, vector rd) {
    int i = RT_SBVH_INDEX(ref);
    switch (RT_SBVH_KIND(ref)) {
    case RT_OBJ_KIND_SPHERE:   return rt_intersect_sphere(ro, rd, &sc->spheres[i]);
    case RT_OBJ_KIND_DISC:     return rt_intersect_disc(ro, rd, &sc->discs[i]);
    case RT_OBJ_KIND_CYLINDER: return rt_intersect_cylinder(ro, rd, &sc->cylinders[i]);
    case RT_OBJ_KIND_CONE:     return rt_intersect_cone(ro, rd, &sc->cones[i]);
    case RT_OBJ_KIND_TORUS:    return rt_intersect_torus(ro, rd, &sc->toruses[i]);
    case RT_OBJ_KIND_TRIANGLE: return rt_intersect_triangle(ro, rd, &sc->triangles[i]);
    case RT_OBJ_KIND_BOX:      return rt_intersect_box(ro, rd, &sc->boxes[i]);
    default:                   return -1.0f;
    }
}

/* Nearest BVH primitive along the ray. Returns 1 and sets *t_out / *ref_out
 * on a hit. Nearer child first; any node entered beyond the best t so far
 * is skipped (ties still visited, so the tie-break above sees them). */
static int sbvh_closest(const rt_scene_bvh *b, const scene *sc,
                        vector ro, vector rd, float *t_out, uint32_t *ref_out) {
    if (b->prim_count == 0) return 0;
    vector inv = {1.0f / rd.x, 1.0f / rd.y, 1.0f / rd.z};

    struct { int node; float t; } stack[128];
    int sp = 0;
    float te;
    if (!rt_bvh_ray_aabb(ro, inv, b->nodes[0].aabb_min, b->nodes[0].aabb_max, &te))
        return 0;
    stack[sp].node = 0; stack[sp].t = te; sp++;

    int found = 0;
    float best = FLT_MAX;
    uint32_t best_ref = 0, best_key = 0xFFFFFFFFu;

    while (sp > 0) {
        sp--;
        if (stack[sp].t > best) continue;
        const rt_bvh_node *n = &b->nodes[stack[sp].node];
        if (n->tri_count > 0) {
            for (int k = n->tri_start; k < n->tri_start + n->tri_count; k++) {
                uint32_t ref = b->prims[k];
                float t = sbvh_intersect(sc, ref, ro, rd);
                if (!(t > 0.0f) || t > best) continue;
                uint32_t key = sbvh_order_key(RT_SBVH_KIND(ref), RT_SBVH_INDEX(ref));
                if (t < best || key < best_key) {
                    best = t; best_ref = ref; best_key = key; found = 1;
                }
            }
            continue;
        }
        int li = stack[sp].node + 1;
        int ri = stack[sp].node + n->second_child_offset;
        float tl, tr;
        int hl = rt_bvh_ray_aabb(ro, inv, b->nodes[li].aabb_min, b->nodes[li].aabb_max, &tl) && tl <= best;
        int hr = rt_bvh_ray_aabb(ro, inv, b->nodes[ri].aabb_min, b->nodes[ri].aabb_max, &tr) && tr <= best;
        if (hl && hr) {
            /* Push the farther child first so the nearer pops next. */
            if (tl <= tr) {
                stack[sp].node = ri; stack[sp].t = tr; sp++;
                stack[sp].node = li; stack[sp].t = tl; sp++;
            } else {
                stack[sp].node = li; stack[sp].t = tl; sp++;
                stack[sp].node = ri; stack[sp].t = tr; sp++;
            }
        } else if (hl) {
            stack[sp].node = li; stack[sp].t = tl; sp++;
        } else if (hr) {
            stack[sp].node = ri; stack[sp].t = tr; sp++;
        }
    }
    if (found) { *t_out = best; *ref_out = best_ref; }
    return found;
}

static inline void fill_sbvh_hit(hit_info *h, const scene *sc, uint32_t ref,
                                 vector ro, vector rd, float t) {
    int i = RT_SBVH_INDEX(ref);
    switch (RT_SBVH_KIND(ref)) {
    case RT_OBJ_KIND_SPHERE:
        fill_sphere_hit(h, sc, &sc->spheres[i], i,
                        vector_add(ro, vector_scale(rd, t)), t);
        break;
    case RT_OBJ_KIND_DISC:     fill_disc_hit(h, sc, i, ro, rd, t); break;
    case RT_OBJ_KIND_CYLINDER: fill_cylinder_hit(h, sc, i, ro, rd, t); break;
    case RT_OBJ_KIND_CONE:     fill_cone_hit(h, sc, i, ro, rd, t); break;
    case RT_OBJ_KIND_TORUS:    fill_torus_hit(h, sc, i, ro, rd, t); break;
    case RT_OBJ_KIND_TRIANGLE: fill_triangle_hit(h, sc, i, ro, rd, t); break;
    case RT_OBJ_KIND_BOX:      fill_box_hit(h, sc, i, ro, rd, t); break;
    default: break;
    }
}

static hit_info closest_hit(vector ro, vector rd, const scene *scene,
                            const rt_scene_bvh *sbvh,
                            const mat4 *mesh_world_inv,
                            vector camera_origin) {
    hit_info h = {0};
    h.portal_index = -1;
    float closest_t = FLT_MAX;

    /* Bounded analytic primitives come from the scene BVH (when one was
     * built): find the nearest first, fill it last — only if no linear
     * primitive below beats it. */
    uint32_t bvh_ref = 0;
    int bvh_found = sbvh ? sbvh_closest(sbvh, scene, ro, rd, &closest_t, &bvh_ref) : 0;
    uint32_t bvh_key = bvh_found
        ? sbvh_order_key(RT_SBVH_KIND(bvh_ref), RT_SBVH_INDEX(bvh_ref)) : 0;

    /* Does a linear primitive's hit at t beat the current closest? Equal t
     * against a still-standing BVH candidate falls back to loop order. */
    #define LIN_BEATS(t, kind, idx)                                         \
        ((t) > 0.0f && ((t) < closest_t ||                                  \
            (bvh_found && (t) == closest_t &&                               \
             sbvh_order_key((kind), (idx)) < bvh_key)))

    for (int i = 0; i < scene->sphere_count; i++) {
        const scene_sphere *sph = &scene->spheres[i];
        if (sbvh && !rt_sbvh_sphere_is_linear(sph)) continue;   /* in the BVH */

        /* Portal-traversal: each non-zero entry in sph->portal_disc1 is
         * a paired-rigid disc portal this sphere is straddling. The
         * renderer:
         *   - Clips the original to the INTERSECTION of every tagged
         *     portal's front half-space (rejects any hit that lies
         *     behind ANY tagged portal).
         *   - Emits one virtual copy at each tagged portal's partner
         *     (clipped to the partner's front half-space).
         * The "behind portal X AND behind portal Y" region is rendered
         * at both X's and Y's virtual copies — double-counted. That's the
         * simple per-portal rule; step 5 (recursive straddling) would
         * de-duplicate. */

        /* --- Original hit, clipped against all tagged portals --- */
        float t = rt_intersect_sphere(ro, rd, sph);
        if (LIN_BEATS(t, RT_OBJ_KIND_SPHERE, i)) {
            vector hp = vector_add(ro, vector_scale(rd, t));
            int keep = 1;
            /* Disc clips: must be in front of every tagged disc. */
            for (int p = 0;
                 p < SCENE_MAX_PORTAL_TRAVERSALS && keep; p++) {
                int trav = sph->portal_disc1[p] - 1;
                if (trav < 0 || trav >= scene->disc_count) continue;
                const scene_disc *d = &scene->discs[trav];
                if (vector_dot(vector_sub(hp, d->center), d->normal) < 0.0f)
                    keep = 0;
            }
            /* Sphere clips: must be OUTSIDE every tagged sphere. */
            for (int p = 0;
                 p < SCENE_MAX_PORTAL_TRAVERSALS && keep; p++) {
                int trav = sph->portal_sphere1[p] - 1;
                if (trav < 0 || trav >= scene->sphere_count) continue;
                const scene_sphere *s = &scene->spheres[trav];
                vector d = vector_sub(hp, s->center);
                if (vector_dot(d, d) < s->radius * s->radius)
                    keep = 0;
            }
            if (keep) {
                closest_t = t;
                bvh_found = 0;
                fill_sphere_hit(&h, scene, sph, i, hp, t);
            }
        }

        /* --- One virtual copy per tagged disc portal --- */
        for (int p = 0; p < SCENE_MAX_PORTAL_TRAVERSALS; p++) {
            int trav = sph->portal_disc1[p] - 1;
            if (trav < 0 || trav >= scene->disc_count) continue;
            const scene_disc *entry_disc = &scene->discs[trav];
            const scene_disc *exit_disc =
                partner_disc_for_entry(scene, entry_disc);
            if (!exit_disc) continue;   /* misauthored slot — skip */

            /* Rigid-disc portal map: tangent components carry across
             * unchanged, normal-axis flips (so "behind entry" becomes
             * "in front of exit"). */
            vector etu_A, etv_A;
            tangent_basis(entry_disc->normal, &etu_A, &etv_A);
            vector off = vector_sub(sph->center, entry_disc->center);
            float ou = vector_dot(off, etu_A);
            float ov = vector_dot(off, etv_A);
            float ow = vector_dot(off, entry_disc->normal);

            vector xtu_B, xtv_B;
            tangent_basis(exit_disc->normal, &xtu_B, &xtv_B);
            vector vcenter = vector_add(exit_disc->center,
                vector_add(
                    vector_add(vector_scale(xtu_B, ou),
                               vector_scale(xtv_B, ov)),
                    vector_scale(exit_disc->normal, -ow)));

            scene_sphere virt = {
                .center   = vcenter,
                .radius   = sph->radius,
                .material = sph->material,
                /* portal_disc1[*] / portal_sphere1[*] all zero — no recursion */
            };
            float tv = rt_intersect_sphere(ro, rd, &virt);
            if (LIN_BEATS(tv, RT_OBJ_KIND_SPHERE, i)) {
                vector hpv = vector_add(ro, vector_scale(rd, tv));
                float depth = vector_dot(vector_sub(hpv, exit_disc->center),
                                          exit_disc->normal);
                if (depth >= 0.0f) {
                    /* Step-5 claim check: inverse-map hpv to the
                     * corresponding world point on the original sphere
                     * and reject if a higher-priority portal owns it. */
                    mat4 P_BA = build_portal_forward_map(exit_disc,
                                                          entry_disc);
                    vector hp_orig = mat4_transform_point(P_BA, hpv);
                    if (hit_claimed_by_virtual(scene, hp_orig,
                            sph->portal_disc1, p,
                            sph->portal_sphere1, 0)) {
                        closest_t = tv;
                        bvh_found = 0;
                        fill_sphere_hit(&h, scene, &virt, i, hpv, tv);
                    }
                }
            }
        }

        /* --- One virtual copy per tagged sphere portal --- */
        for (int p = 0; p < SCENE_MAX_PORTAL_TRAVERSALS; p++) {
            int trav = sph->portal_sphere1[p] - 1;
            if (trav < 0 || trav >= scene->sphere_count) continue;
            const scene_sphere *entry_sph = &scene->spheres[trav];
            const scene_sphere *exit_sph =
                partner_sphere_for_entry(scene, entry_sph);
            if (!exit_sph) continue;

            vector vcenter;
            if (!sphere_portal_virtual_center(sph->center, entry_sph,
                                               exit_sph, &vcenter))
                continue;   /* singular — object at entry center */

            scene_sphere virt = {
                .center   = vcenter,
                .radius   = sph->radius,
                .material = sph->material,
            };
            float tv = rt_intersect_sphere(ro, rd, &virt);
            if (LIN_BEATS(tv, RT_OBJ_KIND_SPHERE, i)) {
                vector hpv = vector_add(ro, vector_scale(rd, tv));
                vector d = vector_sub(hpv, exit_sph->center);
                if (vector_dot(d, d) >= exit_sph->radius * exit_sph->radius) {
                    /* Step-5 claim check: inverse translation. Sphere
                     * portals are lower priority than disc portals, so
                     * we check all disc slots and only earlier sphere
                     * slots. */
                    vector T = vector_sub(vcenter, sph->center);
                    vector hp_orig = vector_sub(hpv, T);
                    if (hit_claimed_by_virtual(scene, hp_orig,
                            sph->portal_disc1,
                            SCENE_MAX_PORTAL_TRAVERSALS,
                            sph->portal_sphere1, p)) {
                        closest_t = tv;
                        bvh_found = 0;
                        fill_sphere_hit(&h, scene, &virt, i, hpv, tv);
                    }
                }
            }
        }
    }

    for (int i = 0; i < scene->plane_count; i++) {
        float t = rt_intersect_plane(ro, rd, &scene->planes[i]);
        if (LIN_BEATS(t, RT_OBJ_KIND_PLANE, i)) {
            closest_t = t;
            bvh_found = 0;
            vector hp = vector_add(ro, vector_scale(rd, t));
            h.point = hp;
            h.normal = rt_normal_plane(&scene->planes[i]);
            float u, v;
            uv_planar(hp, scene->planes[i].point, h.normal, &u, &v);
            const scene_material *m = &scene->materials[scene->planes[i].material];
            h.albedo = material_sample(m, scene->textures, hp, u, v);
            h.reflectivity = m->reflectivity;
            h.unlit = m->unlit;
            h.no_shadow = m->no_shadow;
            h.portal_index = m->portal_index;
            h.hit = 1;
            h.distance = t;
            h.object_id = RT_OBJ_ID(RT_OBJ_KIND_PLANE, i);
        }
    }

    for (int i = 0; i < (sbvh ? 0 : scene->disc_count); i++) {
        float t = rt_intersect_disc(ro, rd, &scene->discs[i]);
        if (t > 0.0f && t < closest_t) {
            closest_t = t;
            fill_disc_hit(&h, scene, i, ro, rd, t);
        }
    }

    for (int i = 0; i < (sbvh ? 0 : scene->cylinder_count); i++) {
        float t = rt_intersect_cylinder(ro, rd, &scene->cylinders[i]);
        if (t > 0.0f && t < closest_t) {
            closest_t = t;
            fill_cylinder_hit(&h, scene, i, ro, rd, t);
        }
    }

    for (int i = 0; i < (sbvh ? 0 : scene->cone_count); i++) {
        float t = rt_intersect_cone(ro, rd, &scene->cones[i]);
        if (t > 0.0f && t < closest_t) {
            closest_t = t;
            fill_cone_hit(&h, scene, i, ro, rd, t);
        }
    }

    for (int i = 0; i < (sbvh ? 0 : scene->torus_count); i++) {
        float t = rt_intersect_torus(ro, rd, &scene->toruses[i]);
        if (t > 0.0f && t < closest_t) {
            closest_t = t;
            fill_torus_hit(&h, scene, i, ro, rd, t);
        }
    }

    for (int i = 0; i < (sbvh ? 0 : scene->triangle_count); i++) {
        float t = rt_intersect_triangle(ro, rd, &scene->triangles[i]);
        if (t > 0.0f && t < closest_t) {
            closest_t = t;
            fill_triangle_hit(&h, scene, i, ro, rd, t);
        }
    }

    for (int i = 0; i < scene->mesh_count; i++) {
        const scene_mesh *mesh = &scene->meshes[i];
        const mat4 *winv = mesh_world_inv ? &mesh_world_inv[i] : NULL;

        /* Helper macro: writes the hit to `h` from a mesh intersection
         * (rt_mesh_hit `mh`, world hit point `hp`). Identical shape to
         * the standalone hit path, just inlined for both the original
         * and each virtual copy. */
        #define MESH_FILL_HIT(mhv, hpv) do {                              \
            h.point  = (hpv);                                             \
            h.normal = (mhv).normal;                                      \
            int _mat_idx = mesh->material_index;                          \
            if (_mat_idx < 0 || _mat_idx >= scene->material_count) {      \
                h.albedo = (scene_color){200, 200, 200};                  \
                h.reflectivity = 0.0f;                                    \
                h.unlit = 0;                                              \
                h.no_shadow = 0;                                          \
                h.portal_index = -1;                                      \
            } else {                                                      \
                const scene_material *_m = &scene->materials[_mat_idx];   \
                h.albedo = material_sample(_m, scene->textures,           \
                                            (hpv), (mhv).u, (mhv).v);     \
                h.reflectivity = _m->reflectivity;                        \
                h.unlit = _m->unlit;                                      \
                h.no_shadow = _m->no_shadow;                              \
                h.portal_index = _m->portal_index;                        \
            }                                                             \
            h.hit = 1;                                                    \
            h.distance = (mhv).t;                                         \
            h.object_id = RT_OBJ_ID(RT_OBJ_KIND_MESH, i);                 \
            bvh_found = 0;                                                \
        } while (0)

        /* --- Original mesh, clipped to all tagged portal half-spaces --- */
        rt_mesh_hit mh;
        if (rt_intersect_mesh(ro, rd, mesh, winv, &mh)) {
            if (LIN_BEATS(mh.t, RT_OBJ_KIND_MESH, i)) {
                vector hp = vector_add(ro, vector_scale(rd, mh.t));
                int keep = 1;
                /* Disc clips. */
                for (int p = 0;
                     p < SCENE_MAX_PORTAL_TRAVERSALS && keep; p++) {
                    int trav = mesh->portal_disc1[p] - 1;
                    if (trav < 0 || trav >= scene->disc_count) continue;
                    const scene_disc *d = &scene->discs[trav];
                    if (vector_dot(vector_sub(hp, d->center),
                                    d->normal) < 0.0f)
                        keep = 0;
                }
                /* Sphere clips: must be OUTSIDE every tagged sphere. */
                for (int p = 0;
                     p < SCENE_MAX_PORTAL_TRAVERSALS && keep; p++) {
                    int trav = mesh->portal_sphere1[p] - 1;
                    if (trav < 0 || trav >= scene->sphere_count) continue;
                    const scene_sphere *s = &scene->spheres[trav];
                    vector d = vector_sub(hp, s->center);
                    if (vector_dot(d, d) < s->radius * s->radius)
                        keep = 0;
                }
                if (keep) {
                    closest_t = mh.t;
                    MESH_FILL_HIT(mh, hp);
                }
            }
        }

        /* --- One virtual copy per tagged disc portal --- */
        for (int p = 0; p < SCENE_MAX_PORTAL_TRAVERSALS; p++) {
            int trav = mesh->portal_disc1[p] - 1;
            if (trav < 0 || trav >= scene->disc_count) continue;
            const scene_disc *entry_disc = &scene->discs[trav];
            const scene_disc *exit_disc =
                partner_disc_for_entry(scene, entry_disc);
            if (!exit_disc) continue;

            /* P_BA = forward(exit, entry): inverse portal map by symmetry.
             * Compose with any existing mesh world-inv so a node-driven
             * mesh's pose is still honored. */
            mat4 P_BA = build_portal_forward_map(exit_disc, entry_disc);
            mat4 virt_winv = winv ? mat4_mul(*winv, P_BA) : P_BA;

            rt_mesh_hit mhv;
            if (rt_intersect_mesh(ro, rd, mesh, &virt_winv, &mhv)) {
                if (LIN_BEATS(mhv.t, RT_OBJ_KIND_MESH, i)) {
                    vector hpv = vector_add(ro, vector_scale(rd, mhv.t));
                    float depth = vector_dot(
                        vector_sub(hpv, exit_disc->center),
                        exit_disc->normal);
                    if (depth >= 0.0f) {
                        /* Step-5 claim check: P_BA(hpv) is the
                         * corresponding world point on the original
                         * mesh. */
                        vector hp_orig =
                            mat4_transform_point(P_BA, hpv);
                        if (hit_claimed_by_virtual(scene, hp_orig,
                                mesh->portal_disc1, p,
                                mesh->portal_sphere1, 0)) {
                            closest_t = mhv.t;
                            MESH_FILL_HIT(mhv, hpv);
                        }
                    }
                }
            }
        }

        /* --- One virtual copy per tagged sphere portal --- */
        for (int p = 0; p < SCENE_MAX_PORTAL_TRAVERSALS; p++) {
            int trav = mesh->portal_sphere1[p] - 1;
            if (trav < 0 || trav >= scene->sphere_count) continue;
            const scene_sphere *entry_sph = &scene->spheres[trav];
            const scene_sphere *exit_sph =
                partner_sphere_for_entry(scene, entry_sph);
            if (!exit_sph) continue;

            /* Sphere portal map is approximated as a rigid translation
             * (the true radial-inversion + antipodal map distorts
             * shape). Use the mesh's bounds center, lifted to world
             * space, as the "object center" feeding the map. */
            vector C_world;
            if (winv) {
                mat4 W = mat4_affine_inverse(*winv);
                C_world = mat4_transform_point(W, mesh->bounds_center);
            } else {
                C_world = mesh->bounds_center;
            }
            vector vcenter;
            if (!sphere_portal_virtual_center(C_world, entry_sph,
                                               exit_sph, &vcenter))
                continue;
            vector delta = vector_sub(vcenter, C_world);

            /* virt_winv = (translate(delta) * W)^-1 = W^-1 * translate(-delta). */
            mat4 T_inv = mat4_translate(
                (vector){-delta.x, -delta.y, -delta.z});
            mat4 virt_winv = winv ? mat4_mul(*winv, T_inv) : T_inv;

            rt_mesh_hit mhv;
            if (rt_intersect_mesh(ro, rd, mesh, &virt_winv, &mhv)) {
                if (LIN_BEATS(mhv.t, RT_OBJ_KIND_MESH, i)) {
                    vector hpv = vector_add(ro, vector_scale(rd, mhv.t));
                    vector d = vector_sub(hpv, exit_sph->center);
                    if (vector_dot(d, d) >=
                        exit_sph->radius * exit_sph->radius) {
                        /* Step-5 claim check: subtract the translation
                         * to get the corresponding world point on the
                         * original mesh. */
                        vector hp_orig = vector_sub(hpv, delta);
                        if (hit_claimed_by_virtual(scene, hp_orig,
                                mesh->portal_disc1,
                                SCENE_MAX_PORTAL_TRAVERSALS,
                                mesh->portal_sphere1, p)) {
                            closest_t = mhv.t;
                            MESH_FILL_HIT(mhv, hpv);
                        }
                    }
                }
            }
        }

        #undef MESH_FILL_HIT
    }

    for (int i = 0; i < (sbvh ? 0 : scene->box_count); i++) {
        float t = rt_intersect_box(ro, rd, &scene->boxes[i]);
        if (t > 0.0f && t < closest_t) {
            closest_t = t;
            fill_box_hit(&h, scene, i, ro, rd, t);
        }
    }

    for (int i = 0; i < scene->sprite_count; i++) {
        vector spr_right, spr_up, spr_normal;
        float t = rt_intersect_sprite(ro, rd, &scene->sprites[i],
                                       camera_origin, &spr_right, &spr_up, &spr_normal);
        if (LIN_BEATS(t, RT_OBJ_KIND_SPRITE, i)) {
            int frame_idx = rt_sprite_select_frame(&scene->sprites[i], camera_origin);
            const scene_frame *frame = &scene->sprites[i].frames[frame_idx];
            vector hp = vector_add(ro, vector_scale(rd, t));
            uint32_t pixel = rt_sprite_sample(&scene->sprites[i], frame,
                                               hp, spr_right, spr_up);
            uint8_t alpha = (pixel >> 24) & 0xFF;
            if (alpha == 0) continue;

            closest_t = t;
            bvh_found = 0;
            h.point = hp;
            h.normal = spr_normal;
            h.albedo.r = (pixel >> 16) & 0xFF;
            h.albedo.g = (pixel >>  8) & 0xFF;
            h.albedo.b =  pixel        & 0xFF;
            h.reflectivity = 0.0f;
            h.unlit = 0;
            h.no_shadow = 0;
            h.portal_index = -1;
            h.hit = 1;
            h.distance = t;
            h.object_id = RT_OBJ_ID(RT_OBJ_KIND_SPRITE, i);
        }
    }

    for (int i = 0; i < scene->heightfield_count; i++) {
        const scene_heightfield *hf = &scene->heightfields[i];
        float t;
        vector hn;
        int cell_r, cell_c;
        if (rt_intersect_heightfield(hf, ro, rd, &t, &hn, &cell_r, &cell_c)) {
            if (LIN_BEATS(t, RT_OBJ_KIND_HEIGHTFIELD, i)) {
                closest_t = t;
                bvh_found = 0;
                h.point = vector_add(ro, vector_scale(rd, t));
                h.normal = hn;
                int cells_per_row = hf->cols - 1;
                int ci = (cell_r * cells_per_row + cell_c) * 3;
                scene_color cell = { hf->colors[ci], hf->colors[ci+1], hf->colors[ci+2] };
                if (hf->material >= 0 && hf->material < scene->material_count) {
                    /* Heightfield-specific shading: the material samples at
                       the hit point and modulates the per-cell biome color,
                       so procedural textures add sub-cell detail without
                       erasing the slope-aware palette baked into colors[]. */
                    const scene_material *m = &scene->materials[hf->material];
                    scene_color tex = material_sample(m, scene->textures,
                                                   h.point, h.point.x, h.point.z);
                    h.albedo.r = (uint8_t)(((int)cell.r * (int)tex.r) / 255);
                    h.albedo.g = (uint8_t)(((int)cell.g * (int)tex.g) / 255);
                    h.albedo.b = (uint8_t)(((int)cell.b * (int)tex.b) / 255);
                    h.reflectivity = m->reflectivity;
                    h.unlit = m->unlit;
                    h.no_shadow = m->no_shadow;
            h.no_shadow = m->no_shadow;
                    h.portal_index = m->portal_index;
                } else {
                    h.albedo = cell;
                    h.reflectivity = 0.0f;
                    h.unlit = 0;
                    h.no_shadow = 0;
            h.no_shadow = 0;
                    h.portal_index = -1;
                }
                h.hit = 1;
                h.distance = t;
                h.object_id = RT_OBJ_ID(RT_OBJ_KIND_HEIGHTFIELD, i);
            }
        }
    }

    #undef LIN_BEATS

    if (bvh_found) fill_sbvh_hit(&h, scene, bvh_ref, ro, rd, closest_t);
    return h;
}

/* Portal transform — pure math, shape-agnostic.
 *
 * Given a fully-resolved exit frame (`exit_point` + `exit_normal`) and the
 * entry's AUTHORED normal (NOT the camera-facing flipped one — that would
 * lose the "which side did we hit" information), produce the outgoing ray
 * by re-expressing the incoming direction in the exit frame with the
 * normal-axis component flipped ("going in becomes going out"). Because
 * we use the authored normal, the sign of dz encodes which side we hit:
 * front-hits emerge from the front, back-hits emerge from the back.
 *
 * Caller responsibilities (split out of this function so it stays pure):
 *   - Compute exit_point appropriately for the portal kind:
 *       FIXED      — stored target_position.
 *       RIGID disc — partner.center + world-space (u,v) offset reproduced.
 *       RIGID sph  — antipodal point on partner.
 *       PARAMETRIC — partner's inverse-UV at the entry's (entry_u, entry_v).
 *   - Compute exit_normal similarly (constant for discs, radial for spheres).
 *
 * The self-hit epsilon goes in the direction we're emerging, so front-exits
 * clear the exit's front face and back-exits clear its back. */
static void portal_transform(vector exit_point, vector exit_normal,
                             vector entry_normal, vector in_dir,
                             vector *out_origin, vector *out_dir) {
    vector etu, etv;
    tangent_basis(entry_normal, &etu, &etv);

    float dx = vector_dot(in_dir, etu);
    float dy = vector_dot(in_dir, etv);
    float dz = vector_dot(in_dir, entry_normal);

    vector xn = vector_normalize(exit_normal);
    vector xtu, xtv;
    tangent_basis(xn, &xtu, &xtv);

    /* Flip the normal axis: "going in" becomes "going out". For front hits
     * dz < 0, so the exit dz becomes positive (out of front); back hits
     * have dz > 0, exit dz is negative (out of back). */
    float exit_dz = -dz;
    vector nd = vector_add(vector_add(vector_scale(xtu, dx),
                                       vector_scale(xtv, dy)),
                            vector_scale(xn, exit_dz));
    nd = vector_normalize(nd);

    /* Step slightly along the exit normal in the direction we're going
     * (sign of exit_dz) so we clear the exit surface from the correct
     * side regardless of which side of the entry we hit. */
    float side = exit_dz >= 0.0f ? 1.0f : -1.0f;
    vector no = vector_add(exit_point,
                           vector_scale(xn, RT_REFLECT_EPSILON * side));

    *out_origin = no;
    *out_dir    = nd;
}

static hit_info closest_hit(vector ro, vector rd, const scene *scene,
                            const rt_scene_bvh *sbvh,
                            const mat4 *mesh_world_inv,
                            vector camera_origin);

/* Shadow rays: how far off the surface they start, and how many
 * non-blocking surfaces (no_shadow materials, portals) one may pass. */
#define RT_SHADOW_EPSILON  1e-3f
#define RT_SHADOW_PASSES   4

/* Whether a material blocks shadow rays: everything except no_shadow
 * materials and portal surfaces (a portal is see-through). */
static inline int material_casts(const scene *sc, int mat) {
    if (mat < 0 || mat >= sc->material_count) return 1;
    const scene_material *m = &sc->materials[mat];
    return !m->no_shadow && m->portal_index < 0;
}

static inline int sbvh_material(const scene *sc, uint32_t ref) {
    int i = RT_SBVH_INDEX(ref);
    switch (RT_SBVH_KIND(ref)) {
    case RT_OBJ_KIND_SPHERE:   return sc->spheres[i].material;
    case RT_OBJ_KIND_DISC:     return sc->discs[i].material;
    case RT_OBJ_KIND_CYLINDER: return sc->cylinders[i].material;
    case RT_OBJ_KIND_CONE:     return sc->cones[i].material;
    case RT_OBJ_KIND_TORUS:    return sc->toruses[i].material;
    case RT_OBJ_KIND_TRIANGLE: return sc->triangles[i].material;
    case RT_OBJ_KIND_BOX:      return sc->boxes[i].material;
    default:                   return -1;
    }
}

/* Any shadow-casting BVH primitive along the ray? Unlike sbvh_closest it
 * stops at the first one and visits children in any order. */
static int sbvh_any(const rt_scene_bvh *b, const scene *sc, vector ro, vector rd) {
    if (b->prim_count == 0) return 0;
    vector inv = {1.0f / rd.x, 1.0f / rd.y, 1.0f / rd.z};
    int stack[128], sp = 0;
    float te;
    if (!rt_bvh_ray_aabb(ro, inv, b->nodes[0].aabb_min, b->nodes[0].aabb_max, &te))
        return 0;
    stack[sp++] = 0;
    while (sp > 0) {
        const rt_bvh_node *n = &b->nodes[stack[--sp]];
        if (n->tri_count > 0) {
            for (int k = n->tri_start; k < n->tri_start + n->tri_count; k++) {
                uint32_t ref = b->prims[k];
                if (sbvh_intersect(sc, ref, ro, rd) > 0.0f &&
                    material_casts(sc, sbvh_material(sc, ref)))
                    return 1;
            }
            continue;
        }
        int node = (int)(n - b->nodes);
        int li = node + 1, ri = node + n->second_child_offset;
        if (rt_bvh_ray_aabb(ro, inv, b->nodes[li].aabb_min, b->nodes[li].aabb_max, &te))
            stack[sp++] = li;
        if (rt_bvh_ray_aabb(ro, inv, b->nodes[ri].aabb_min, b->nodes[ri].aabb_max, &te))
            stack[sp++] = ri;
    }
    return 0;
}

/* Does anything sit between `p` (on a surface with normal `n`, facing the
 * viewer) and a directional light towards `dir`? Straight rays only: no
 * lensing, and portals don't carry light through (they just don't block;
 * a portal-straddling sphere blocks as its whole self). */
static int light_blocked(vector p, vector n, vector dir, const scene *scene,
                         const rt_scene_bvh *sbvh, const mat4 *mesh_world_inv,
                         vector camera_origin) {
    vector ro = vector_add(p, vector_scale(n, RT_SHADOW_EPSILON));

    /* Analytic primitives: an any-hit test, no shading work. */
    if (sbvh && sbvh_any(sbvh, scene, ro, dir)) return 1;
    for (int i = 0; i < scene->sphere_count; i++) {
        const scene_sphere *sph = &scene->spheres[i];
        if (sbvh && !rt_sbvh_sphere_is_linear(sph)) continue;   /* in the BVH */
        if (rt_intersect_sphere(ro, dir, sph) > 0.0f && material_casts(scene, sph->material))
            return 1;
    }
    for (int i = 0; i < scene->plane_count; i++)
        if (rt_intersect_plane(ro, dir, &scene->planes[i]) > 0.0f &&
            material_casts(scene, scene->planes[i].material))
            return 1;
    if (!sbvh) {
        #define RT_SHADOW_LINEAR(arr, count, fn)                                   \
            for (int i = 0; i < scene->count; i++)                                 \
                if (fn(ro, dir, &scene->arr[i]) > 0.0f &&                          \
                    material_casts(scene, scene->arr[i].material))                 \
                    return 1;
        RT_SHADOW_LINEAR(discs,     disc_count,     rt_intersect_disc)
        RT_SHADOW_LINEAR(cylinders, cylinder_count, rt_intersect_cylinder)
        RT_SHADOW_LINEAR(cones,     cone_count,     rt_intersect_cone)
        RT_SHADOW_LINEAR(toruses,   torus_count,    rt_intersect_torus)
        RT_SHADOW_LINEAR(triangles, triangle_count, rt_intersect_triangle)
        RT_SHADOW_LINEAR(boxes,     box_count,      rt_intersect_box)
        #undef RT_SHADOW_LINEAR
    }
    if (scene->mesh_count == 0 && scene->heightfield_count == 0 && scene->sprite_count == 0)
        return 0;

    /* Meshes, heightfields, sprites: the full tracer, stepping past
     * surfaces that don't block (none of the above do by now). */
    for (int k = 0; k <= RT_SHADOW_PASSES; k++) {
        hit_info b = closest_hit(ro, dir, scene, sbvh, mesh_world_inv, camera_origin);
        if (!b.hit) return 0;
        if (!b.no_shadow && b.portal_index < 0) return 1;
        ro = vector_add(b.point, vector_scale(dir, RT_SHADOW_EPSILON));
    }
    return 0;
}

/* Lambert-ish surface shade under the scene's directional lights: unlit
 * surfaces are full-bright, otherwise ambient plus each light's n·l
 * contribution, clamped to 1. A light with casts_shadows adds nothing
 * where something blocks the way to it. */
static inline float surface_shade(const scene *scene, const hit_info *h,
                                  const rt_scene_bvh *sbvh,
                                  const mat4 *mesh_world_inv,
                                  vector camera_origin) {
    if (h->unlit) return 1.0f;
    float shade = scene->ambient;
    for (int i = 0; i < scene->light_count; i++) {
        const scene_light *l = &scene->lights[i];
        float d = vector_dot(h->normal, l->direction);
        if (d <= 0.0f) continue;
        if (l->casts_shadows &&
            light_blocked(h->point, h->normal, l->direction, scene, sbvh,
                          mesh_world_inv, camera_origin))
            continue;
        shade += d * l->intensity;
    }
    return shade > 1.0f ? 1.0f : shade;
}

/* SCENE_BUMP_RIPPLES: four directional sine waves. Each
 * row: unit direction (x, y, z), wavelength as a fraction of
 * bump.scale, weight of its slope. Phase speed follows deep water
 * (omega = sqrt(g k)). KEEP IN SYNC with RIPPLE_WAVES in the OpenGL
 * shader (opengl/renderer.c). */
static const float RIPPLE_WAVES[4][5] = {
    {  0.943858f,  0.000000f,  0.330350f, 1.00f, 0.40f },
    { -0.408669f,  0.090815f,  0.908153f, 0.63f, 0.28f },
    {  0.749269f, -0.093659f, -0.655610f, 0.41f, 0.20f },
    { -0.947368f,  0.052632f, -0.315789f, 0.27f, 0.12f },
};

/* n tilted by the waves' slope at p: the slope's component along the
 * surface is subtracted from the normal. */
static inline vector ripple_normal(const scene_bump *b, vector p, vector n) {
    float scale = b->scale > 1e-3f ? b->scale : 1.0f;
    vector g = {0.0f, 0.0f, 0.0f};
    for (int i = 0; i < 4; i++) {
        const float *w = RIPPLE_WAVES[i];
        vector d = { w[0], w[1], w[2] };
        float k = 2.0f * (float)M_PI / (w[3] * scale);
        float omega = sqrtf(9.81f * k);
        float phase = k * vector_dot(d, p) - omega * b->time;
        g = vector_add(g, vector_scale(d, w[4] * cosf(phase)));
    }
    g = vector_scale(g, b->strength);
    vector along = vector_sub(g, vector_scale(n, vector_dot(g, n)));
    return vector_normalize(vector_sub(n, along));
}

/* Is the material bumped at all? */
static inline int has_bump(const scene_material *m) {
    return m && m->bump.kind != SCENE_BUMP_NONE && m->bump.strength > 0.0f;
}

/* The shading normal at p for a bumped material: n tilted by the slope
 * of its height pattern. One switch so new kinds plug in here. */
static inline vector bump_normal(const scene_material *m, vector p, vector n) {
    switch (m->bump.kind) {
    case SCENE_BUMP_RIPPLES: return ripple_normal(&m->bump, p, n);
    default:                 return n;
    }
}

/* The material of the primitive behind an object id, or NULL (sprites,
 * raw-colour heightfields, out-of-range indices). */
static const scene_material *hit_material(const scene *sc, uint32_t object_id) {
    int i = (int)(object_id & 0xFFFFFFu);
    int m = -1;
    switch (rt_obj_kind(object_id)) {
    case RT_OBJ_KIND_SPHERE:      if (i < sc->sphere_count)      m = sc->spheres[i].material; break;
    case RT_OBJ_KIND_PLANE:       if (i < sc->plane_count)       m = sc->planes[i].material; break;
    case RT_OBJ_KIND_DISC:        if (i < sc->disc_count)        m = sc->discs[i].material; break;
    case RT_OBJ_KIND_CYLINDER:    if (i < sc->cylinder_count)    m = sc->cylinders[i].material; break;
    case RT_OBJ_KIND_CONE:        if (i < sc->cone_count)        m = sc->cones[i].material; break;
    case RT_OBJ_KIND_TORUS:       if (i < sc->torus_count)       m = sc->toruses[i].material; break;
    case RT_OBJ_KIND_TRIANGLE:    if (i < sc->triangle_count)    m = sc->triangles[i].material; break;
    case RT_OBJ_KIND_BOX:         if (i < sc->box_count)         m = sc->boxes[i].material; break;
    case RT_OBJ_KIND_MESH:        if (i < sc->mesh_count)        m = sc->meshes[i].material_index; break;
    case RT_OBJ_KIND_HEIGHTFIELD: if (i < sc->heightfield_count) m = sc->heightfields[i].material; break;
    default: break;
    }
    return m >= 0 && m < sc->material_count ? &sc->materials[m] : NULL;
}

/* A bumped portal bends the rays that pass through it, so the view on
 * the other side wobbles like through rippled glass: the direction is
 * pushed against the bump's tilt (n' - n), and kept crossing the
 * surface the way it was (a grazing ray can't be bent back out). */
static vector bump_bend_through(const scene_material *m, vector p,
                                vector n, vector dir) {
    vector tilt = vector_sub(bump_normal(m, p, n), n);
    vector out = vector_normalize(vector_sub(dir, tilt));
    vector in = vector_dot(n, dir) < 0.0f ? vector_scale(n, -1.0f) : n;
    float d = vector_dot(out, in);
    if (d < 0.02f) out = vector_normalize(vector_add(out, vector_scale(in, 0.02f - d)));
    return out;
}

/* March a photon along its geodesic; defined below. Forward-declared so the
 * single tracer can call it for every leg. */
static int geodesic_march(vector ro, vector rd, const scene *scene,
                          const rt_scene_bvh *sbvh,
                          const mat4 *mesh_world_inv, vector camera_origin,
                          hit_info *h_out, vector *rd_out, float *depth_io);

/* Trace one primary ray to its final colour, following reflection
 * bounces and portal jumps. The sole per-pixel tracer: every leg goes
 * through geodesic_march, so gravitational lensing (and horizon capture)
 * applies uniformly to the primary ray, reflections, and post-portal
 * legs. In a black-hole-free scene geodesic_march is a straight
 * closest_hit, so this path is byte-identical to the original straight
 * tracer. `ro`/`rd` are the ray origin/direction (rd normalized);
 * `camera_origin` feeds the sprite/billboard facing in closest_hit.
 * When `gbuf` is non-NULL, the G-buffer entry at `gbuf_idx` is filled
 * exactly as the inline loop used to fill `y * width + x`. The linear
 * (un-clamped) radiance is written through out_r/out_g/out_b. */
static void trace_primary(vector ro, vector rd,
                          const scene *scene, const rt_scene_bvh *sbvh,
                          const mat4 *mesh_world_inv,
                          vector camera_origin,
                          rt_gbuffer *gbuf, int gbuf_idx,
                          float *out_r, float *out_g, float *out_b) {
    float result_r = 0.0f, result_g = 0.0f, result_b = 0.0f;
    float thr_r = 1.0f, thr_g = 1.0f, thr_b = 1.0f;

    /* G-buffer capture follows reflection bounces: when the eye
     * looks at a mostly-mirror surface, the colour we composite
     * is dominated by the reflected scene, so the outline pass
     * needs to see the reflected geometry too. We accumulate
     * path length across mirror bounces and capture at the
     * first hit whose reflectivity is below the mirror
     * threshold (or on a sky miss). */
    const float RT_GBUF_MIRROR_THRESHOLD = 0.5f;
    int   gbuf_done = 0;
    float depth_acc = 0.0f;

    for (int bounce = 0; bounce < RT_MAX_BOUNCES; bounce++) {
        /* Every leg travels through the gravity field. geodesic_march bends
         * the ray around any black holes and reports horizon capture; it
         * degrades to a straight closest_hit when the scene has none. Because
         * reflection legs march too, a black hole lenses and goes black in a
         * mirror exactly as it does for the eye — no per-leg special-casing.
         * `rd_hit` is the photon's direction AT the hit (== rd in flat
         * space); reflection bounces off it. */
        hit_info h = {0};
        vector   rd_hit = rd;
        int status = geodesic_march(ro, rd, scene, sbvh, mesh_world_inv,
                                    camera_origin, &h, &rd_hit, &depth_acc);

        /* Captured by an event horizon: the photon never returns. We stop
         * accumulating (the contribution stays black) and let the G-buffer
         * fall through to its sky value. */
        if (status == 0) break;

        /* Portal branch: when the hit is on a portal surface, skip
         * shading and G-buffer capture (the portal is "see-through")
         * and continue tracing from the exit frame. Depth still
         * accumulates so a downstream G-buffer reflects the total
         * path length, not just the trip to the portal. The
         * RT_MAX_BOUNCES budget bounds infinite-portal chains. */
        if (h.hit && h.portal_index >= 0 &&
            h.portal_index < scene->portal_count) {
            const scene_portal *p = &scene->portals[h.portal_index];
            vector exit_pos, exit_nrm;
            int portal_ok = 0;
            switch (p->kind) {
                case SCENE_PORTAL_FIXED:
                    exit_pos = p->target_position;
                    exit_nrm = p->target_normal;
                    portal_ok = 1;
                    break;
                case SCENE_PORTAL_PAIRED_RIGID:
                    switch (p->partner_kind) {
                        case SCENE_PRIM_DISC:
                            /* Same world-space (u, v) offset
                             * reproduced on the partner disc — a
                             * literal geometric pass-through that
                             * works cleanly when both discs share
                             * scale. */
                            if (p->partner_index >= 0 &&
                                p->partner_index < scene->disc_count) {
                                const scene_disc *pd =
                                    &scene->discs[p->partner_index];
                                vector etu, etv;
                                tangent_basis(h.entry_normal, &etu, &etv);
                                vector off = vector_sub(h.point, h.entry_center);
                                float ou = vector_dot(off, etu);
                                float ov = vector_dot(off, etv);
                                vector xtu, xtv;
                                tangent_basis(pd->normal, &xtu, &xtv);
                                exit_pos = vector_add(pd->center,
                                    vector_add(vector_scale(xtu, ou),
                                               vector_scale(xtv, ov)));
                                exit_nrm = pd->normal;
                                portal_ok = 1;
                            }
                            break;
                        case SCENE_PRIM_SPHERE:
                            /* Antipodal correspondence: hit at
                             * angular direction dA on A → exit at
                             * -dA on B's surface, with the exit
                             * normal pointing outward (-dA) at that
                             * point. Combined with portal_transform's
                             * flip_z, this gives "exit direction =
                             * in direction" — the Portal-tube look:
                             * walk in any side of A, emerge from the
                             * opposite side of B going the same way. */
                            if (p->partner_index >= 0 &&
                                p->partner_index < scene->sphere_count) {
                                const scene_sphere *ps =
                                    &scene->spheres[p->partner_index];
                                vector dA = h.entry_normal;
                                exit_pos = vector_sub(ps->center,
                                    vector_scale(dA, ps->radius));
                                exit_nrm = vector_scale(dA, -1.0f);
                                portal_ok = 1;
                            }
                            break;
                    }
                    break;
                case SCENE_PORTAL_PAIRED_PARAMETRIC: {
                    /* Same normalized (u, v) on the partner. The
                     * entry's (entry_u, entry_v) was already
                     * computed in the primitive's hit code; here we
                     * invert it on the partner's shape to get the
                     * exit point + normal. Works across mismatched
                     * shapes: disc → sphere wraps the disc's circle
                     * across the sphere's lat/long, sphere → disc
                     * flattens the sphere's surface onto the disc. */
                    switch (p->partner_kind) {
                        case SCENE_PRIM_DISC:
                            if (p->partner_index >= 0 &&
                                p->partner_index < scene->disc_count) {
                                const scene_disc *pd =
                                    &scene->discs[p->partner_index];
                                vector xtu, xtv;
                                tangent_basis(pd->normal, &xtu, &xtv);
                                exit_pos = vector_add(pd->center,
                                    vector_add(vector_scale(xtu, h.entry_u * pd->radius),
                                               vector_scale(xtv, h.entry_v * pd->radius)));
                                exit_nrm = pd->normal;
                                portal_ok = 1;
                            }
                            break;
                        case SCENE_PRIM_SPHERE:
                            if (p->partner_index >= 0 &&
                                p->partner_index < scene->sphere_count) {
                                const scene_sphere *ps =
                                    &scene->spheres[p->partner_index];
                                float phi   = h.entry_u * (float)M_PI;
                                float theta = (h.entry_v + 1.0f) * (float)M_PI * 0.5f;
                                float st = sinf(theta), ct = cosf(theta);
                                float cp = cosf(phi),   sp = sinf(phi);
                                vector dB = { st * cp, ct, st * sp };
                                exit_pos = vector_add(ps->center,
                                    vector_scale(dB, ps->radius));
                                exit_nrm = dB;
                                portal_ok = 1;
                            }
                            break;
                    }
                    break;
                }
            }
            if (portal_ok) {
                /* depth_acc was already advanced by geodesic_march for the
                 * (possibly curved) leg up to this portal hit. */
                vector new_ro, new_rd, in_dir = rd_hit;
                const scene_material *pm = hit_material(scene, h.object_id);
                if (has_bump(pm))
                    in_dir = bump_bend_through(pm, h.point, h.entry_normal, rd_hit);
                portal_transform(exit_pos, exit_nrm,
                                 h.entry_normal, in_dir,
                                 &new_ro, &new_rd);
                ro = new_ro;
                rd = new_rd;
                continue;
            }
            /* Mis-authored portal (e.g. partner index out of range):
             * fall through and render the surface normally — better
             * than crashing or showing a black hole. */
        }

        if (gbuf && !gbuf_done) {
            int capture = !h.hit ||
                          h.reflectivity <= RT_GBUF_MIRROR_THRESHOLD;
            if (capture) {
                int idx = gbuf_idx;
                if (h.hit) {
                    gbuf->object_id[idx]   = h.object_id;
                    gbuf->depth[idx]       = depth_acc;
                    gbuf->normal[idx*3+0]  = h.normal.x;
                    gbuf->normal[idx*3+1]  = h.normal.y;
                    gbuf->normal[idx*3+2]  = h.normal.z;
                } else {
                    gbuf->object_id[idx]   = 0;
                    gbuf->depth[idx]       = FLT_MAX;
                    gbuf->normal[idx*3+0]  = 0.0f;
                    gbuf->normal[idx*3+1]  = 0.0f;
                    gbuf->normal[idx*3+2]  = 0.0f;
                }
                gbuf_done = 1;
            }
        }

        if (!h.hit) {
            /* rd_hit is the escaped photon's (bent) direction, so the
             * background itself is lensed — not just in-scene geometry. */
            if (scene->background_tex_index >= 0 &&
                scene->background_tex_index < scene->texture_count) {
                float theta = atan2f(rd_hit.z, rd_hit.x);
                float phi = acosf(rd_hit.y);
                float u = theta / (2.0f * (float)M_PI) + 0.5f;
                float v = phi / (float)M_PI;
                const scene_texture *bg = &scene->textures[scene->background_tex_index];
                int ix = (int)(u * (float)bg->width);
                int iy = (int)(v * (float)bg->height);
                if (ix < 0) ix = 0; else if (ix >= bg->width)  ix = bg->width  - 1;
                if (iy < 0) iy = 0; else if (iy >= bg->height) iy = bg->height - 1;
                uint32_t pixel = bg->pixels[iy * bg->width + ix];
                result_r += thr_r * (float)((pixel >> 16) & 0xFF);
                result_g += thr_g * (float)((pixel >>  8) & 0xFF);
                result_b += thr_b * (float)( pixel        & 0xFF);
            } else {
                result_r += thr_r * (float)scene->background.r;
                result_g += thr_g * (float)scene->background.g;
                result_b += thr_b * (float)scene->background.b;
            }
            break;
        }

        /* A bump tilts the normal used for light and reflection; the
         * true one still lifts the next ray off the surface. */
        vector geo_normal = h.normal;
        const scene_material *hm = hit_material(scene, h.object_id);
        int bumped = has_bump(hm);
        if (bumped) h.normal = bump_normal(hm, h.point, geo_normal);

        float shade = surface_shade(scene, &h, sbvh, mesh_world_inv, camera_origin);

        float dw = 1.0f - h.reflectivity;
        result_r += thr_r * dw * (float)h.albedo.r * shade;
        result_g += thr_g * dw * (float)h.albedo.g * shade;
        result_b += thr_b * dw * (float)h.albedo.b * shade;

        if (h.reflectivity <= 0.0f) break;

        thr_r *= h.reflectivity;
        thr_g *= h.reflectivity;
        thr_b *= h.reflectivity;

        float ndotrd = vector_dot(h.normal, rd_hit);
        rd = vector_normalize(vector_sub(rd_hit, vector_scale(h.normal, 2.0f * ndotrd)));
        if (bumped) {
            /* A tilted normal can bounce a grazing ray into the surface:
             * keep it on the side it came from. */
            vector out = vector_dot(geo_normal, rd_hit) < 0.0f
                       ? geo_normal : vector_scale(geo_normal, -1.0f);
            float d = vector_dot(rd, out);
            if (d < 0.02f) rd = vector_normalize(vector_add(rd, vector_scale(out, 0.02f - d)));
        }
        /* Offset along the surface normal, not the reflected
         * direction: at grazing reflection angles `rd` is nearly
         * tangent to the surface, so a tiny step along it leaves
         * the new origin within float epsilon of the same
         * primitive and produces self-hit acne (black speckles
         * on spherical mirrors). The normal is always
         * perpendicular, so the offset clears the surface
         * regardless of bounce angle. */
        ro = vector_add(h.point, vector_scale(geo_normal, RT_REFLECT_EPSILON));
    }

    /* Edge case: the entire bounce budget was spent inside
     * mirror chains and we never landed on a non-reflective
     * surface. Treat as sky for the G-buffer so the edge filter
     * has consistent miss values. */
    if (gbuf && !gbuf_done) {
        int idx = gbuf_idx;
        gbuf->object_id[idx]   = 0;
        gbuf->depth[idx]       = FLT_MAX;
        gbuf->normal[idx*3+0]  = 0.0f;
        gbuf->normal[idx*3+1]  = 0.0f;
        gbuf->normal[idx*3+2]  = 0.0f;
    }

    *out_r = result_r;
    *out_g = result_g;
    *out_b = result_b;
}

/* March a photon along its geodesic through the scene's gravity field,
 * testing the existing primitives on each (locally straight) segment.
 * This is what lets the curved tracer reuse closest_hit unchanged: every
 * step is a short straight ray. Returns:
 *     1  hit a surface  — *h_out / *rd_out filled (rd_out = the photon's
 *                         direction AT the hit, for reflection), and
 *                         *depth_io advanced by the curved path length
 *                         from `ro` to the hit
 *     0  captured       — the path crossed an event horizon (render black)
 *    -1  escaped / miss — left the field without hitting anything;
 *                         *rd_out = the escaped direction, for the
 *                         background lookup
 * On escape a final near-straight closest_hit is taken so a distant
 * background (e.g. an enclosing star sphere) is still sampled. */
static int geodesic_march(vector ro, vector rd, const scene *scene,
                          const rt_scene_bvh *sbvh,
                          const mat4 *mesh_world_inv, vector camera_origin,
                          hit_info *h_out, vector *rd_out, float *depth_io) {
    /* Flat space → a geodesic is a straight line. This single check is what
     * lets geodesic_march be called on EVERY leg of EVERY scene: black-hole-
     * free scenes route straight to closest_hit (byte-identical output, and
     * none of the non-terminating weak-field marching below — a sky ray with
     * no holes never satisfies the escape test). It is the one and only
     * "is the medium curved?" branch in the tracer. */
    if (scene->blackhole_count == 0) {
        hit_info h = closest_hit(ro, rd, scene, sbvh, mesh_world_inv, camera_origin);
        *rd_out = rd;
        if (h.hit) { *h_out = h; *depth_io += h.distance; return 1; }
        return -1;
    }

    const scene_blackhole *bhs = scene->blackholes;
    int n = scene->blackhole_count;

    /* Largest horizon radius sets the step floor (fine enough to resolve
     * the photon ring) and the escape radius (beyond it the field is
     * weak and the path is effectively straight). */
    float rs_max = 0.0f;
    for (int i = 0; i < n; i++) {
        float rs = 2.0f * bhs[i].mass;
        if (rs > rs_max) rs_max = rs;
    }
    if (rs_max <= 0.0f) rs_max = 1.0f;
    const float MIN_STEP      = 0.05f * rs_max;
    const float ESCAPE_RADIUS = 40.0f * rs_max;
    const int   MAX_STEPS     = 2000;

    vector x = ro;
    vector v = rd;             /* |rd| == 1 from the caller */
    float  depth = 0.0f;

    for (int i = 0; i < MAX_STEPS; i++) {
        if (bh_captured(x, bhs, n)) return 0;

        /* Distance to the nearest hole + whether we're receding from it. */
        float  nearest = FLT_MAX;
        vector to_near = {0, 0, 0};
        for (int k = 0; k < n; k++) {
            vector d  = vector_sub(x, bhs[k].center);
            float  dl = vector_magnitude(d);
            if (dl < nearest) { nearest = dl; to_near = d; }
        }
        int receding = vector_dot(v, to_near) > 0.0f;

        /* Out of the field and heading away → finish with one straight
         * shot (cheap, and reaches a far background). */
        if (nearest > ESCAPE_RADIUS && receding) break;

        /* Adaptive affine step: large in the weak field, shrinking to
         * MIN_STEP near a horizon. No upper cap — a long step across
         * empty space is fine because closest_hit tests the whole
         * segment, so this also keeps the closest_hit count down. */
        float step = 0.15f * nearest;
        if (step < MIN_STEP) step = MIN_STEP;

        vector x_prev = x;
        bh_rk4_step(&x, &v, step, bhs, n);

        vector seg     = vector_sub(x, x_prev);
        float  seg_len = vector_magnitude(seg);
        if (seg_len < 1e-8f) continue;
        vector sdir = vector_scale(seg, 1.0f / seg_len);

        hit_info h = closest_hit(x_prev, sdir, scene, sbvh, mesh_world_inv,
                                 camera_origin);
        if (h.hit && h.distance <= seg_len) {
            *h_out  = h;
            *rd_out = sdir;
            *depth_io += depth + h.distance;
            return 1;
        }
        depth += seg_len;
    }

    /* Budget spent or escaped: straight shot for the background. */
    vector sdir = vector_normalize(v);
    hit_info h = closest_hit(x, sdir, scene, sbvh, mesh_world_inv, camera_origin);
    *rd_out = sdir;
    if (h.hit) {
        *h_out  = h;
        *depth_io += depth + h.distance;
        return 1;
    }
    return -1;
}

void rt_render_chunk(uint32_t *pixel_buf, rt_gbuffer *gbuf,
                     const rt_viewport *viewport,
                     int y_start, int y_end,
                     const scene_camera *camera, const scene *scene,
                     const rt_scene_bvh *sbvh,
                     const mat4 *mesh_world_inv,
                     int interlace_field) {
    int width = viewport->width;
    int height = viewport->height;
    float fov_factor = (float)height / (2.0f * tanf(viewport->fov / 2.0f));

    float half_w = (float)width * 0.5f;
    float half_h = (float)height * 0.5f;

    int interlace = (interlace_field == 0 || interlace_field == 1);

    for (int y = y_start; y < y_end; y++) {
        if (interlace && (y & 1) != interlace_field) continue;
        for (int x = 0; x < width; x++) {
            float sx = ((float)x - half_w) / fov_factor;
            float sy = -((float)y - half_h) / fov_factor;

            vector dir = vector_add(
                vector_add(
                    camera->forward,
                    vector_scale(camera->right, sx)),
                vector_scale(camera->up, sy));
            dir = vector_normalize(dir);

            /* One tracer for all scenes. It marches every leg through the
             * gravity field via geodesic_march, which degrades to a straight
             * ray when the scene has no black holes — so flat scenes pay
             * nothing extra and lensed scenes bend primary AND reflection
             * legs alike. */
            float result_r, result_g, result_b;
            trace_primary(camera->origin, dir, scene, sbvh, mesh_world_inv,
                          camera->origin, gbuf, y * width + x,
                          &result_r, &result_g, &result_b);

            uint8_t cr = result_r > 255.0f ? 255 : (result_r < 0.0f ? 0 : (uint8_t)result_r);
            uint8_t cg = result_g > 255.0f ? 255 : (result_g < 0.0f ? 0 : (uint8_t)result_g);
            uint8_t cb = result_b > 255.0f ? 255 : (result_b < 0.0f ? 0 : (uint8_t)result_b);

            pixel_buf[y * width + x] = (255u << 24) | (cr << 16) | (cg << 8) | cb;
        }
    }
}
