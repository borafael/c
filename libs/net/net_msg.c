#include "net_msg.h"

#include <stdlib.h>
#include <string.h>

size_t net_msg_begin(net_wbuf *w, uint16_t type) {
    size_t start = w->len;
    net_put_u32(w, 0);
    net_put_u16(w, type);
    return start;
}

void net_msg_end(net_wbuf *w, size_t start) {
    if (w->failed) return;
    if (start > w->len || w->len - start < NET_MSG_HEADER_SIZE) {
        w->failed = 1;
        return;
    }
    size_t payload = w->len - start - NET_MSG_HEADER_SIZE;
    if (payload > UINT32_MAX) {
        w->failed = 1;
        return;
    }
    net_patch_u32(w, start, (uint32_t)payload);
}

void net_msg_stream_init(net_msg_stream *s, uint32_t max_payload) {
    s->buf = NULL;
    s->len = 0;
    s->cap = 0;
    s->consumed = 0;
    s->max_payload = max_payload;
    s->failed = 0;
}

void net_msg_stream_free(net_msg_stream *s) {
    free(s->buf);
    net_msg_stream_init(s, s->max_payload);
}

/* Drop bytes already handed out so the buffer doesn't grow forever. */
static void compact(net_msg_stream *s) {
    if (s->consumed == 0) return;
    size_t rest = s->len - s->consumed;
    if (rest) memmove(s->buf, s->buf + s->consumed, rest);
    s->len = rest;
    s->consumed = 0;
}

int net_msg_stream_feed(net_msg_stream *s, const void *data, size_t n) {
    if (s->failed) return -1;
    if (n == 0) return 0;
    compact(s);
    if (n > SIZE_MAX - s->len) {
        s->failed = 1;
        return -1;
    }
    size_t need = s->len + n;
    if (need > s->cap) {
        size_t cap = s->cap ? s->cap : 4096;
        while (cap < need) {
            if (cap > SIZE_MAX / 2) {
                cap = need;
                break;
            }
            cap *= 2;
        }
        uint8_t *p = realloc(s->buf, cap);
        if (!p) {
            s->failed = 1;
            return -1;
        }
        s->buf = p;
        s->cap = cap;
    }
    memcpy(s->buf + s->len, data, n);
    s->len = need;
    return 0;
}

int net_msg_stream_next(net_msg_stream *s, net_msg *out) {
    if (s->failed) return -1;
    size_t avail = s->len - s->consumed;
    if (avail < NET_MSG_HEADER_SIZE) return 0;

    net_rbuf r;
    net_rbuf_init(&r, s->buf + s->consumed, NET_MSG_HEADER_SIZE);
    uint32_t len  = net_get_u32(&r);
    uint16_t type = net_get_u16(&r);

    /* Validate before waiting for the payload: an oversized length is
     * rejected as soon as its header arrives. */
    if (len > s->max_payload) {
        s->failed = 1;
        return -1;
    }
    if (avail - NET_MSG_HEADER_SIZE < len) return 0;

    out->type    = type;
    out->payload = s->buf + s->consumed + NET_MSG_HEADER_SIZE;
    out->len     = len;
    s->consumed += NET_MSG_HEADER_SIZE + (size_t)len;
    return 1;
}
