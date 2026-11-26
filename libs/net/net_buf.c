#include "net_buf.h"

#include <stdlib.h>
#include <string.h>

/* ---- Writer ---- */

void net_wbuf_init(net_wbuf *w) {
    w->data = NULL;
    w->len = 0;
    w->cap = 0;
    w->failed = 0;
}

void net_wbuf_free(net_wbuf *w) {
    free(w->data);
    net_wbuf_init(w);
}

void net_wbuf_reset(net_wbuf *w) {
    w->len = 0;
    w->failed = 0;
}

int net_wbuf_ok(const net_wbuf *w) {
    return !w->failed;
}

/* Make room for n more bytes; returns a pointer to them or NULL. */
static uint8_t *wbuf_reserve(net_wbuf *w, size_t n) {
    if (w->failed) return NULL;
    if (n > SIZE_MAX - w->len) {
        w->failed = 1;
        return NULL;
    }
    size_t need = w->len + n;
    if (need > w->cap) {
        size_t cap = w->cap ? w->cap : 64;
        while (cap < need) {
            if (cap > SIZE_MAX / 2) {
                cap = need;
                break;
            }
            cap *= 2;
        }
        uint8_t *p = realloc(w->data, cap);
        if (!p) {
            w->failed = 1;
            return NULL;
        }
        w->data = p;
        w->cap = cap;
    }
    uint8_t *dst = w->data + w->len;
    w->len = need;
    return dst;
}

static void store_le(uint8_t *p, uint64_t v, int bytes) {
    for (int i = 0; i < bytes; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static uint64_t load_le(const uint8_t *p, int bytes) {
    uint64_t v = 0;
    for (int i = 0; i < bytes; i++) v |= (uint64_t)p[i] << (8 * i);
    return v;
}

static void put_le(net_wbuf *w, uint64_t v, int bytes) {
    uint8_t *p = wbuf_reserve(w, (size_t)bytes);
    if (p) store_le(p, v, bytes);
}

void net_put_u8 (net_wbuf *w, uint8_t v)  { put_le(w, v, 1); }
void net_put_u16(net_wbuf *w, uint16_t v) { put_le(w, v, 2); }
void net_put_u32(net_wbuf *w, uint32_t v) { put_le(w, v, 4); }
void net_put_u64(net_wbuf *w, uint64_t v) { put_le(w, v, 8); }
void net_put_i32(net_wbuf *w, int32_t v)  { put_le(w, (uint32_t)v, 4); }

void net_put_f32(net_wbuf *w, float v) {
    uint32_t bits;
    memcpy(&bits, &v, sizeof bits);
    put_le(w, bits, 4);
}

void net_put_f64(net_wbuf *w, double v) {
    uint64_t bits;
    memcpy(&bits, &v, sizeof bits);
    put_le(w, bits, 8);
}

void net_put_bytes(net_wbuf *w, const void *src, size_t n) {
    if (n == 0) return;
    uint8_t *p = wbuf_reserve(w, n);
    if (p) memcpy(p, src, n);
}

void net_put_str(net_wbuf *w, const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (n > 0xFFFF) {
        w->failed = 1;
        return;
    }
    net_put_u16(w, (uint16_t)n);
    net_put_bytes(w, s, n);
}

void net_patch_u32(net_wbuf *w, size_t offset, uint32_t v) {
    if (w->failed) return;
    if (offset > w->len || w->len - offset < 4) {
        w->failed = 1;
        return;
    }
    store_le(w->data + offset, v, 4);
}

/* ---- Reader ---- */

void net_rbuf_init(net_rbuf *r, const void *data, size_t len) {
    r->data = data;
    r->len = data ? len : 0;
    r->pos = 0;
    r->failed = 0;
}

int net_rbuf_ok(const net_rbuf *r) {
    return !r->failed;
}

size_t net_rbuf_remaining(const net_rbuf *r) {
    return r->failed ? 0 : r->len - r->pos;
}

void net_rbuf_fail(net_rbuf *r) {
    r->failed = 1;
}

/* Return a pointer to the next n bytes and advance, or NULL and fail. */
static const uint8_t *rbuf_take(net_rbuf *r, size_t n) {
    if (r->failed) return NULL;
    if (n > r->len - r->pos) {
        r->failed = 1;
        return NULL;
    }
    const uint8_t *p = r->data + r->pos;
    r->pos += n;
    return p;
}

static uint64_t get_le(net_rbuf *r, int bytes) {
    const uint8_t *p = rbuf_take(r, (size_t)bytes);
    return p ? load_le(p, bytes) : 0;
}

uint8_t  net_get_u8 (net_rbuf *r) { return (uint8_t)get_le(r, 1); }
uint16_t net_get_u16(net_rbuf *r) { return (uint16_t)get_le(r, 2); }
uint32_t net_get_u32(net_rbuf *r) { return (uint32_t)get_le(r, 4); }
uint64_t net_get_u64(net_rbuf *r) { return get_le(r, 8); }
int32_t  net_get_i32(net_rbuf *r) { return (int32_t)(uint32_t)get_le(r, 4); }

float net_get_f32(net_rbuf *r) {
    uint32_t bits = (uint32_t)get_le(r, 4);
    float v;
    memcpy(&v, &bits, sizeof v);
    return v;
}

double net_get_f64(net_rbuf *r) {
    uint64_t bits = get_le(r, 8);
    double v;
    memcpy(&v, &bits, sizeof v);
    return v;
}

void net_get_bytes(net_rbuf *r, void *dst, size_t n) {
    if (n == 0) return;
    const uint8_t *p = rbuf_take(r, n);
    if (p) memcpy(dst, p, n);
    else   memset(dst, 0, n);
}

const uint8_t *net_get_view(net_rbuf *r, size_t n) {
    return rbuf_take(r, n);
}

void net_get_str(net_rbuf *r, char *dst, size_t dst_size) {
    if (dst_size == 0) {
        r->failed = 1;
        return;
    }
    dst[0] = '\0';
    uint16_t n = net_get_u16(r);
    if (r->failed) return;
    if ((size_t)n >= dst_size) {
        r->failed = 1;
        return;
    }
    const uint8_t *p = rbuf_take(r, n);
    if (!p) return;
    if (n && memchr(p, '\0', n)) {
        r->failed = 1;
        return;
    }
    memcpy(dst, p, n);
    dst[n] = '\0';
}
