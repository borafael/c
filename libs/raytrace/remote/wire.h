/*
 * Remote rendering wire format, shared by the host side (remote
 * renderer) and the worker side (session). Internal to libraytrace.
 *
 * Messages, over a net_peer connection (service RT_REMOTE_SERVICE):
 *
 *   host -> worker
 *     BLOB   u64 id, u8 kind, u32 count, count elements
 *            A large buffer (texture pixels, mesh vertices, a BVH...),
 *            sent once; the worker caches it by id until DROP.
 *     DROP   u32 n, n x u64 id
 *     FRAME  u64 seq, the band to draw and the scene, with large
 *            buffers given by blob id (see wire.c for the layout)
 *
 *   worker -> host
 *     BAND   u64 seq, i32 y0, i32 y1, u8 gbuffer mask, f32 render ms,
 *            then the rows: colour, then each G-buffer channel asked for
 *     FAIL   u64 seq, str reason (the worker could not draw the band)
 *
 * The host knows which blobs the worker holds (it sent them, TCP keeps
 * them in order, and only the host drops them), so a FRAME never waits
 * for a round trip.
 *
 * Every field is written explicitly in little-endian order; no struct
 * ever goes on the wire as raw memory.
 */
#ifndef RT_REMOTE_WIRE_H
#define RT_REMOTE_WIRE_H

#include <stddef.h>
#include <stdint.h>

#include "net_buf.h"
#include "renderer.h"
#include "scene.h"
#include "viewport.h"

enum {
    RT_MSG_BLOB  = 1,
    RT_MSG_DROP  = 2,
    RT_MSG_FRAME = 3,
    RT_MSG_BAND  = 4,
    RT_MSG_FAIL  = 5,
};

/* What a blob holds; fixes its element size and the native type the
 * worker turns it into. */
enum {
    RT_BLOB_VERTICES   = 1,   /* scene_vertex: 8 x f32 */
    RT_BLOB_U32        = 2,   /* mesh indices, ARGB pixels */
    RT_BLOB_F32        = 3,   /* heightfield heights and normals */
    RT_BLOB_U8         = 4,   /* heightfield cell colours */
    RT_BLOB_VECTORS    = 5,   /* skin rest positions / normals: 3 x f32 */
    RT_BLOB_INFLUENCES = 6,   /* scene_skin_vertex: 4 x i32 + 4 x f32 */
    RT_BLOB_BONES      = 7,   /* scene_skin_bone: i32 + 16 x f32 */
    RT_BLOB_BVH        = 8,   /* rt_bvh_node: 6 x f32 + 4 x i32 */
    RT_BLOB_UVS        = 9,   /* skinned mesh texture coordinates: 2 x f32 */
    RT_BLOB_KIND_MAX
};

/* Native bytes per element of each blob kind. */
size_t rt_blob_elem_size(int kind);
/* Wire bytes per element. */
size_t rt_blob_wire_size(int kind);

/* G-buffer channels in a FRAME / BAND. */
#define RT_GBUF_ID      1u
#define RT_GBUF_DEPTH   2u
#define RT_GBUF_NORMAL  4u

/* 64-bit hash of raw memory (not cryptographic; ids only). */
uint64_t rt_wire_hash(const void *data, size_t n, uint64_t seed);

/* Append a blob's elements (native array of `count`) in wire form. */
void rt_wire_put_blob(net_wbuf *w, int kind, const void *native, uint32_t count);
/* Parse a blob's elements into a newly allocated native array. Returns
 * NULL on malformed input (or count == 0 with *out_count set to 0). */
void *rt_wire_get_blob(net_rbuf *r, int kind, uint32_t count);

/* ---- host side: encoding a frame ---- */

/* The blobs a worker holds, as the host tracks them. */
typedef struct rt_blob_set rt_blob_set;
rt_blob_set *rt_blob_set_create(void);
void         rt_blob_set_destroy(rt_blob_set *s);

typedef struct {
    rt_blob_set *have;       /* what the worker already has */
    net_wbuf    *blobs;      /* BLOB / DROP messages to send first */
    net_wbuf    *frame;      /* the FRAME payload */
    uint64_t     seq;
    uint64_t     bytes_new;  /* blob bytes added to `blobs` this frame */
    uint32_t     blobs_new;
} rt_wire_encoder;

/* Encode one band request: FRAME payload into enc->frame, plus BLOB
 * messages (framed with net_msg_begin/end) into enc->blobs for buffers
 * the worker doesn't have yet, and DROP messages for ones unused for a
 * while. `pointer_epoch` changes whenever the app says borrowed buffers
 * changed (rt_remote_buffers_changed). */
void rt_wire_encode_frame(rt_wire_encoder *enc, const scene *s,
                          const scene_camera *cam, const rt_viewport *vp,
                          int y0, int y1, unsigned gbuf_mask, int interlace,
                          uint64_t pointer_epoch);

/* ---- worker side: decoding ---- */

typedef struct rt_wire_decoder rt_wire_decoder;

rt_wire_decoder *rt_wire_decoder_create(void);
void             rt_wire_decoder_destroy(rt_wire_decoder *d);

/* BLOB and DROP messages. Return 0, or -1 if malformed. */
int rt_wire_decode_blob(rt_wire_decoder *d, const uint8_t *payload, size_t len);
int rt_wire_decode_drop(rt_wire_decoder *d, const uint8_t *payload, size_t len);

typedef struct {
    uint64_t     seq;
    rt_viewport  viewport;
    scene_camera camera;
    int          y0, y1;
    unsigned     gbuf_mask;
    int          interlace;
    scene       *scene;      /* owned by the decoder, valid until the next frame */
} rt_wire_frame;

/* Rebuild the worker's scene from a FRAME. Unchanged meshes keep their
 * buffers and BVH from the previous frame. Returns 0, or -1 with a
 * reason in err (malformed message, unknown blob, out of memory). */
int rt_wire_decode_frame(rt_wire_decoder *d, const uint8_t *payload, size_t len,
                         rt_wire_frame *out, char *err, size_t err_size);

/* Blob bytes held, for the worker's status line. */
size_t rt_wire_decoder_bytes(const rt_wire_decoder *d);

/* ---- bands ---- */

/* Append rows [y0, y1) of a full-frame buffer set in wire form. */
void rt_wire_put_band(net_wbuf *w, int width, int y0, int y1, unsigned mask,
                      const uint32_t *pixels, const rt_gbuffer *g);
/* Read rows [y0, y1) into full-frame buffers (channels the caller's
 * gbuf lacks are skipped). Returns 0, or -1 if malformed. */
int  rt_wire_get_band(net_rbuf *r, int width, int y0, int y1, unsigned mask,
                      uint32_t *pixels, rt_gbuffer *g);

#endif
