#ifndef NET_PEER_H
#define NET_PEER_H

#include <stddef.h>
#include <stdint.h>

#include "net_buf.h"
#include "net_msg.h"
#include "net_socket.h"

/*
 * A framed TCP connection with a handshake, heartbeats and link
 * measurements.
 *
 * Handshake. The connecting side sends HELLO (service name, version,
 * application blob). The accepting side checks the service name and
 * version itself, rejecting mismatches with a reason; otherwise the
 * connection waits in NET_PEER_PENDING until the application looks at
 * the remote blob and calls net_peer_accept (with its own blob, sent back
 * in WELCOME) or net_peer_reject (with a reason string the other side
 * can show). Either way both ends then know why.
 *
 * Heartbeats. Once ready, each side pings every heartbeat_ms and the
 * other answers; round trips give a smoothed RTT and its variation
 * (jitter). Pings queue behind whatever is already being sent, so RTT
 * measured during a large transfer includes that wait; rtt_min_us is
 * the closest thing to the bare link latency. Any message received
 * counts as a sign of life; after timeout_ms of silence the connection
 * is closed with NET_PEER_TIMEOUT.
 *
 * Bandwidth. Links are often asymmetric (Wi-Fi especially), so each
 * direction is measured on its own. net_peer_probe sends a burst of
 * filler towards the other side, which times its arrival and reports
 * back: that fills bandwidth_out. net_peer_request_probe asks the other
 * side to send a burst to us, and we time it: that fills bandwidth_in.
 * Bursts queue behind (and ahead of) other traffic, so probe when the
 * link is otherwise idle.
 *
 * Application messages use any type below NET_PEER_TYPE_RESERVED.
 * Everything is non-blocking and single-threaded: call net_peer_update
 * in a loop until it returns 0, then wait (net_peer_socket with
 * net_wait_readable, or the next frame).
 */

#define NET_PEER_TYPE_RESERVED   0xFF00u   /* types >= this are internal */
#define NET_PEER_SERVICE_MAX     32
#define NET_PEER_BLOB_MAX        16384
#define NET_PEER_REASON_MAX      128

typedef enum {
    NET_PEER_HANDSHAKE,   /* waiting for HELLO (accepting side) or for
                             WELCOME/REJECT (connecting side) */
    NET_PEER_PENDING,     /* accepting side: HELLO valid, app must decide */
    NET_PEER_READY,
    NET_PEER_CLOSING,     /* flushing a REJECT or BYE before closing */
    NET_PEER_CLOSED
} net_peer_state;

typedef enum {
    NET_PEER_OK,              /* not closed */
    NET_PEER_BYE,             /* the other side closed cleanly */
    NET_PEER_CLOSED_LOCALLY,  /* net_peer_close or our own reject */
    NET_PEER_REJECTED,        /* the other side refused our HELLO */
    NET_PEER_TIMEOUT,         /* silence for timeout_ms */
    NET_PEER_DISCONNECTED,    /* connection dropped without a BYE */
    NET_PEER_PROTOCOL_ERROR   /* malformed or unexpected message */
} net_peer_close_kind;

typedef enum {
    NET_REJECT_SERVICE = 1,   /* different service name */
    NET_REJECT_VERSION = 2,   /* different service version */
    NET_REJECT_APP     = 3    /* the application said no */
} net_reject_code;

typedef struct {
    const char *service;      /* required */
    uint16_t    version;
    const void *hello;        /* blob in our HELLO (connecting side) */
    size_t      hello_len;    /* at most BLOB_MAX */
    uint32_t    max_payload;  /* largest message accepted (default 16 MB) */
    int         heartbeat_ms; /* default 500 */
    int         timeout_ms;   /* silence before giving up (default 3000) */
} net_peer_config;

typedef struct {
    uint64_t rtt_us;          /* smoothed round-trip time, 0 until measured */
    uint64_t rtt_min_us;
    uint64_t jitter_us;       /* smoothed RTT variation */
    uint32_t rtt_samples;
    double   bandwidth_out_bps;  /* us -> them, bytes/s, 0 until measured */
    uint32_t probes_out;         /* results received for our probes */
    double   bandwidth_in_bps;   /* them -> us, bytes/s, 0 until measured */
    uint32_t probes_in;          /* probes from them we timed */
    uint64_t bytes_sent;
    uint64_t bytes_received;
} net_peer_stats;

typedef struct net_peer net_peer;

/* Connecting side: connect (blocking up to timeout_ms) and send HELLO.
 * Returns NULL if the connection could not be made. */
net_peer *net_peer_connect(const net_addr *to, int timeout_ms,
                           const net_peer_config *cfg);
/* Accepting side: wrap a socket from net_tcp_accept (ownership moves to
 * the peer, which closes it on failure too). */
net_peer *net_peer_from_accepted(net_sock sock, const net_addr *remote,
                                 const net_peer_config *cfg);

/* Advance the connection. Returns:
 *    1  an application message is in *msg (valid until the next call)
 *    0  nothing more for now
 *   -1  the connection is closed (see net_peer_close_reason)
 * Call repeatedly until it returns 0 or -1. */
int net_peer_update(net_peer *p, net_msg *msg);

/* Accepting side, in NET_PEER_PENDING: answer the HELLO. */
int net_peer_accept(net_peer *p, const void *blob, size_t len);
int net_peer_reject(net_peer *p, const char *reason);

/* Queue an application message (type below NET_PEER_TYPE_RESERVED).
 * Only valid when ready. Returns 0, or -1 if not ready / bad type. */
int net_peer_send(net_peer *p, uint16_t type, const void *payload, size_t len);
/* Build a message in place instead of copying:
 *     net_wbuf *w = net_peer_begin(p, type, &start);
 *     net_put_u32(w, ...); ...
 *     net_peer_end(p, start);
 * Returns NULL if not ready / bad type. */
net_wbuf *net_peer_begin(net_peer *p, uint16_t type, size_t *start);
void      net_peer_end(net_peer *p, size_t start);

/* Send `bytes` of filler to measure throughput towards the other side
 * (bandwidth_out). At most 64 MB. */
int net_peer_probe(net_peer *p, uint32_t bytes);
/* Ask the other side to send `bytes` of filler to us (bandwidth_in). */
int net_peer_request_probe(net_peer *p, uint32_t bytes);

/* Send BYE and close once it is flushed (or immediately on error). */
void net_peer_close(net_peer *p);
void net_peer_free(net_peer *p);

net_peer_state      net_peer_get_state(const net_peer *p);
net_peer_close_kind net_peer_close_kind_of(const net_peer *p);
/* Human-readable reason, e.g. "rejected: version mismatch (ours 2,
 * theirs 1)". Empty while the connection is fine. */
const char *net_peer_close_reason(const net_peer *p);
/* For NET_PEER_REJECTED: the code the other side gave. */
net_reject_code net_peer_reject_code(const net_peer *p);

/* The other side's blob: their HELLO (accepting side) or WELCOME
 * (connecting side, once ready). */
const uint8_t *net_peer_remote_blob(const net_peer *p, size_t *len);
uint16_t       net_peer_remote_version(const net_peer *p);
net_addr       net_peer_remote_addr(const net_peer *p);

net_peer_stats net_peer_get_stats(const net_peer *p);
/* Bytes queued but not yet written to the socket. */
size_t   net_peer_pending_out(const net_peer *p);
net_sock net_peer_socket(const net_peer *p);

#endif /* NET_PEER_H */
