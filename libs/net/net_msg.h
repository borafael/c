#ifndef NET_MSG_H
#define NET_MSG_H

#include <stddef.h>
#include <stdint.h>

#include "net_buf.h"

/*
 * Message framing over a byte stream (TCP).
 *
 * Every message on the wire is:
 *
 *     u32  payload length (little-endian, excludes this header)
 *     u16  message type   (meaning defined by the application)
 *     ...  payload
 *
 * Building: net_msg_begin writes the header with a placeholder length,
 * the caller appends the payload with net_put_*, then net_msg_end
 * patches the length in. Several messages can be built back to back in
 * one buffer and sent with a single write.
 *
 * Receiving: a net_msg_stream accumulates bytes as they arrive (in any
 * chunking — one byte at a time is fine) and hands out complete
 * messages. A declared length above the stream's limit is a protocol
 * error, so a peer can never make the receiver allocate unbounded
 * memory.
 */

#define NET_MSG_HEADER_SIZE 6u

/* Start a message of the given type. Returns the offset to pass to
 * net_msg_end. */
size_t net_msg_begin(net_wbuf *w, uint16_t type);
/* Finish the message started at `start` by patching in its length. */
void   net_msg_end(net_wbuf *w, size_t start);

typedef struct {
    uint16_t       type;
    const uint8_t *payload;   /* valid until the next call on the stream */
    uint32_t       len;
} net_msg;

typedef struct {
    uint8_t *buf;
    size_t   len;          /* bytes buffered */
    size_t   cap;
    size_t   consumed;     /* bytes of buf already handed out */
    uint32_t max_payload;  /* larger declared lengths are protocol errors */
    int      failed;       /* sticky: protocol error or allocation failure */
} net_msg_stream;

void net_msg_stream_init(net_msg_stream *s, uint32_t max_payload);
void net_msg_stream_free(net_msg_stream *s);

/* Append received bytes. Returns 0 on success, -1 if the stream has
 * failed (allocation failure, or an earlier protocol error). */
int  net_msg_stream_feed(net_msg_stream *s, const void *data, size_t n);

/* Extract the next complete message.
 *   1  a message was written to *out (payload valid until the next call)
 *   0  more bytes are needed
 *  -1  protocol error (declared length above max_payload); the stream
 *      stays failed and the connection should be dropped */
int  net_msg_stream_next(net_msg_stream *s, net_msg *out);

#endif /* NET_MSG_H */
