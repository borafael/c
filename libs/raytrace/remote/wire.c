/*
 * Remote rendering wire format: scene serialization with a blob cache,
 * and band (rendered rows) encoding. See wire.h for the messages.
 *
 * Scene replication follows the design doc: apps rebuild their scene
 * every frame (scene_clear + re-add), so there is no stable identity to
 * diff against. Small data (primitives, materials, lights, nodes, the
 * camera) goes in full in every FRAME; large buffers go once as BLOBs
 * and are named by id afterwards:
 *
 *   - buffers the scene owns (mesh vertices and indices, skins, BVHs)
 *     are identified by a hash of their contents, every frame;
 *   - buffers the scene borrows (texture and sprite pixels, heightfield
 *     arrays) are identified by (pointer, size), hashed only the first
 *     time, as apps rarely edit them in place; rt_remote_buffers_changed
 *     makes the next frame hash them again.
 *
 * Skinned meshes don't send their vertices (they change every frame):
 * the worker gets the skin (rest pose, weights, bones) once and the
 * node transforms in every FRAME, and skins locally. Their indices get
 * reordered by every BVH rebuild, so they are identified by the set of
 * triangles rather than its order.
 *
 * Rigid meshes do send their BVH: building one reorders the indices,
 * so a worker rebuilding from the host's (already reordered) indices
 * would get a different triangle order and could differ on exact ties.
 */
#include "wire.h"

#include <stdlib.h>
#include <string.h>

#include "cpu/bvh.h"
#include "net_msg.h"

/* ---- element layouts ----
 *
 * Every kind except U8 is an array of 32-bit words (floats or ints),
 * the same in memory and on the wire, so on little-endian machines a
 * blob is a straight copy. These checks make sure no padding sneaks in. */

#define WORDS_VERTEX     8
#define WORDS_VECTOR     3
#define WORDS_INFLUENCE  (2 * SCENE_SKIN_INFLUENCES_PER_VERTEX)
#define WORDS_BONE       17
#define WORDS_BVH        10   /* 6 floats, 4 ints (the header's "pad to 32 bytes" is off: it's 40) */

typedef char check_vertex   [sizeof(scene_vertex)      == 4 * WORDS_VERTEX    ? 1 : -1];
typedef char check_vector   [sizeof(vector)            == 4 * WORDS_VECTOR    ? 1 : -1];
typedef char check_influence[sizeof(scene_skin_vertex) == 4 * WORDS_INFLUENCE ? 1 : -1];
typedef char check_bone     [sizeof(scene_skin_bone)   == 4 * WORDS_BONE      ? 1 : -1];
typedef char check_bvh      [sizeof(rt_bvh_node)       == 4 * WORDS_BVH       ? 1 : -1];

size_t rt_blob_elem_size(int kind) {
    switch (kind) {
    case RT_BLOB_VERTICES:   return sizeof(scene_vertex);
    case RT_BLOB_U32:        return 4;
    case RT_BLOB_F32:        return 4;
    case RT_BLOB_U8:         return 1;
    case RT_BLOB_VECTORS:    return sizeof(vector);
    case RT_BLOB_INFLUENCES: return sizeof(scene_skin_vertex);
    case RT_BLOB_BONES:      return sizeof(scene_skin_bone);
    case RT_BLOB_BVH:        return sizeof(rt_bvh_node);
    case RT_BLOB_UVS:        return 8;
    default:                 return 0;
    }
}

size_t rt_blob_wire_size(int kind) { return rt_blob_elem_size(kind); }

static int little_endian(void) {
    const uint16_t one = 1;
    uint8_t b;
    memcpy(&b, &one, 1);
    return b == 1;
}

/* n 32-bit words, native order -> little-endian wire. */
static void put_words(net_wbuf *w, const void *src, size_t n) {
    if (little_endian()) { net_put_bytes(w, src, n * 4); return; }
    const uint8_t *p = src;
    for (size_t i = 0; i < n; i++) {
        uint32_t v;
        memcpy(&v, p + 4 * i, 4);
        net_put_u32(w, v);
    }
}

static void get_words(net_rbuf *r, void *dst, size_t n) {
    if (little_endian()) { net_get_bytes(r, dst, n * 4); return; }
    uint8_t *p = dst;
    for (size_t i = 0; i < n; i++) {
        uint32_t v = net_get_u32(r);
        memcpy(p + 4 * i, &v, 4);
    }
}

void rt_wire_put_blob(net_wbuf *w, int kind, const void *native, uint32_t count) {
    size_t es = rt_blob_elem_size(kind);
    if (kind == RT_BLOB_U8) net_put_bytes(w, native, count);
    else put_words(w, native, (size_t)count * es / 4);
}

void *rt_wire_get_blob(net_rbuf *r, int kind, uint32_t count) {
    size_t es = rt_blob_elem_size(kind);
    if (es == 0 || count == 0) return NULL;
    /* Refuse sizes the message can't hold before allocating anything. */
    if ((uint64_t)count * es > net_rbuf_remaining(r)) { net_rbuf_fail(r); return NULL; }
    void *out = malloc((size_t)count * es);
    if (!out) { net_rbuf_fail(r); return NULL; }
    if (kind == RT_BLOB_U8) net_get_bytes(r, out, count);
    else get_words(r, out, (size_t)count * es / 4);
    if (!net_rbuf_ok(r)) { free(out); return NULL; }
    return out;
}

/* ---- hashing ---- */

static inline uint64_t rotl64(uint64_t x, int k) { return (x << k) | (x >> (64 - k)); }

static inline uint64_t mix64(uint64_t x) {      /* splitmix64 finalizer */
    x ^= x >> 30; x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 27; x *= 0x94D049BB133111EBull;
    x ^= x >> 31;
    return x;
}

uint64_t rt_wire_hash(const void *data, size_t n, uint64_t seed) {
    const uint8_t *p = data;
    const uint64_t K1 = 0x9E3779B97F4A7C15ull, K2 = 0xC2B2AE3D27D4EB4Full;
    uint64_t h1 = seed ^ K1, h2 = (seed + n) ^ K2, h3 = seed * K2, h4 = n * K1;
    while (n >= 32) {          /* four independent lanes keep the CPU busy */
        uint64_t a, b, c, d;
        memcpy(&a, p, 8); memcpy(&b, p + 8, 8); memcpy(&c, p + 16, 8); memcpy(&d, p + 24, 8);
        h1 = rotl64((h1 ^ a) * K1, 31);
        h2 = rotl64((h2 ^ b) * K2, 29);
        h3 = rotl64((h3 ^ c) * K1, 27);
        h4 = rotl64((h4 ^ d) * K2, 33);
        p += 32; n -= 32;
    }
    while (n >= 8) {
        uint64_t a;
        memcpy(&a, p, 8);
        h1 = rotl64((h1 ^ a) * K1, 31) ^ h2;
        p += 8; n -= 8;
    }
    uint64_t tail = 0;
    memcpy(&tail, p, n);
    h1 ^= tail * K2;
    return mix64(h1 ^ rotl64(h2, 17) ^ rotl64(h3, 37) ^ rotl64(h4, 49));
}

/* ---- a small open-addressing map, keyed by non-zero u64 ---- */

typedef struct {
    uint64_t key;       /* 0 = empty */
    uint64_t a, b;      /* payload */
    const void *ptr;
} slot;

typedef struct {
    slot  *s;
    size_t cap;         /* power of two */
    size_t n;
} map;

static void map_free(map *m) { free(m->s); memset(m, 0, sizeof *m); }

static slot *map_find(const map *m, uint64_t key) {
    if (!m->cap) return NULL;
    for (size_t i = mix64(key) & (m->cap - 1);; i = (i + 1) & (m->cap - 1)) {
        if (m->s[i].key == key) return &m->s[i];
        if (m->s[i].key == 0) return NULL;
    }
}

static slot *map_put_raw(slot *s, size_t cap, uint64_t key) {
    for (size_t i = mix64(key) & (cap - 1);; i = (i + 1) & (cap - 1))
        if (s[i].key == key || s[i].key == 0) return &s[i];
}

static int map_grow(map *m, size_t want) {
    size_t cap = m->cap ? m->cap : 64;
    while (cap < want * 2) cap *= 2;
    if (cap == m->cap) return 0;
    slot *ns = calloc(cap, sizeof *ns);
    if (!ns) return -1;
    for (size_t i = 0; i < m->cap; i++)
        if (m->s[i].key) *map_put_raw(ns, cap, m->s[i].key) = m->s[i];
    free(m->s);
    m->s = ns;
    m->cap = cap;
    return 0;
}

static slot *map_insert(map *m, uint64_t key) {
    slot *f = map_find(m, key);
    if (f) return f;
    if (map_grow(m, m->n + 1) != 0) return NULL;
    slot *s = map_put_raw(m->s, m->cap, key);
    memset(s, 0, sizeof *s);
    s->key = key;
    m->n++;
    return s;
}

/* Keep only the slots `keep` accepts (rehashes in place). */
static void map_filter(map *m, int (*keep)(const slot *, void *), void *ctx,
                       void (*dropped)(const slot *, void *)) {
    if (!m->cap) return;
    slot *old = m->s;
    size_t cap = m->cap;
    slot *ns = calloc(cap, sizeof *ns);
    if (!ns) return;                    /* keep everything; try again later */
    m->n = 0;
    for (size_t i = 0; i < cap; i++) {
        if (!old[i].key) continue;
        if (keep(&old[i], ctx)) { *map_put_raw(ns, cap, old[i].key) = old[i]; m->n++; }
        else if (dropped) dropped(&old[i], ctx);
    }
    free(old);
    m->s = ns;
}

/* ---- host side ---- */

/* Blobs unused for this many frames are dropped from the worker. */
#define BLOB_KEEP_FRAMES 120
/* How often (in frames) to look for blobs to drop. */
#define BLOB_SWEEP_FRAMES 30

struct rt_blob_set {
    map have;           /* blob id -> a = last frame used */
    map ptrs;           /* (pointer, kind, count) -> a = id, b = epoch; ptr kept to verify */
    uint64_t last_sweep;
    uint32_t *drop;     /* scratch for a DROP message */
    size_t drop_cap;
    void *scratch;      /* UV extraction for skinned meshes */
    size_t scratch_cap;
};

rt_blob_set *rt_blob_set_create(void) { return calloc(1, sizeof(rt_blob_set)); }

void rt_blob_set_destroy(rt_blob_set *s) {
    if (!s) return;
    map_free(&s->have);
    map_free(&s->ptrs);
    free(s->drop);
    free(s->scratch);
    free(s);
}

static uint64_t content_id(int kind, const void *data, uint32_t count) {
    uint64_t id = rt_wire_hash(data, (size_t)count * rt_blob_elem_size(kind),
                               (uint64_t)kind * 0x100000001B3ull + count);
    return id ? id : 1;
}

/* Make sure the worker has this blob; returns its id (0 for none). */
static uint64_t send_blob(rt_wire_encoder *e, int kind, const void *data,
                          uint32_t count, uint64_t id) {
    if (!data || count == 0) return 0;
    if (!id) id = content_id(kind, data, count);
    slot *s = map_find(&e->have->have, id);
    if (!s) {
        size_t start = net_msg_begin(e->blobs, RT_MSG_BLOB);
        net_put_u64(e->blobs, id);
        net_put_u8(e->blobs, (uint8_t)kind);
        net_put_u32(e->blobs, count);
        rt_wire_put_blob(e->blobs, kind, data, count);
        net_msg_end(e->blobs, start);
        e->bytes_new += (uint64_t)count * rt_blob_wire_size(kind);
        e->blobs_new++;
        s = map_insert(&e->have->have, id);
        if (!s) return id;          /* out of memory: resent next time */
    }
    s->a = e->seq;
    return id;
}

/* Borrowed buffers: hash once per (pointer, size), until the epoch moves. */
static uint64_t send_borrowed(rt_wire_encoder *e, int kind, const void *data,
                              uint32_t count, uint64_t epoch) {
    if (!data || count == 0) return 0;
    uint64_t key = mix64((uint64_t)(uintptr_t)data ^ mix64(((uint64_t)kind << 40) ^ count));
    if (!key) key = 1;
    slot *p = map_find(&e->have->ptrs, key);
    uint64_t id = 0;
    if (p && p->ptr == data && p->b == epoch) id = p->a;
    if (!id) {
        id = content_id(kind, data, count);
        p = map_insert(&e->have->ptrs, key);
        if (p) { p->ptr = data; p->a = id; p->b = epoch; }
    }
    return send_blob(e, kind, data, count, id);
}

/* A skinned mesh's triangles, independent of their order. */
static uint64_t triangle_set_id(const uint32_t *idx, uint32_t n) {
    uint64_t sum = 0, x = 0;
    for (uint32_t t = 0; t + 2 < n; t += 3) {
        uint64_t h = mix64(((uint64_t)idx[t] << 42) ^ ((uint64_t)idx[t + 1] << 21) ^ idx[t + 2]);
        sum += h;
        x ^= rotl64(h, 13);
    }
    uint64_t id = mix64(sum ^ rotl64(x, 7) ^ ((uint64_t)n << 1) ^ 0x5EED);
    return id ? id : 1;
}

typedef struct { uint64_t seq; net_wbuf *ids; } sweep_ctx;

static int keep_recent(const slot *s, void *ctx) {
    const sweep_ctx *c = ctx;
    return s->a + BLOB_KEEP_FRAMES >= c->seq;
}

static void collect_drop(const slot *s, void *ctx) {
    const sweep_ctx *c = ctx;
    net_put_u64(c->ids, s->key);
}

static int keep_ptr(const slot *s, void *ctx) {
    const map *have = ctx;
    return map_find(have, s->a) != NULL;   /* still on the worker */
}

static void sweep(rt_wire_encoder *e) {
    rt_blob_set *b = e->have;
    if (e->seq < b->last_sweep + BLOB_SWEEP_FRAMES) return;
    b->last_sweep = e->seq;
    size_t before = b->have.n;
    net_wbuf ids;
    net_wbuf_init(&ids);
    sweep_ctx c = { e->seq, &ids };
    map_filter(&b->have, keep_recent, &c, collect_drop);
    size_t n = before - b->have.n;
    if (n > 0 && net_wbuf_ok(&ids)) {
        size_t start = net_msg_begin(e->blobs, RT_MSG_DROP);
        net_put_u32(e->blobs, (uint32_t)n);
        net_put_bytes(e->blobs, ids.data, ids.len);
        net_msg_end(e->blobs, start);
    }
    net_wbuf_free(&ids);
    map_filter(&b->ptrs, keep_ptr, &b->have, NULL);
}

static void put_vec(net_wbuf *w, vector v) {
    net_put_f32(w, v.x); net_put_f32(w, v.y); net_put_f32(w, v.z);
}
static void put_color(net_wbuf *w, scene_color c) {
    net_put_u8(w, c.r); net_put_u8(w, c.g); net_put_u8(w, c.b);
}
static void put_tags(net_wbuf *w, const int *disc, const int *sphere) {
    for (int k = 0; k < SCENE_MAX_PORTAL_TRAVERSALS; k++) net_put_i32(w, disc[k]);
    for (int k = 0; k < SCENE_MAX_PORTAL_TRAVERSALS; k++) net_put_i32(w, sphere[k]);
}

static int mesh_is_skinned(const scene *s, const scene_mesh *m) {
    if (m->skin_index < 0 || m->skin_index >= s->skin_count) return 0;
    const scene_skin *sk = &s->skins[m->skin_index];
    return sk->bone_count > 0 && sk->vertex_count == m->vertex_count &&
           sk->rest_positions && sk->rest_normals && sk->influences && sk->bones;
}

void rt_wire_encode_frame(rt_wire_encoder *e, const scene *s,
                          const scene_camera *cam, const rt_viewport *vp,
                          int y0, int y1, unsigned gbuf_mask, int interlace,
                          uint64_t epoch) {
    net_wbuf *w = e->frame;
    e->bytes_new = 0;
    e->blobs_new = 0;
    sweep(e);

    net_put_u64(w, e->seq);
    net_put_i32(w, vp->width);
    net_put_i32(w, vp->height);
    net_put_f32(w, vp->fov);
    put_vec(w, cam->origin); put_vec(w, cam->forward);
    put_vec(w, cam->right);  put_vec(w, cam->up);
    net_put_i32(w, y0);
    net_put_i32(w, y1);
    net_put_u8(w, (uint8_t)gbuf_mask);
    net_put_i32(w, interlace);

    put_color(w, s->background);
    net_put_i32(w, s->background_tex_index);
    net_put_f32(w, s->ambient);

    net_put_u32(w, (uint32_t)s->sphere_count);
    for (int i = 0; i < s->sphere_count; i++) {
        const scene_sphere *p = &s->spheres[i];
        put_vec(w, p->center); net_put_f32(w, p->radius); net_put_i32(w, p->material);
        put_tags(w, p->portal_disc1, p->portal_sphere1);
    }
    net_put_u32(w, (uint32_t)s->plane_count);
    for (int i = 0; i < s->plane_count; i++) {
        const scene_plane *p = &s->planes[i];
        put_vec(w, p->normal); put_vec(w, p->point); net_put_i32(w, p->material);
    }
    net_put_u32(w, (uint32_t)s->disc_count);
    for (int i = 0; i < s->disc_count; i++) {
        const scene_disc *p = &s->discs[i];
        put_vec(w, p->center); put_vec(w, p->normal);
        net_put_f32(w, p->radius); net_put_i32(w, p->material);
    }
    net_put_u32(w, (uint32_t)s->cylinder_count);
    for (int i = 0; i < s->cylinder_count; i++) {
        const scene_cylinder *p = &s->cylinders[i];
        put_vec(w, p->center); put_vec(w, p->axis);
        net_put_f32(w, p->radius); net_put_f32(w, p->half_height); net_put_i32(w, p->material);
    }
    net_put_u32(w, (uint32_t)s->cone_count);
    for (int i = 0; i < s->cone_count; i++) {
        const scene_cone *p = &s->cones[i];
        put_vec(w, p->apex); put_vec(w, p->axis);
        net_put_f32(w, p->height); net_put_f32(w, p->radius); net_put_i32(w, p->material);
    }
    net_put_u32(w, (uint32_t)s->torus_count);
    for (int i = 0; i < s->torus_count; i++) {
        const scene_torus *p = &s->toruses[i];
        put_vec(w, p->center); put_vec(w, p->axis);
        net_put_f32(w, p->major_radius); net_put_f32(w, p->minor_radius);
        net_put_i32(w, p->material);
    }
    net_put_u32(w, (uint32_t)s->triangle_count);
    for (int i = 0; i < s->triangle_count; i++) {
        const scene_triangle *p = &s->triangles[i];
        put_vec(w, p->v0); put_vec(w, p->v1); put_vec(w, p->v2); net_put_i32(w, p->material);
    }
    net_put_u32(w, (uint32_t)s->box_count);
    for (int i = 0; i < s->box_count; i++) {
        const scene_box *p = &s->boxes[i];
        put_vec(w, p->center); put_vec(w, p->half_extents);
        put_vec(w, p->ux); put_vec(w, p->uy); put_vec(w, p->uz);
        net_put_i32(w, p->material);
    }
    net_put_u32(w, (uint32_t)s->light_count);
    for (int i = 0; i < s->light_count; i++) {
        put_vec(w, s->lights[i].direction); net_put_f32(w, s->lights[i].intensity);
        net_put_i32(w, s->lights[i].casts_shadows);
    }
    net_put_u32(w, (uint32_t)s->blackhole_count);
    for (int i = 0; i < s->blackhole_count; i++) {
        put_vec(w, s->blackholes[i].center); net_put_f32(w, s->blackholes[i].mass);
    }
    net_put_u32(w, (uint32_t)s->material_count);
    for (int i = 0; i < s->material_count; i++) {
        const scene_material *p = &s->materials[i];
        put_color(w, p->albedo); put_color(w, p->tex.color2);
        net_put_i32(w, (int32_t)p->tex.kind); net_put_f32(w, p->tex.scale);
        net_put_i32(w, p->tex.index); net_put_f32(w, p->reflectivity);
        net_put_i32(w, p->unlit); net_put_i32(w, p->portal_index);
        net_put_i32(w, p->no_shadow);
        for (int k = 0; k < 16; k++) net_put_f32(w, p->world_to_obj.m[k]);
        net_put_i32(w, (int32_t)p->bump.kind); net_put_f32(w, p->bump.strength);
        net_put_f32(w, p->bump.scale); net_put_f32(w, p->bump.time);
    }
    net_put_u32(w, (uint32_t)s->portal_count);
    for (int i = 0; i < s->portal_count; i++) {
        const scene_portal *p = &s->portals[i];
        net_put_i32(w, (int32_t)p->kind);
        put_vec(w, p->target_position); put_vec(w, p->target_normal);
        net_put_i32(w, (int32_t)p->partner_kind); net_put_i32(w, p->partner_index);
    }
    net_put_u32(w, (uint32_t)s->texture_count);
    for (int i = 0; i < s->texture_count; i++) {
        const scene_texture *t = &s->textures[i];
        int ok = t->pixels && t->width > 0 && t->height > 0;
        net_put_i32(w, ok ? t->width : 0);
        net_put_i32(w, ok ? t->height : 0);
        net_put_u64(w, ok ? send_borrowed(e, RT_BLOB_U32, t->pixels,
                                          (uint32_t)(t->width * t->height), epoch) : 0);
    }
    net_put_u32(w, (uint32_t)s->sprite_count);
    for (int i = 0; i < s->sprite_count; i++) {
        const scene_sprite *p = &s->sprites[i];
        put_vec(w, p->position); put_vec(w, p->direction);
        net_put_f32(w, p->width); net_put_f32(w, p->height);
        int n = p->frames ? p->frame_count : 0;
        net_put_i32(w, n);
        for (int f = 0; f < n; f++) {
            const scene_frame *fr = &p->frames[f];
            int ok = fr->pixels && fr->width > 0 && fr->height > 0;
            net_put_i32(w, ok ? fr->width : 0);
            net_put_i32(w, ok ? fr->height : 0);
            net_put_u64(w, ok ? send_borrowed(e, RT_BLOB_U32, fr->pixels,
                                              (uint32_t)(fr->width * fr->height), epoch) : 0);
        }
    }
    net_put_u32(w, (uint32_t)s->heightfield_count);
    for (int i = 0; i < s->heightfield_count; i++) {
        const scene_heightfield *p = &s->heightfields[i];
        int ok = p->rows > 1 && p->cols > 1;
        uint32_t verts = ok ? (uint32_t)(p->rows * p->cols) : 0;
        uint32_t cells = ok ? (uint32_t)((p->rows - 1) * (p->cols - 1)) : 0;
        net_put_i32(w, ok ? p->rows : 0); net_put_i32(w, ok ? p->cols : 0);
        net_put_f32(w, p->world_width); net_put_f32(w, p->world_depth);
        net_put_f32(w, p->origin_x); net_put_f32(w, p->origin_z);
        net_put_f32(w, p->max_height); net_put_i32(w, p->material);
        net_put_u64(w, send_borrowed(e, RT_BLOB_F32, p->heights, verts, epoch));
        net_put_u64(w, send_borrowed(e, RT_BLOB_U8, p->colors, cells * 3, epoch));
        net_put_u64(w, send_borrowed(e, RT_BLOB_F32, p->normals, verts * 3, epoch));
    }
    net_put_u32(w, (uint32_t)s->node_count);
    for (int i = 0; i < s->node_count; i++) {
        const scene_node *p = &s->nodes[i];
        put_vec(w, p->transform.position); put_vec(w, p->transform.rotation);
        put_vec(w, p->transform.scale);
        net_put_i32(w, p->mesh_index); net_put_i32(w, p->parent_index);
    }
    net_put_u32(w, (uint32_t)s->skin_count);
    for (int i = 0; i < s->skin_count; i++) {
        const scene_skin *p = &s->skins[i];
        int ok = p->bones && p->bone_count > 0 && p->vertex_count > 0 &&
                 p->influences && p->rest_positions && p->rest_normals;
        uint32_t nv = ok ? (uint32_t)p->vertex_count : 0;
        net_put_i32(w, ok ? p->bone_count : 0);
        net_put_i32(w, (int32_t)nv);
        net_put_i32(w, p->owning_node_index);
        net_put_u64(w, ok ? send_blob(e, RT_BLOB_BONES, p->bones, (uint32_t)p->bone_count, 0) : 0);
        net_put_u64(w, send_blob(e, RT_BLOB_INFLUENCES, ok ? p->influences : NULL, nv, 0));
        net_put_u64(w, send_blob(e, RT_BLOB_VECTORS, ok ? p->rest_positions : NULL, nv, 0));
        net_put_u64(w, send_blob(e, RT_BLOB_VECTORS, ok ? p->rest_normals : NULL, nv, 0));
    }
    net_put_u32(w, (uint32_t)s->mesh_count);
    for (int i = 0; i < s->mesh_count; i++) {
        const scene_mesh *m = &s->meshes[i];
        int ok = m->vertices && m->indices && m->vertex_count > 0 && m->index_count > 0;
        uint32_t nv = ok ? (uint32_t)m->vertex_count : 0;
        uint32_t ni = ok ? (uint32_t)m->index_count : 0;
        int skinned = ok && mesh_is_skinned(s, m);
        net_put_i32(w, (int32_t)nv);
        net_put_i32(w, (int32_t)ni);
        net_put_i32(w, m->material_index);
        put_vec(w, m->bounds_center); net_put_f32(w, m->bounds_radius);
        net_put_i32(w, m->skin_index);
        put_tags(w, m->portal_disc1, m->portal_sphere1);
        net_put_u8(w, (uint8_t)skinned);
        if (skinned) {
            /* Texture coordinates only; positions and normals come from
             * skinning the rest pose on the worker. */
            rt_blob_set *b = e->have;
            size_t need = (size_t)nv * 8;
            if (b->scratch_cap < need) {
                void *g = realloc(b->scratch, need);
                if (g) { b->scratch = g; b->scratch_cap = need; }
            }
            uint64_t uv_id = 0;
            if (b->scratch_cap >= need) {
                float *uv = b->scratch;
                for (uint32_t v = 0; v < nv; v++) {
                    uv[2 * v] = m->vertices[v].u;
                    uv[2 * v + 1] = m->vertices[v].v;
                }
                uv_id = send_blob(e, RT_BLOB_UVS, uv, nv, 0);
            }
            net_put_u64(w, uv_id);
            net_put_u64(w, send_blob(e, RT_BLOB_U32, m->indices, ni,
                                     triangle_set_id(m->indices, ni)));
            net_put_u64(w, 0);
        } else {
            net_put_u64(w, send_blob(e, RT_BLOB_VERTICES, ok ? m->vertices : NULL, nv, 0));
            net_put_u64(w, send_blob(e, RT_BLOB_U32, ok ? m->indices : NULL, ni, 0));
            int bvh = ok && m->accel && m->accel_count > 0 && m->skin_index < 0;
            net_put_u64(w, bvh ? send_blob(e, RT_BLOB_BVH, m->accel,
                                           (uint32_t)m->accel_count, 0) : 0);
        }
    }
}

/* ---- worker side ---- */

typedef struct {
    int      kind;
    uint32_t count;
    void    *data;
} blob;

typedef struct {
    uint64_t vid, iid, bvh_id;   /* what the buffers below were built from */
    int      skinned;
    int      nv, ni;
} mesh_slot;

struct rt_wire_decoder {
    map    blobs;               /* id -> ptr = blob* */
    size_t blob_bytes;
    scene  s;                   /* arrays owned here, see free_scene */
    mesh_slot *slots;
    int    slot_cap;
    scene_frame *frames;        /* sprite frames, all sprites */
    int    frame_cap;
};

rt_wire_decoder *rt_wire_decoder_create(void) {
    rt_wire_decoder *d = calloc(1, sizeof *d);
    if (d) d->s.background_tex_index = -1;
    return d;
}

static void free_blob(const slot *s, void *ctx) {
    rt_wire_decoder *d = ctx;
    blob *b = (blob *)(uintptr_t)s->ptr;
    if (!b) return;
    d->blob_bytes -= (size_t)b->count * rt_blob_elem_size(b->kind);
    free(b->data);
    free(b);
}

static void free_mesh(scene_mesh *m) {
    free(m->vertices); free(m->indices); free(m->accel);
    m->vertices = NULL; m->indices = NULL; m->accel = NULL;
    m->accel_count = 0;
}

void rt_wire_decoder_destroy(rt_wire_decoder *d) {
    if (!d) return;
    for (size_t i = 0; i < d->blobs.cap; i++)
        if (d->blobs.s[i].key) free_blob(&d->blobs.s[i], d);
    map_free(&d->blobs);
    scene *s = &d->s;
    for (int i = 0; i < s->mesh_capacity; i++) free_mesh(&s->meshes[i]);
    free(s->spheres); free(s->planes); free(s->discs); free(s->cylinders);
    free(s->cones); free(s->toruses); free(s->triangles); free(s->boxes);
    free(s->sprites); free(s->heightfields); free(s->lights); free(s->blackholes);
    free(s->materials); free(s->portals); free(s->textures); free(s->meshes);
    free(s->skins); free(s->nodes);
    free(d->slots);
    free(d->frames);
    free(d);
}

size_t rt_wire_decoder_bytes(const rt_wire_decoder *d) { return d->blob_bytes; }

int rt_wire_decode_blob(rt_wire_decoder *d, const uint8_t *payload, size_t len) {
    net_rbuf r;
    net_rbuf_init(&r, payload, len);
    uint64_t id = net_get_u64(&r);
    int kind = net_get_u8(&r);
    uint32_t count = net_get_u32(&r);
    if (!net_rbuf_ok(&r) || id == 0 || kind <= 0 || kind >= RT_BLOB_KIND_MAX || count == 0)
        return -1;
    void *data = rt_wire_get_blob(&r, kind, count);
    if (!data || net_rbuf_remaining(&r) != 0) { free(data); return -1; }
    blob *b = malloc(sizeof *b);
    slot *s = b ? map_insert(&d->blobs, id) : NULL;
    if (!s) { free(b); free(data); return -1; }
    if (s->ptr) free_blob(s, d);               /* resent: replace */
    b->kind = kind; b->count = count; b->data = data;
    s->ptr = b;
    d->blob_bytes += (size_t)count * rt_blob_elem_size(kind);
    return 0;
}

static int keep_unmarked(const slot *s, void *ctx) { (void)ctx; return s->b == 0; }

int rt_wire_decode_drop(rt_wire_decoder *d, const uint8_t *payload, size_t len) {
    net_rbuf r;
    net_rbuf_init(&r, payload, len);
    uint32_t n = net_get_u32(&r);
    if (!net_rbuf_ok(&r) || (uint64_t)n * 8 != net_rbuf_remaining(&r)) return -1;
    /* Mark the slots, then filter them out in one pass. */
    for (uint32_t i = 0; i < n; i++) {
        slot *s = map_find(&d->blobs, net_get_u64(&r));
        if (s) s->b = 1;
    }
    map_filter(&d->blobs, keep_unmarked, d, free_blob);
    return 0;
}

/* ---- worker side: rebuilding the scene from a FRAME ---- */

/* Limits on counts in a FRAME, so a bad message can't make the worker
 * allocate without bound. Generous for anything an app renders live. */
#define MAX_ITEMS (1 << 22)

static vector get_vec(net_rbuf *r) {
    vector v;
    v.x = net_get_f32(r); v.y = net_get_f32(r); v.z = net_get_f32(r);
    return v;
}
static scene_color get_color(net_rbuf *r) {
    scene_color c;
    c.r = net_get_u8(r); c.g = net_get_u8(r); c.b = net_get_u8(r);
    return c;
}
static void get_tags(net_rbuf *r, int *disc, int *sphere) {
    for (int k = 0; k < SCENE_MAX_PORTAL_TRAVERSALS; k++) disc[k] = net_get_i32(r);
    for (int k = 0; k < SCENE_MAX_PORTAL_TRAVERSALS; k++) sphere[k] = net_get_i32(r);
}

/* Read a count and make room for that many items in *arr. */
static int get_count(net_rbuf *r, void **arr, int *cap, size_t item, int min_wire) {
    uint32_t n = net_get_u32(r);
    if (!net_rbuf_ok(r) || n > MAX_ITEMS ||
        (uint64_t)n * (uint64_t)min_wire > net_rbuf_remaining(r)) {
        net_rbuf_fail(r);
        return -1;
    }
    if ((int)n > *cap) {
        void *g = realloc(*arr, (size_t)n * item);
        if (!g) { net_rbuf_fail(r); return -1; }
        *arr = g;
        *cap = (int)n;
    }
    return (int)n;
}

#define GET_COUNT(r, field, cap, minw) \
    get_count((r), (void **)&(field), &(cap), sizeof *(field), (minw))

/* The blob with this id, of this kind and element count; NULL for id 0. */
static const blob *find_blob(rt_wire_decoder *d, uint64_t id, int kind, uint32_t count,
                             int *missing) {
    if (!id) return NULL;
    slot *s = map_find(&d->blobs, id);
    const blob *b = s ? s->ptr : NULL;
    if (!b || b->kind != kind || b->count != count) { *missing = 1; return NULL; }
    return b;
}

static void *dup_blob(const blob *b) {
    size_t n = (size_t)b->count * rt_blob_elem_size(b->kind);
    void *p = malloc(n);
    if (p) memcpy(p, b->data, n);
    return p;
}

static int fail(char *err, size_t n, const char *why) {
    if (err && n) {
        size_t l = strlen(why);
        if (l >= n) l = n - 1;
        memcpy(err, why, l);
        err[l] = 0;
    }
    return -1;
}

int rt_wire_decode_frame(rt_wire_decoder *d, const uint8_t *payload, size_t len,
                         rt_wire_frame *out, char *err, size_t err_size) {
    net_rbuf rb, *r = &rb;
    net_rbuf_init(r, payload, len);
    scene *s = &d->s;
    int missing = 0;

    out->seq = net_get_u64(r);
    out->viewport.width = net_get_i32(r);
    out->viewport.height = net_get_i32(r);
    out->viewport.fov = net_get_f32(r);
    out->camera.origin = get_vec(r); out->camera.forward = get_vec(r);
    out->camera.right = get_vec(r);  out->camera.up = get_vec(r);
    out->y0 = net_get_i32(r);
    out->y1 = net_get_i32(r);
    out->gbuf_mask = net_get_u8(r);
    out->interlace = net_get_i32(r);
    out->scene = s;
    if (!net_rbuf_ok(r)) return fail(err, err_size, "truncated frame header");
    if (out->viewport.width <= 0 || out->viewport.height <= 0 ||
        out->viewport.width > 16384 || out->viewport.height > 16384 ||
        out->y0 < 0 || out->y1 > out->viewport.height || out->y0 > out->y1)
        return fail(err, err_size, "bad viewport or band");

    s->background = get_color(r);
    s->background_tex_index = net_get_i32(r);
    s->ambient = net_get_f32(r);

    int n;
    if ((n = GET_COUNT(r, s->spheres, s->sphere_capacity, 24)) < 0) goto bad;
    s->sphere_count = n;
    for (int i = 0; i < n; i++) {
        scene_sphere *p = &s->spheres[i];
        p->center = get_vec(r); p->radius = net_get_f32(r); p->material = net_get_i32(r);
        get_tags(r, p->portal_disc1, p->portal_sphere1);
    }
    if ((n = GET_COUNT(r, s->planes, s->plane_capacity, 28)) < 0) goto bad;
    s->plane_count = n;
    for (int i = 0; i < n; i++) {
        scene_plane *p = &s->planes[i];
        p->normal = get_vec(r); p->point = get_vec(r); p->material = net_get_i32(r);
    }
    if ((n = GET_COUNT(r, s->discs, s->disc_capacity, 32)) < 0) goto bad;
    s->disc_count = n;
    for (int i = 0; i < n; i++) {
        scene_disc *p = &s->discs[i];
        p->center = get_vec(r); p->normal = get_vec(r);
        p->radius = net_get_f32(r); p->material = net_get_i32(r);
    }
    if ((n = GET_COUNT(r, s->cylinders, s->cylinder_capacity, 36)) < 0) goto bad;
    s->cylinder_count = n;
    for (int i = 0; i < n; i++) {
        scene_cylinder *p = &s->cylinders[i];
        p->center = get_vec(r); p->axis = get_vec(r);
        p->radius = net_get_f32(r); p->half_height = net_get_f32(r); p->material = net_get_i32(r);
    }
    if ((n = GET_COUNT(r, s->cones, s->cone_capacity, 36)) < 0) goto bad;
    s->cone_count = n;
    for (int i = 0; i < n; i++) {
        scene_cone *p = &s->cones[i];
        p->apex = get_vec(r); p->axis = get_vec(r);
        p->height = net_get_f32(r); p->radius = net_get_f32(r); p->material = net_get_i32(r);
    }
    if ((n = GET_COUNT(r, s->toruses, s->torus_capacity, 36)) < 0) goto bad;
    s->torus_count = n;
    for (int i = 0; i < n; i++) {
        scene_torus *p = &s->toruses[i];
        p->center = get_vec(r); p->axis = get_vec(r);
        p->major_radius = net_get_f32(r); p->minor_radius = net_get_f32(r);
        p->material = net_get_i32(r);
    }
    if ((n = GET_COUNT(r, s->triangles, s->triangle_capacity, 40)) < 0) goto bad;
    s->triangle_count = n;
    for (int i = 0; i < n; i++) {
        scene_triangle *p = &s->triangles[i];
        p->v0 = get_vec(r); p->v1 = get_vec(r); p->v2 = get_vec(r); p->material = net_get_i32(r);
    }
    if ((n = GET_COUNT(r, s->boxes, s->box_capacity, 64)) < 0) goto bad;
    s->box_count = n;
    for (int i = 0; i < n; i++) {
        scene_box *p = &s->boxes[i];
        p->center = get_vec(r); p->half_extents = get_vec(r);
        p->ux = get_vec(r); p->uy = get_vec(r); p->uz = get_vec(r);
        p->material = net_get_i32(r);
    }
    if ((n = GET_COUNT(r, s->lights, s->light_capacity, 20)) < 0) goto bad;
    s->light_count = n;
    for (int i = 0; i < n; i++) {
        s->lights[i].direction = get_vec(r); s->lights[i].intensity = net_get_f32(r);
        s->lights[i].casts_shadows = net_get_i32(r);
    }
    if ((n = GET_COUNT(r, s->blackholes, s->blackhole_capacity, 16)) < 0) goto bad;
    s->blackhole_count = n;
    for (int i = 0; i < n; i++) {
        s->blackholes[i].center = get_vec(r); s->blackholes[i].mass = net_get_f32(r);
    }
    if ((n = GET_COUNT(r, s->materials, s->material_capacity, 114)) < 0) goto bad;
    s->material_count = n;
    for (int i = 0; i < n; i++) {
        scene_material *p = &s->materials[i];
        p->albedo = get_color(r); p->tex.color2 = get_color(r);
        p->tex.kind = (scene_tex_kind)net_get_i32(r); p->tex.scale = net_get_f32(r);
        p->tex.index = net_get_i32(r); p->reflectivity = net_get_f32(r);
        p->unlit = net_get_i32(r); p->portal_index = net_get_i32(r);
        p->no_shadow = net_get_i32(r);
        for (int k = 0; k < 16; k++) p->world_to_obj.m[k] = net_get_f32(r);
        p->bump.kind = (scene_bump_kind)net_get_i32(r); p->bump.strength = net_get_f32(r);
        p->bump.scale = net_get_f32(r); p->bump.time = net_get_f32(r);
    }
    if ((n = GET_COUNT(r, s->portals, s->portal_capacity, 36)) < 0) goto bad;
    s->portal_count = n;
    for (int i = 0; i < n; i++) {
        scene_portal *p = &s->portals[i];
        p->kind = (scene_portal_kind)net_get_i32(r);
        p->target_position = get_vec(r); p->target_normal = get_vec(r);
        p->partner_kind = (scene_primitive_kind)net_get_i32(r);
        p->partner_index = net_get_i32(r);
    }
    if ((n = GET_COUNT(r, s->textures, s->texture_capacity, 16)) < 0) goto bad;
    s->texture_count = n;
    for (int i = 0; i < n; i++) {
        scene_texture *t = &s->textures[i];
        int tw = net_get_i32(r), th = net_get_i32(r);
        uint64_t id = net_get_u64(r);
        if (tw < 0 || th < 0 || (int64_t)tw * th > MAX_ITEMS * 16) goto bad;
        const blob *b = find_blob(d, id, RT_BLOB_U32, (uint32_t)(tw * th), &missing);
        t->pixels = b ? b->data : NULL;
        t->width = b ? tw : 0;
        t->height = b ? th : 0;
    }

    /* Sprites: their frames go in one shared array, linked up after. */
    if ((n = GET_COUNT(r, s->sprites, s->sprite_capacity, 36)) < 0) goto bad;
    s->sprite_count = n;
    int nframes = 0;
    for (int i = 0; i < n; i++) {
        scene_sprite *p = &s->sprites[i];
        p->position = get_vec(r); p->direction = get_vec(r);
        p->width = net_get_f32(r); p->height = net_get_f32(r);
        int fc = net_get_i32(r);
        if (fc < 0 || fc > 4096 || (uint64_t)fc * 16 > net_rbuf_remaining(r)) goto bad;
        if (nframes + fc > d->frame_cap) {
            int cap = (nframes + fc) * 2;
            scene_frame *g = realloc(d->frames, sizeof *g * (size_t)cap);
            if (!g) goto bad;
            d->frames = g;
            d->frame_cap = cap;
        }
        p->frame_count = fc;
        p->frames = (scene_frame *)(uintptr_t)nframes;   /* start, linked below */
        for (int f = 0; f < fc; f++) {
            scene_frame *fr = &d->frames[nframes + f];
            int fw = net_get_i32(r), fh = net_get_i32(r);
            uint64_t id = net_get_u64(r);
            if (fw < 0 || fh < 0 || (int64_t)fw * fh > MAX_ITEMS * 16) goto bad;
            const blob *b = find_blob(d, id, RT_BLOB_U32, (uint32_t)(fw * fh), &missing);
            fr->pixels = b ? b->data : NULL;
            fr->width = b ? fw : 0;
            fr->height = b ? fh : 0;
        }
        nframes += fc;
    }
    for (int i = 0; i < n; i++)
        s->sprites[i].frames = s->sprites[i].frame_count
                             ? d->frames + (uintptr_t)s->sprites[i].frames : NULL;

    if ((n = GET_COUNT(r, s->heightfields, s->heightfield_capacity, 56)) < 0) goto bad;
    s->heightfield_count = n;
    for (int i = 0; i < n; i++) {
        scene_heightfield *p = &s->heightfields[i];
        p->rows = net_get_i32(r); p->cols = net_get_i32(r);
        p->world_width = net_get_f32(r); p->world_depth = net_get_f32(r);
        p->origin_x = net_get_f32(r); p->origin_z = net_get_f32(r);
        p->max_height = net_get_f32(r); p->material = net_get_i32(r);
        uint64_t hid = net_get_u64(r), cid = net_get_u64(r), nid = net_get_u64(r);
        if (p->rows < 0 || p->cols < 0 || (int64_t)p->rows * p->cols > MAX_ITEMS) goto bad;
        uint32_t verts = (p->rows > 1 && p->cols > 1) ? (uint32_t)(p->rows * p->cols) : 0;
        uint32_t cells = verts ? (uint32_t)((p->rows - 1) * (p->cols - 1)) : 0;
        const blob *hb = find_blob(d, hid, RT_BLOB_F32, verts, &missing);
        const blob *cb = find_blob(d, cid, RT_BLOB_U8, cells * 3, &missing);
        const blob *nb = find_blob(d, nid, RT_BLOB_F32, verts * 3, &missing);
        p->heights = hb ? hb->data : NULL;
        p->colors = cb ? cb->data : NULL;
        p->normals = nb ? nb->data : NULL;
        if (!p->heights) p->rows = p->cols = 0;   /* nothing to draw */
    }

    if ((n = GET_COUNT(r, s->nodes, s->node_capacity, 44)) < 0) goto bad;
    s->node_count = n;
    for (int i = 0; i < n; i++) {
        scene_node *p = &s->nodes[i];
        p->name[0] = 0;
        p->transform.position = get_vec(r); p->transform.rotation = get_vec(r);
        p->transform.scale = get_vec(r);
        p->mesh_index = net_get_i32(r); p->parent_index = net_get_i32(r);
        /* World transforms are resolved in one forward pass. */
        if (p->parent_index >= i) p->parent_index = -1;
    }

    /* Skins point straight into the blob cache (never written to). */
    if ((n = GET_COUNT(r, s->skins, s->skin_capacity, 44)) < 0) goto bad;
    s->skin_count = n;
    for (int i = 0; i < n; i++) {
        scene_skin *p = &s->skins[i];
        int nb = net_get_i32(r), nv = net_get_i32(r);
        p->owning_node_index = net_get_i32(r);
        uint64_t bid = net_get_u64(r), iid = net_get_u64(r);
        uint64_t pid = net_get_u64(r), qid = net_get_u64(r);
        if (nb < 0 || nv < 0) goto bad;
        const blob *bb = find_blob(d, bid, RT_BLOB_BONES, (uint32_t)nb, &missing);
        const blob *ib = find_blob(d, iid, RT_BLOB_INFLUENCES, (uint32_t)nv, &missing);
        const blob *pb = find_blob(d, pid, RT_BLOB_VECTORS, (uint32_t)nv, &missing);
        const blob *qb = find_blob(d, qid, RT_BLOB_VECTORS, (uint32_t)nv, &missing);
        int ok = bb && ib && pb && qb;
        p->bones = ok ? bb->data : NULL;
        p->bone_count = ok ? nb : 0;
        p->influences = ok ? ib->data : NULL;
        p->vertex_count = ok ? nv : 0;
        p->rest_positions = ok ? pb->data : NULL;
        p->rest_normals = ok ? qb->data : NULL;
        if (ok) {   /* bone indices must stay inside the skeleton */
            for (int b = 0; b < nb; b++) {
                int ni = p->bones[b].bone_node_index;
                if (ni >= s->node_count) p->bones[b].bone_node_index = -1;
            }
        }
    }

    /* Meshes keep their buffers (and BVH) while their blobs don't change. */
    int old_meshes = s->mesh_count;
    int mcap = s->mesh_capacity;
    if ((n = GET_COUNT(r, s->meshes, s->mesh_capacity, 89)) < 0) goto bad;
    if (s->mesh_capacity > mcap)        /* new slots start empty */
        memset(s->meshes + mcap, 0, sizeof *s->meshes * (size_t)(s->mesh_capacity - mcap));
    if (s->mesh_capacity > d->slot_cap) {
        mesh_slot *g = realloc(d->slots, sizeof *g * (size_t)s->mesh_capacity);
        if (!g) goto bad;
        memset(g + d->slot_cap, 0, sizeof *g * (size_t)(s->mesh_capacity - d->slot_cap));
        d->slots = g;
        d->slot_cap = s->mesh_capacity;
    }
    for (int i = n; i < old_meshes; i++) {   /* meshes that went away */
        free_mesh(&s->meshes[i]);
        memset(&d->slots[i], 0, sizeof d->slots[i]);
    }
    s->mesh_count = n;
    for (int i = 0; i < n; i++) {
        scene_mesh *m = &s->meshes[i];
        mesh_slot *sl = &d->slots[i];
        int nv = net_get_i32(r), ni = net_get_i32(r);
        m->material_index = net_get_i32(r);
        m->bounds_center = get_vec(r); m->bounds_radius = net_get_f32(r);
        m->skin_index = net_get_i32(r);
        get_tags(r, m->portal_disc1, m->portal_sphere1);
        int skinned = net_get_u8(r);
        uint64_t vid = net_get_u64(r), iid = net_get_u64(r), bvh_id = net_get_u64(r);
        if (!net_rbuf_ok(r) || nv < 0 || ni < 0) goto bad;

        if (sl->vid == vid && sl->iid == iid && sl->bvh_id == bvh_id &&
            sl->skinned == skinned && sl->nv == nv && sl->ni == ni && vid) {
            m->vertex_count = nv;           /* unchanged: keep everything */
            m->index_count = ni;
            continue;
        }
        free_mesh(m);
        memset(sl, 0, sizeof *sl);
        m->vertex_count = m->index_count = 0;
        const blob *ib = find_blob(d, iid, RT_BLOB_U32, (uint32_t)ni, &missing);
        const blob *vb = skinned ? find_blob(d, vid, RT_BLOB_UVS, (uint32_t)nv, &missing)
                                 : find_blob(d, vid, RT_BLOB_VERTICES, (uint32_t)nv, &missing);
        if (!ib || !vb) continue;
        const uint32_t *idx = ib->data;
        int bad_index = 0;
        for (int k = 0; k < ni; k++) bad_index |= idx[k] >= (uint32_t)nv;
        if (bad_index) goto bad;

        m->indices = dup_blob(ib);
        if (skinned) {
            /* Rest pose plus texture coordinates; skinning overwrites
             * positions and normals before every render. */
            const scene_skin *sk = (m->skin_index >= 0 && m->skin_index < s->skin_count)
                                 ? &s->skins[m->skin_index] : NULL;
            m->vertices = malloc(sizeof *m->vertices * (size_t)nv);
            if (m->vertices) {
                const float *uv = vb->data;
                int rest = sk && sk->vertex_count == nv;
                for (int v = 0; v < nv; v++) {
                    m->vertices[v].position = rest ? sk->rest_positions[v] : (vector){0, 0, 0};
                    m->vertices[v].normal = rest ? sk->rest_normals[v] : (vector){0, 1, 0};
                    m->vertices[v].u = uv[2 * v];
                    m->vertices[v].v = uv[2 * v + 1];
                }
            }
        } else {
            m->vertices = dup_blob(vb);
            /* A BVH has any number of nodes, so it's found by id alone. */
            const blob *bb = NULL;
            if (bvh_id) {
                slot *bs = map_find(&d->blobs, bvh_id);
                bb = bs ? bs->ptr : NULL;
                if (!bb || bb->kind != RT_BLOB_BVH) { bb = NULL; missing = 1; }
            }
            if (bb) {
                /* Trust no node: children and triangle ranges must stay
                 * inside their arrays. */
                const rt_bvh_node *nodes = bb->data;
                int tris = ni / 3, nn = (int)bb->count, ok = 1;
                for (int k = 0; k < nn && ok; k++) {
                    const rt_bvh_node *bn = &nodes[k];
                    if (bn->tri_count > 0)
                        ok = bn->tri_start >= 0 && bn->tri_start + bn->tri_count <= tris;
                    else
                        ok = k + 1 < nn && bn->second_child_offset > 1 &&
                             k + bn->second_child_offset < nn;
                }
                if (!ok) goto bad;
                m->accel = dup_blob(bb);
                m->accel_count = m->accel ? nn : 0;
            }
        }
        if (!m->vertices || !m->indices) { free_mesh(m); goto oom; }
        m->vertex_count = nv;
        m->index_count = ni;
        sl->vid = vid; sl->iid = iid; sl->bvh_id = bvh_id;
        sl->skinned = skinned; sl->nv = nv; sl->ni = ni;
    }
    /* Node -> mesh links must point at real meshes. */
    for (int i = 0; i < s->node_count; i++)
        if (s->nodes[i].mesh_index >= s->mesh_count) s->nodes[i].mesh_index = -1;
    for (int i = 0; i < s->mesh_count; i++)
        if (s->meshes[i].skin_index >= s->skin_count) s->meshes[i].skin_index = -1;
    if (s->background_tex_index >= s->texture_count) s->background_tex_index = -1;

    if (!net_rbuf_ok(r) || net_rbuf_remaining(r) != 0) goto bad;
    if (missing) return fail(err, err_size, "frame names a blob the worker doesn't have");
    return 0;
bad:
    return fail(err, err_size, "malformed frame");
oom:
    return fail(err, err_size, "out of memory");
}

/* ---- bands ---- */

void rt_wire_put_band(net_wbuf *w, int width, int y0, int y1, unsigned mask,
                      const uint32_t *pixels, const rt_gbuffer *g) {
    size_t o = (size_t)y0 * (size_t)width, n = (size_t)(y1 - y0) * (size_t)width;
    put_words(w, pixels + o, n);
    if ((mask & RT_GBUF_ID) && g && g->object_id) {
        /* Object ids come in long runs (one per surface): run-length. */
        size_t at = w->len;
        net_put_u32(w, 0);
        uint32_t runs = 0;
        for (size_t i = 0; i < n;) {
            uint32_t v = g->object_id[o + i], len = 1;
            while (i + len < n && g->object_id[o + i + len] == v) len++;
            net_put_u32(w, len);
            net_put_u32(w, v);
            runs++;
            i += len;
        }
        net_patch_u32(w, at, runs);
    }
    if ((mask & RT_GBUF_DEPTH) && g && g->depth) put_words(w, g->depth + o, n);
    if ((mask & RT_GBUF_NORMAL) && g && g->normal) put_words(w, g->normal + 3 * o, 3 * n);
}

int rt_wire_get_band(net_rbuf *r, int width, int y0, int y1, unsigned mask,
                     uint32_t *pixels, rt_gbuffer *g) {
    size_t o = (size_t)y0 * (size_t)width, n = (size_t)(y1 - y0) * (size_t)width;
    if (n * 4 > net_rbuf_remaining(r)) return -1;
    get_words(r, pixels + o, n);
    if (mask & RT_GBUF_ID) {
        uint32_t runs = net_get_u32(r);
        size_t i = 0;
        for (uint32_t k = 0; k < runs && net_rbuf_ok(r); k++) {
            uint32_t len = net_get_u32(r), v = net_get_u32(r);
            if (len > n - i) return -1;
            if (g && g->object_id)
                for (uint32_t j = 0; j < len; j++) g->object_id[o + i + j] = v;
            i += len;
        }
        if (i != n) return -1;
    }
    if (mask & RT_GBUF_DEPTH) {
        if (n * 4 > net_rbuf_remaining(r)) return -1;
        if (g && g->depth) get_words(r, g->depth + o, n);
        else (void)net_get_view(r, n * 4);
    }
    if (mask & RT_GBUF_NORMAL) {
        if (n * 12 > net_rbuf_remaining(r)) return -1;
        if (g && g->normal) get_words(r, g->normal + 3 * o, 3 * n);
        else (void)net_get_view(r, n * 12);
    }
    return net_rbuf_ok(r) ? 0 : -1;
}
