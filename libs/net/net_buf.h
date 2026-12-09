#ifndef NET_BUF_H
#define NET_BUF_H

#include <stddef.h>
#include <stdint.h>

/*
 * Little-endian byte buffers for building and parsing network messages.
 *
 * Neither side ever memcpy's a struct: every field is written and read
 * explicitly, so layout differences between compilers, 32/64-bit hosts
 * and architectures never reach the wire.
 *
 * Both buffers use a sticky failure flag instead of per-call error
 * codes. Write or read a whole message, then check net_wbuf_ok /
 * net_rbuf_ok once. After a failure every further call is a no-op and
 * every read returns zero, so a truncated or hostile message can never
 * read past the end of its bytes.
 */

/* ---- Writer: growable, owns its storage ---- */

typedef struct {
    uint8_t *data;
    size_t   len;
    size_t   cap;
    int      failed;   /* set on allocation failure; sticky */
} net_wbuf;

void net_wbuf_init(net_wbuf *w);
void net_wbuf_free(net_wbuf *w);
/* Drop the contents but keep the allocation (and clear the failure flag). */
void net_wbuf_reset(net_wbuf *w);
int  net_wbuf_ok(const net_wbuf *w);

void net_put_u8 (net_wbuf *w, uint8_t v);
void net_put_u16(net_wbuf *w, uint16_t v);
void net_put_u32(net_wbuf *w, uint32_t v);
void net_put_u64(net_wbuf *w, uint64_t v);
void net_put_i32(net_wbuf *w, int32_t v);
void net_put_f32(net_wbuf *w, float v);
void net_put_f64(net_wbuf *w, double v);
void net_put_bytes(net_wbuf *w, const void *src, size_t n);
/* Length-prefixed string: u16 byte count, then the bytes (no terminator).
 * Strings longer than 65535 bytes mark the buffer failed. */
void net_put_str(net_wbuf *w, const char *s);

/* Overwrite 4 bytes at an earlier offset (used to patch length fields). */
void net_patch_u32(net_wbuf *w, size_t offset, uint32_t v);

/* ---- Reader: borrows its storage, never reads out of bounds ---- */

typedef struct {
    const uint8_t *data;
    size_t         len;
    size_t         pos;
    int            failed;   /* set on any overrun or malformed field; sticky */
} net_rbuf;

void   net_rbuf_init(net_rbuf *r, const void *data, size_t len);
int    net_rbuf_ok(const net_rbuf *r);
size_t net_rbuf_remaining(const net_rbuf *r);
/* Mark the reader failed (e.g. a field held an out-of-range value). */
void   net_rbuf_fail(net_rbuf *r);

uint8_t  net_get_u8 (net_rbuf *r);
uint16_t net_get_u16(net_rbuf *r);
uint32_t net_get_u32(net_rbuf *r);
uint64_t net_get_u64(net_rbuf *r);
int32_t  net_get_i32(net_rbuf *r);
float    net_get_f32(net_rbuf *r);
double   net_get_f64(net_rbuf *r);
/* Copy n bytes into dst. On failure dst is zero-filled. */
void     net_get_bytes(net_rbuf *r, void *dst, size_t n);
/* Return a pointer to the next n bytes inside the buffer and skip them,
 * or NULL (and fail) if fewer than n remain. */
const uint8_t *net_get_view(net_rbuf *r, size_t n);
/* Read a length-prefixed string into dst (always NUL-terminated).
 * Fails if the string does not fit in dst_size - 1 bytes or contains
 * a NUL byte. On failure dst is set to "". */
void     net_get_str(net_rbuf *r, char *dst, size_t dst_size);

#endif /* NET_BUF_H */
