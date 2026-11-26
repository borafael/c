#include "net_peer.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Control messages (types >= NET_PEER_TYPE_RESERVED):
 *
 *   HELLO         u32 magic "NETP", u16 protocol, str service,
 *                 u16 version, u32 blob length, blob
 *   WELCOME       u16 version, u32 blob length, blob
 *   REJECT        u16 code, u16 version, str reason
 *   PING / PONG   u32 sequence, u64 sender's clock (us), echoed back
 *   BYE           (empty)
 *   PROBE_DATA    u32 probe id, filler
 *   PROBE_END     u32 probe id, u64 bytes sent
 *   PROBE_RESULT  u32 probe id, u64 bytes timed, u64 microseconds
 *   PROBE_REQUEST u32 bytes: "send me a probe of this size"
 */

enum {
    T_HELLO = NET_PEER_TYPE_RESERVED,
    T_WELCOME,
    T_REJECT,
    T_PING,
    T_PONG,
    T_BYE,
    T_PROBE_DATA,
    T_PROBE_END,
    T_PROBE_RESULT,
    T_PROBE_REQUEST
};

#define PEER_MAGIC        0x5054454Eu      /* "NETP" little-endian */
#define PEER_PROTO        1
#define RX_CHUNK          65536
#define PROBE_CHUNK       65536
#define PROBE_MAX         (64u << 20)
#define CLOSING_GRACE_MS  1000
#define COMPACT_AT        (1u << 20)

struct net_peer {
    net_sock sock;
    int      connecting_side;
    net_peer_state      state;
    net_peer_close_kind close_kind;
    net_reject_code     reject_code;
    char     reason[NET_PEER_REASON_MAX];

    char     service[NET_PEER_SERVICE_MAX];
    uint16_t version;
    int      heartbeat_ms;
    int      timeout_ms;

    net_wbuf       out;
    size_t         out_pos;        /* bytes of out already sent */
    net_msg_stream in;
    uint8_t        rx[RX_CHUNK];

    uint8_t *remote_blob;
    size_t   remote_len;
    uint16_t remote_version;
    int      hello_received;       /* accepting side: a valid HELLO arrived */
    net_addr remote;

    uint64_t last_rx_ms;
    uint64_t next_ping_ms;
    uint32_t ping_seq;
    uint64_t closing_deadline_ms;
    int      write_shut;

    uint32_t probe_tx_id;
    uint32_t probe_rx_id;
    int      probe_rx_active;
    uint64_t probe_rx_t0_us;
    uint64_t probe_rx_bytes;       /* filler received after the first chunk */

    net_peer_stats stats;
};

/* ---- helpers ---- */

static void set_reason(net_peer *p, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(p->reason, sizeof p->reason, fmt, ap);
    va_end(ap);
}

static void close_now(net_peer *p) {
    net_close(p->sock);
    p->sock = NET_SOCK_INVALID;
    p->state = NET_PEER_CLOSED;
}

/* Drop the connection right away with the given cause. */
static int fail(net_peer *p, net_peer_close_kind kind, const char *why) {
    if (p->state == NET_PEER_CLOSING) {
        close_now(p);           /* keep the reason we were closing for */
    } else if (p->state != NET_PEER_CLOSED) {
        p->close_kind = kind;
        set_reason(p, "%s", why);
        close_now(p);
    }
    return -1;
}

/* Queue a message and move to CLOSING: flush it, half-close, then wait
 * briefly for the other side to hang up. */
static void begin_closing(net_peer *p, net_peer_close_kind kind) {
    p->close_kind = kind;
    p->state = NET_PEER_CLOSING;
    p->closing_deadline_ms = net_time_ms() + CLOSING_GRACE_MS;
}

static void queue_empty(net_peer *p, uint16_t type) {
    size_t s = net_msg_begin(&p->out, type);
    net_msg_end(&p->out, s);
}

static void queue_reject(net_peer *p, net_reject_code code, const char *reason) {
    size_t s = net_msg_begin(&p->out, T_REJECT);
    net_put_u16(&p->out, (uint16_t)code);
    net_put_u16(&p->out, p->version);
    net_put_str(&p->out, reason);
    net_msg_end(&p->out, s);
}

static int store_remote_blob(net_peer *p, const uint8_t *blob, size_t len) {
    free(p->remote_blob);
    p->remote_blob = NULL;
    p->remote_len = 0;
    if (len == 0) return 0;
    p->remote_blob = malloc(len);
    if (!p->remote_blob) return -1;
    memcpy(p->remote_blob, blob, len);
    p->remote_len = len;
    return 0;
}

/* Write queued bytes. Returns 0, or -1 if the connection failed. */
static int flush(net_peer *p) {
    if (!net_wbuf_ok(&p->out))
        return fail(p, NET_PEER_DISCONNECTED, "out of memory");
    while (p->out_pos < p->out.len) {
        int n = net_send(p->sock, p->out.data + p->out_pos, p->out.len - p->out_pos);
        if (n < 0) return fail(p, NET_PEER_DISCONNECTED, "connection lost");
        if (n == 0) break;
        p->out_pos += (size_t)n;
        p->stats.bytes_sent += (uint64_t)n;
    }
    if (p->out_pos == p->out.len) {
        net_wbuf_reset(&p->out);
        p->out_pos = 0;
    } else if (p->out_pos >= COMPACT_AT && p->out_pos * 2 >= p->out.len) {
        memmove(p->out.data, p->out.data + p->out_pos, p->out.len - p->out_pos);
        p->out.len -= p->out_pos;
        p->out_pos = 0;
    }
    return 0;
}

static net_peer *peer_new(net_sock sock, const net_addr *remote,
                          const net_peer_config *cfg, int connecting_side) {
    if (sock == NET_SOCK_INVALID) return NULL;
    if (!cfg || !cfg->service || strlen(cfg->service) >= NET_PEER_SERVICE_MAX ||
        cfg->hello_len > NET_PEER_BLOB_MAX) {
        net_close(sock);
        return NULL;
    }
    net_peer *p = calloc(1, sizeof *p);
    if (!p) { net_close(sock); return NULL; }

    p->sock = sock;
    p->connecting_side = connecting_side;
    strcpy(p->service, cfg->service);
    p->version = cfg->version;
    p->heartbeat_ms = cfg->heartbeat_ms > 0 ? cfg->heartbeat_ms : 500;
    p->timeout_ms   = cfg->timeout_ms   > 0 ? cfg->timeout_ms   : 3000;
    if (remote) p->remote = *remote;

    /* The stream must at least fit a HELLO and a probe chunk. */
    uint32_t max = cfg->max_payload ? cfg->max_payload : (16u << 20);
    if (max < NET_PEER_BLOB_MAX + 256) max = NET_PEER_BLOB_MAX + 256;
    if (max < PROBE_CHUNK + 16) max = PROBE_CHUNK + 16;
    net_msg_stream_init(&p->in, max);
    net_wbuf_init(&p->out);

    p->last_rx_ms = net_time_ms();
    p->state = NET_PEER_HANDSHAKE;
    return p;
}

/* ---- handling control messages ---- */

static int handle_hello(net_peer *p, net_rbuf *r) {
    uint32_t magic = net_get_u32(r);
    uint16_t proto = net_get_u16(r);
    char service[NET_PEER_SERVICE_MAX];
    net_get_str(r, service, sizeof service);
    uint16_t version = net_get_u16(r);
    uint32_t len = net_get_u32(r);
    const uint8_t *blob = len <= NET_PEER_BLOB_MAX ? net_get_view(r, len) : NULL;
    if (!net_rbuf_ok(r) || !blob || net_rbuf_remaining(r) != 0 ||
        magic != PEER_MAGIC || proto != PEER_PROTO)
        return fail(p, NET_PEER_PROTOCOL_ERROR, "malformed HELLO");

    p->remote_version = version;
    if (strcmp(service, p->service) != 0) {
        queue_reject(p, NET_REJECT_SERVICE, "wrong service");
        set_reason(p, "rejected them: wrong service (\"%s\")", service);
        begin_closing(p, NET_PEER_CLOSED_LOCALLY);
        return 0;
    }
    if (version != p->version) {
        queue_reject(p, NET_REJECT_VERSION, "version mismatch");
        set_reason(p, "rejected them: version mismatch (ours %u, theirs %u)",
                   (unsigned)p->version, (unsigned)version);
        begin_closing(p, NET_PEER_CLOSED_LOCALLY);
        return 0;
    }
    if (store_remote_blob(p, blob, len) != 0)
        return fail(p, NET_PEER_DISCONNECTED, "out of memory");
    p->hello_received = 1;
    p->state = NET_PEER_PENDING;   /* until the application decides */
    return 0;
}

static int handle_welcome(net_peer *p, net_rbuf *r) {
    uint16_t version = net_get_u16(r);
    uint32_t len = net_get_u32(r);
    const uint8_t *blob = len <= NET_PEER_BLOB_MAX ? net_get_view(r, len) : NULL;
    if (!net_rbuf_ok(r) || !blob || net_rbuf_remaining(r) != 0)
        return fail(p, NET_PEER_PROTOCOL_ERROR, "malformed WELCOME");
    if (store_remote_blob(p, blob, len) != 0)
        return fail(p, NET_PEER_DISCONNECTED, "out of memory");
    p->remote_version = version;
    p->state = NET_PEER_READY;
    p->next_ping_ms = net_time_ms();
    return 0;
}

static int handle_reject(net_peer *p, net_rbuf *r) {
    uint16_t code = net_get_u16(r);
    uint16_t version = net_get_u16(r);
    char why[NET_PEER_REASON_MAX];
    net_get_str(r, why, sizeof why);
    if (!net_rbuf_ok(r))
        return fail(p, NET_PEER_PROTOCOL_ERROR, "malformed REJECT");
    p->remote_version = version;
    p->reject_code = (net_reject_code)code;
    char text[NET_PEER_REASON_MAX + 16];   /* fail() trims to REASON_MAX */
    if (code == NET_REJECT_VERSION)
        snprintf(text, sizeof text, "rejected: version mismatch (ours %u, theirs %u)",
                 (unsigned)p->version, (unsigned)version);
    else
        snprintf(text, sizeof text, "rejected: %s", why);
    return fail(p, NET_PEER_REJECTED, text);
}

static void handle_ping(net_peer *p, net_rbuf *r) {
    uint32_t seq = net_get_u32(r);
    uint64_t t = net_get_u64(r);
    if (!net_rbuf_ok(r)) return;
    size_t s = net_msg_begin(&p->out, T_PONG);
    net_put_u32(&p->out, seq);
    net_put_u64(&p->out, t);
    net_msg_end(&p->out, s);
}

static void handle_pong(net_peer *p, net_rbuf *r) {
    (void)net_get_u32(r);
    uint64_t sent = net_get_u64(r);
    uint64_t now = net_time_us();
    if (!net_rbuf_ok(r) || sent > now) return;
    uint64_t sample = now - sent;
    net_peer_stats *st = &p->stats;
    /* RFC 6298 smoothing: srtt += (sample - srtt) / 8,
     * rttvar += (|srtt - sample| - rttvar) / 4. */
    if (st->rtt_samples == 0) {
        st->rtt_us = sample;
        st->jitter_us = sample / 2;
        st->rtt_min_us = sample;
    } else {
        uint64_t dev = st->rtt_us > sample ? st->rtt_us - sample : sample - st->rtt_us;
        st->jitter_us = (3 * st->jitter_us + dev) / 4;
        st->rtt_us = (7 * st->rtt_us + sample) / 8;
        if (sample < st->rtt_min_us) st->rtt_min_us = sample;
    }
    st->rtt_samples++;
}

static void handle_probe_data(net_peer *p, net_rbuf *r, uint32_t len) {
    uint32_t id = net_get_u32(r);
    if (!net_rbuf_ok(r)) return;
    if (!p->probe_rx_active || id != p->probe_rx_id) {
        /* Time from the first chunk's arrival: its own bytes arrived
         * before the clock started, so they don't count. */
        p->probe_rx_active = 1;
        p->probe_rx_id = id;
        p->probe_rx_t0_us = net_time_us();
        p->probe_rx_bytes = 0;
    } else {
        p->probe_rx_bytes += len - 4;
    }
}

static void handle_probe_end(net_peer *p, net_rbuf *r) {
    uint32_t id = net_get_u32(r);
    (void)net_get_u64(r);
    if (!net_rbuf_ok(r)) return;
    uint64_t us = 0, bytes = 0;
    if (p->probe_rx_active && id == p->probe_rx_id) {
        us = net_time_us() - p->probe_rx_t0_us;
        bytes = p->probe_rx_bytes;
    }
    p->probe_rx_active = 0;
    if (bytes > 0 && us > 0)
        p->stats.bandwidth_in_bps = (double)bytes * 1e6 / (double)us;
    p->stats.probes_in++;
    size_t s = net_msg_begin(&p->out, T_PROBE_RESULT);
    net_put_u32(&p->out, id);
    net_put_u64(&p->out, bytes);
    net_put_u64(&p->out, us);
    net_msg_end(&p->out, s);
}

static void handle_probe_result(net_peer *p, net_rbuf *r) {
    uint32_t id = net_get_u32(r);
    uint64_t bytes = net_get_u64(r);
    uint64_t us = net_get_u64(r);
    if (!net_rbuf_ok(r) || id != p->probe_tx_id) return;
    if (bytes > 0 && us > 0)
        p->stats.bandwidth_out_bps = (double)bytes * 1e6 / (double)us;
    p->stats.probes_out++;
}

static int handle_probe_request(net_peer *p, net_rbuf *r) {
    uint32_t bytes = net_get_u32(r);
    if (!net_rbuf_ok(r) || bytes == 0 || bytes > PROBE_MAX)
        return fail(p, NET_PEER_PROTOCOL_ERROR, "bad probe request");
    return net_peer_probe(p, bytes) == 0 ? 0
         : fail(p, NET_PEER_DISCONNECTED, "out of memory");
}

/* Returns -1 if the connection closed while handling. */
static int handle_control(net_peer *p, const net_msg *m) {
    net_rbuf r;
    net_rbuf_init(&r, m->payload, m->len);

    /* Handshake messages are only valid in the matching state, and
     * nothing else is valid before the handshake completes. */
    switch (m->type) {
    case T_HELLO:
        if (p->connecting_side || p->hello_received || p->state != NET_PEER_HANDSHAKE)
            return fail(p, NET_PEER_PROTOCOL_ERROR, "unexpected HELLO");
        return handle_hello(p, &r);
    case T_WELCOME:
        if (!p->connecting_side || p->state != NET_PEER_HANDSHAKE)
            return fail(p, NET_PEER_PROTOCOL_ERROR, "unexpected WELCOME");
        return handle_welcome(p, &r);
    case T_REJECT:
        if (!p->connecting_side || p->state != NET_PEER_HANDSHAKE)
            return fail(p, NET_PEER_PROTOCOL_ERROR, "unexpected REJECT");
        return handle_reject(p, &r);
    case T_BYE:
        return fail(p, NET_PEER_BYE, "closed by the other side");
    default:
        break;
    }

    if (p->state != NET_PEER_READY)
        return fail(p, NET_PEER_PROTOCOL_ERROR, "message before handshake");

    switch (m->type) {
    case T_PING:         handle_ping(p, &r); break;
    case T_PONG:         handle_pong(p, &r); break;
    case T_PROBE_DATA:   handle_probe_data(p, &r, m->len); break;
    case T_PROBE_END:    handle_probe_end(p, &r); break;
    case T_PROBE_RESULT: handle_probe_result(p, &r); break;
    case T_PROBE_REQUEST:
        if (handle_probe_request(p, &r) < 0) return -1;
        break;
    default:
        return fail(p, NET_PEER_PROTOCOL_ERROR, "unknown control message");
    }
    if (!net_rbuf_ok(&r))
        return fail(p, NET_PEER_PROTOCOL_ERROR, "malformed control message");
    return 0;
}

/* CLOSING: flush, half-close, discard input until the other side hangs
 * up or the grace period ends. */
static int update_closing(net_peer *p) {
    if (flush(p) != 0) return -1;
    if (p->out.len == 0 && !p->write_shut) {
        net_tcp_shutdown_write(p->sock);
        p->write_shut = 1;
    }
    for (;;) {
        int n = net_recv(p->sock, p->rx, sizeof p->rx);
        if (n < 0) { close_now(p); return -1; }   /* hung up: done */
        if (n == 0) break;
    }
    if (net_time_ms() >= p->closing_deadline_ms) { close_now(p); return -1; }
    return 0;
}

/* ---- public API ---- */

net_peer *net_peer_connect(const net_addr *to, int timeout_ms,
                           const net_peer_config *cfg) {
    net_sock s = net_tcp_connect(to, timeout_ms);
    net_peer *p = peer_new(s, to, cfg, 1);
    if (!p) return NULL;
    size_t st = net_msg_begin(&p->out, T_HELLO);
    net_put_u32(&p->out, PEER_MAGIC);
    net_put_u16(&p->out, PEER_PROTO);
    net_put_str(&p->out, p->service);
    net_put_u16(&p->out, p->version);
    net_put_u32(&p->out, (uint32_t)cfg->hello_len);
    net_put_bytes(&p->out, cfg->hello, cfg->hello_len);
    net_msg_end(&p->out, st);
    flush(p);
    return p;
}

net_peer *net_peer_from_accepted(net_sock sock, const net_addr *remote,
                                 const net_peer_config *cfg) {
    return peer_new(sock, remote, cfg, 0);
}

int net_peer_update(net_peer *p, net_msg *msg) {
    if (p->state == NET_PEER_CLOSED) return -1;
    if (p->state == NET_PEER_CLOSING) return update_closing(p) < 0 ? -1 : 0;

    uint64_t now = net_time_ms();
    if (now - p->last_rx_ms > (uint64_t)p->timeout_ms) {
        char why[64];
        snprintf(why, sizeof why, "no response for %d ms", p->timeout_ms);
        return fail(p, NET_PEER_TIMEOUT, why);
    }
    if (p->state == NET_PEER_READY && now >= p->next_ping_ms) {
        size_t s = net_msg_begin(&p->out, T_PING);
        net_put_u32(&p->out, ++p->ping_seq);
        net_put_u64(&p->out, net_time_us());
        net_msg_end(&p->out, s);
        p->next_ping_ms = now + (uint64_t)p->heartbeat_ms;
    }
    if (flush(p) != 0) return -1;

    for (;;) {
        int r = net_msg_stream_next(&p->in, msg);
        if (r < 0) return fail(p, NET_PEER_PROTOCOL_ERROR, "message too large");
        if (r == 1) {
            if (msg->type < NET_PEER_TYPE_RESERVED) {
                if (p->state != NET_PEER_READY)
                    return fail(p, NET_PEER_PROTOCOL_ERROR, "message before handshake");
                return 1;
            }
            if (handle_control(p, msg) < 0) return -1;
            if (p->state == NET_PEER_CLOSING) return update_closing(p) < 0 ? -1 : 0;
            continue;
        }

        int n = net_recv(p->sock, p->rx, sizeof p->rx);
        if (n == NET_ERR_CLOSED) return fail(p, NET_PEER_DISCONNECTED, "connection closed without BYE");
        if (n < 0)  return fail(p, NET_PEER_DISCONNECTED, "connection lost");
        if (n == 0) break;
        p->last_rx_ms = net_time_ms();
        p->stats.bytes_received += (uint64_t)n;
        if (net_msg_stream_feed(&p->in, p->rx, (size_t)n) != 0)
            return fail(p, NET_PEER_PROTOCOL_ERROR, "receive buffer failed");
    }

    return flush(p) < 0 ? -1 : 0;   /* send PONGs / probe results now */
}

int net_peer_accept(net_peer *p, const void *blob, size_t len) {
    if (p->connecting_side || p->state != NET_PEER_PENDING ||
        !p->hello_received || len > NET_PEER_BLOB_MAX)
        return -1;
    size_t s = net_msg_begin(&p->out, T_WELCOME);
    net_put_u16(&p->out, p->version);
    net_put_u32(&p->out, (uint32_t)len);
    net_put_bytes(&p->out, blob, len);
    net_msg_end(&p->out, s);
    p->state = NET_PEER_READY;
    p->next_ping_ms = net_time_ms();
    return flush(p);
}

int net_peer_reject(net_peer *p, const char *reason) {
    if (p->connecting_side || p->state != NET_PEER_PENDING || !p->hello_received)
        return -1;
    const char *why = reason && reason[0] ? reason : "refused";
    queue_reject(p, NET_REJECT_APP, why);
    set_reason(p, "rejected them: %s", why);
    begin_closing(p, NET_PEER_CLOSED_LOCALLY);
    return 0;
}

net_wbuf *net_peer_begin(net_peer *p, uint16_t type, size_t *start) {
    if (p->state != NET_PEER_READY || type >= NET_PEER_TYPE_RESERVED) return NULL;
    *start = net_msg_begin(&p->out, type);
    return &p->out;
}

void net_peer_end(net_peer *p, size_t start) { net_msg_end(&p->out, start); }

int net_peer_send(net_peer *p, uint16_t type, const void *payload, size_t len) {
    size_t start;
    net_wbuf *w = net_peer_begin(p, type, &start);
    if (!w) return -1;
    net_put_bytes(w, payload, len);
    net_peer_end(p, start);
    return net_wbuf_ok(w) ? 0 : -1;
}

int net_peer_probe(net_peer *p, uint32_t bytes) {
    if (p->state != NET_PEER_READY || bytes == 0 || bytes > PROBE_MAX) return -1;
    static const uint8_t zeros[PROBE_CHUNK];
    uint32_t id = ++p->probe_tx_id;
    for (uint32_t left = bytes; left > 0; ) {
        uint32_t n = left < PROBE_CHUNK ? left : PROBE_CHUNK;
        size_t s = net_msg_begin(&p->out, T_PROBE_DATA);
        net_put_u32(&p->out, id);
        net_put_bytes(&p->out, zeros, n);
        net_msg_end(&p->out, s);
        left -= n;
    }
    size_t s = net_msg_begin(&p->out, T_PROBE_END);
    net_put_u32(&p->out, id);
    net_put_u64(&p->out, bytes);
    net_msg_end(&p->out, s);
    return net_wbuf_ok(&p->out) ? 0 : -1;
}

int net_peer_request_probe(net_peer *p, uint32_t bytes) {
    if (p->state != NET_PEER_READY || bytes == 0 || bytes > PROBE_MAX) return -1;
    size_t s = net_msg_begin(&p->out, T_PROBE_REQUEST);
    net_put_u32(&p->out, bytes);
    net_msg_end(&p->out, s);
    return net_wbuf_ok(&p->out) ? 0 : -1;
}

void net_peer_close(net_peer *p) {
    if (p->state == NET_PEER_CLOSED || p->state == NET_PEER_CLOSING) return;
    queue_empty(p, T_BYE);
    set_reason(p, "closed locally");
    begin_closing(p, NET_PEER_CLOSED_LOCALLY);
    update_closing(p);
}

void net_peer_free(net_peer *p) {
    if (!p) return;
    net_close(p->sock);
    net_wbuf_free(&p->out);
    net_msg_stream_free(&p->in);
    free(p->remote_blob);
    free(p);
}

net_peer_state      net_peer_get_state(const net_peer *p)     { return p->state; }
net_peer_close_kind net_peer_close_kind_of(const net_peer *p) { return p->close_kind; }
const char         *net_peer_close_reason(const net_peer *p)  { return p->reason; }
net_reject_code     net_peer_reject_code(const net_peer *p)   { return p->reject_code; }

const uint8_t *net_peer_remote_blob(const net_peer *p, size_t *len) {
    if (len) *len = p->remote_len;
    return p->remote_blob;
}
uint16_t net_peer_remote_version(const net_peer *p) { return p->remote_version; }
net_addr net_peer_remote_addr(const net_peer *p)    { return p->remote; }
net_peer_stats net_peer_get_stats(const net_peer *p) { return p->stats; }
size_t   net_peer_pending_out(const net_peer *p)    { return p->out.len - p->out_pos; }
net_sock net_peer_socket(const net_peer *p)         { return p->sock; }
