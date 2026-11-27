/*
 * Worker side of remote rendering. See session.h.
 */
#include "session.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "net_socket.h"
#include "wire.h"

struct rt_remote_session {
    rt_renderer     *local;
    rt_wire_decoder *dec;
    int              interlace;
    /* Full-frame buffers; only the band's rows are drawn and sent. */
    uint32_t        *pixels;
    uint32_t        *ids;
    float           *depth, *normal;
    size_t           cap;           /* pixels the buffers hold */
    rt_remote_session_stats stats;
};

rt_remote_session *rt_remote_session_create(rt_renderer *local) {
    if (!local || !rt_renderer_supports_bands(local)) return NULL;
    rt_remote_session *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->dec = rt_wire_decoder_create();
    if (!s->dec) { free(s); return NULL; }
    s->local = local;
    s->interlace = -1;
    return s;
}

static void free_buffers(rt_remote_session *s) {
    free(s->pixels); free(s->ids); free(s->depth); free(s->normal);
    s->pixels = NULL; s->ids = NULL; s->depth = NULL; s->normal = NULL;
    s->cap = 0;
}

void rt_remote_session_destroy(rt_remote_session *s) {
    if (!s) return;
    rt_wire_decoder_destroy(s->dec);
    free_buffers(s);
    free(s);
}

rt_remote_session_stats rt_remote_session_get_stats(const rt_remote_session *s) {
    rt_remote_session_stats st = s->stats;
    st.blob_bytes = rt_wire_decoder_bytes(s->dec);
    return st;
}

static int ensure_buffers(rt_remote_session *s, size_t n) {
    if (n <= s->cap) return 0;
    free_buffers(s);
    s->pixels = calloc(n, 4);
    s->ids = calloc(n, 4);
    s->depth = calloc(n, 4);
    s->normal = calloc(n, 12);
    if (!s->pixels || !s->ids || !s->depth || !s->normal) { free_buffers(s); return -1; }
    s->cap = n;
    return 0;
}

static double now_ms(void) { return (double)net_time_us() / 1000.0; }

static void send_fail(rt_remote_session *s, net_peer *p, uint64_t seq, const char *why) {
    size_t start;
    net_wbuf *w = net_peer_begin(p, RT_MSG_FAIL, &start);
    if (w) {
        net_put_u64(w, seq);
        net_put_str(w, why);
        net_peer_end(p, start);
    }
    s->stats.failed++;
    snprintf(s->stats.last_error, sizeof s->stats.last_error, "%s", why);
}

static int handle_frame(rt_remote_session *s, net_peer *p, const net_msg *msg) {
    rt_wire_frame f;
    char err[128];
    if (rt_wire_decode_frame(s->dec, msg->payload, msg->len, &f, err, sizeof err) != 0) {
        uint64_t seq = 0;
        if (msg->len >= 8) {
            net_rbuf r;
            net_rbuf_init(&r, msg->payload, msg->len);
            seq = net_get_u64(&r);
        }
        send_fail(s, p, seq, err);
        return 0;
    }
    size_t n = (size_t)f.viewport.width * (size_t)f.viewport.height;
    if (ensure_buffers(s, n) != 0) { send_fail(s, p, f.seq, "out of memory"); return 0; }
    if (f.interlace != s->interlace) {
        rt_renderer_set_interlace(s->local, f.interlace);
        s->interlace = f.interlace;
    }

    rt_gbuffer g = { s->ids, s->depth, s->normal };
    double t0 = now_ms();
    int rc = rt_renderer_render_band(s->local, f.scene, &f.camera, &f.viewport, s->pixels,
                                     f.gbuf_mask ? &g : NULL, f.y0, f.y1, 0);
    float ms = (float)(now_ms() - t0);
    if (rc != 0) { send_fail(s, p, f.seq, "local renderer failed"); return 0; }

    size_t start;
    net_wbuf *w = net_peer_begin(p, RT_MSG_BAND, &start);
    if (!w) return -1;
    net_put_u64(w, f.seq);
    net_put_i32(w, f.y0);
    net_put_i32(w, f.y1);
    net_put_u8(w, (uint8_t)f.gbuf_mask);
    net_put_f32(w, ms);
    rt_wire_put_band(w, f.viewport.width, f.y0, f.y1, f.gbuf_mask, s->pixels, &g);
    net_peer_end(p, start);

    s->stats.frames++;
    s->stats.render_ms = ms;
    s->stats.rows = f.y1 - f.y0;
    s->stats.width = f.viewport.width;
    s->stats.height = f.viewport.height;
    return 0;
}

int rt_remote_session_handle(rt_remote_session *s, net_peer *p, const net_msg *msg) {
    switch (msg->type) {
    case RT_MSG_BLOB:  return rt_wire_decode_blob(s->dec, msg->payload, msg->len);
    case RT_MSG_DROP:  return rt_wire_decode_drop(s->dec, msg->payload, msg->len);
    case RT_MSG_FRAME: return handle_frame(s, p, msg);
    default:           return -1;
    }
}

size_t rt_remote_welcome(uint8_t *out, size_t cap, const char *name, const char *devices) {
    net_wbuf w;
    net_wbuf_init(&w);
    net_put_str(&w, name ? name : "");
    net_put_str(&w, devices ? devices : "");
    size_t n = net_wbuf_ok(&w) && w.len <= cap ? w.len : 0;
    if (n) memcpy(out, w.data, n);
    net_wbuf_free(&w);
    return n;
}

size_t rt_remote_announce_encode(const rt_remote_announce *a, uint8_t *out, size_t cap) {
    net_wbuf w;
    net_wbuf_init(&w);
    net_put_u8(&w, 1);                       /* layout version */
    net_put_str(&w, a->name);
    net_put_str(&w, a->devices);
    net_put_str(&w, a->machine_id);
    net_put_u16(&w, (uint16_t)a->threads);
    net_put_u8(&w, (uint8_t)(a->in_use != 0));
    net_put_str(&w, a->host);
    size_t n = net_wbuf_ok(&w) && w.len <= cap ? w.len : 0;
    if (n) memcpy(out, w.data, n);
    net_wbuf_free(&w);
    return n;
}

int rt_remote_announce_decode(const uint8_t *in, size_t len, rt_remote_announce *a) {
    net_rbuf r;
    net_rbuf_init(&r, in, len);
    memset(a, 0, sizeof *a);
    if (net_get_u8(&r) != 1) return -1;
    net_get_str(&r, a->name, sizeof a->name);
    net_get_str(&r, a->devices, sizeof a->devices);
    net_get_str(&r, a->machine_id, sizeof a->machine_id);
    a->threads = net_get_u16(&r);
    a->in_use = net_get_u8(&r);
    net_get_str(&r, a->host, sizeof a->host);
    return net_rbuf_ok(&r) ? 0 : -1;
}
