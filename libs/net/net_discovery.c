#include "net_discovery.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <unistd.h>
#endif

#include "net_buf.h"

/*
 * Datagram layout (little-endian, see net_buf):
 *
 *   u32 magic  "NETD"
 *   u8  protocol version (1)
 *   u8  kind: ANNOUNCE / QUERY / BYE
 *   u64 sender instance
 *   str service
 *   ANNOUNCE only:
 *     u16 service version
 *     u16 tcp port
 *     u16 app length, then that many bytes
 */

#define DISC_MAGIC   0x4454454Eu   /* "NETD" read as a little-endian u32 */
#define DISC_PROTO   1
#define DISC_MAX_DGRAM 1500

enum { KIND_ANNOUNCE = 1, KIND_QUERY = 2, KIND_BYE = 3 };

/* A query makes announcers announce early; don't let a burst of queries
 * turn into a burst of announces. */
#define QUERY_REPLY_MIN_GAP_MS 200

struct net_discovery {
    net_sock sock;
    char     service[NET_DISCOVERY_SERVICE_MAX];
    net_addr targets[NET_DISCOVERY_TARGETS_MAX];
    int      ntargets;

    int      announce;
    uint16_t version;
    uint16_t tcp_port;
    uint8_t  app[NET_DISCOVERY_APP_MAX];
    uint16_t app_len;

    int      interval_ms;
    int      expiry_ms;
    uint64_t instance;
    uint64_t next_announce_ms;
    uint64_t last_announce_ms;

    net_discovery_cb on_event;
    void            *user;

    net_discovery_peer peers[NET_DISCOVERY_PEERS_MAX];
    int                npeers;
    net_discovery_stats stats;
};

/* ---- randomness ---- */

static uint64_t splitmix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

uint64_t net_random_u64(void) {
    static uint64_t counter;
    uint64_t seed = 0;
#ifdef _WIN32
    LARGE_INTEGER pc;
    QueryPerformanceCounter(&pc);
    seed ^= (uint64_t)pc.QuadPart;
    seed ^= (uint64_t)GetCurrentProcessId() << 32;
#else
    FILE *f = fopen("/dev/urandom", "rb");
    if (f) {
        uint64_t r = 0;
        if (fread(&r, sizeof r, 1, f) == 1) seed ^= r;
        fclose(f);
    }
    seed ^= (uint64_t)getpid() << 32;
#endif
    seed ^= net_time_us();
    seed ^= (uint64_t)time(NULL) * 0x2545F4914F6CDD1Dull;
    seed ^= (uint64_t)(uintptr_t)&seed;          /* stack layout (ASLR) */
    seed ^= ++counter * 0xD1B54A32D192ED03ull;
    uint64_t r = splitmix64(seed);
    return r ? r : 1;                            /* 0 means "unset" */
}

/* ---- sending ---- */

static void put_header(net_wbuf *w, const net_discovery *d, uint8_t kind) {
    net_put_u32(w, DISC_MAGIC);
    net_put_u8(w, DISC_PROTO);
    net_put_u8(w, kind);
    net_put_u64(w, d->instance);
    net_put_str(w, d->service);
}

static void send_all_targets(net_discovery *d, const net_wbuf *w) {
    if (!net_wbuf_ok(w)) return;
    for (int i = 0; i < d->ntargets; i++)
        if (net_udp_send_to(d->sock, &d->targets[i], w->data, w->len) > 0)
            d->stats.sent++;
}

static void send_kind(net_discovery *d, uint8_t kind) {
    net_wbuf w;
    net_wbuf_init(&w);
    put_header(&w, d, kind);
    if (kind == KIND_ANNOUNCE) {
        net_put_u16(&w, d->version);
        net_put_u16(&w, d->tcp_port);
        net_put_u16(&w, d->app_len);
        net_put_bytes(&w, d->app, d->app_len);
    }
    send_all_targets(d, &w);
    net_wbuf_free(&w);
}

static void announce_now(net_discovery *d, uint64_t now) {
    send_kind(d, KIND_ANNOUNCE);
    d->last_announce_ms = now;
    d->next_announce_ms = now + (uint64_t)d->interval_ms;
}

/* ---- peer table ---- */

static void emit(net_discovery *d, net_discovery_event ev,
                 const net_discovery_peer *p) {
    if (d->on_event) d->on_event(d->user, ev, p);
}

static int find_peer(const net_discovery *d, uint64_t instance) {
    for (int i = 0; i < d->npeers; i++)
        if (d->peers[i].instance == instance) return i;
    return -1;
}

static void remove_peer(net_discovery *d, int i) {
    net_discovery_peer gone = d->peers[i];
    d->peers[i] = d->peers[--d->npeers];
    emit(d, NET_DISCOVERY_LOST, &gone);
}

static void handle_announce(net_discovery *d, net_rbuf *r, uint64_t instance,
                            uint32_t from_ip, uint64_t now) {
    uint16_t version  = net_get_u16(r);
    uint16_t tcp_port = net_get_u16(r);
    uint16_t app_len  = net_get_u16(r);
    if (app_len > NET_DISCOVERY_APP_MAX) { d->stats.rejected++; return; }
    const uint8_t *app = net_get_view(r, app_len);
    if (!net_rbuf_ok(r) || net_rbuf_remaining(r) != 0 || tcp_port == 0) {
        d->stats.rejected++;
        return;
    }

    net_addr addr = { from_ip, tcp_port };
    int i = find_peer(d, instance);
    if (i < 0) {
        if (d->npeers == NET_DISCOVERY_PEERS_MAX) { d->stats.rejected++; return; }
        net_discovery_peer *p = &d->peers[d->npeers++];
        memset(p, 0, sizeof *p);
        p->instance = instance;
        p->addr = addr;
        p->version = version;
        p->app_len = app_len;
        memcpy(p->app, app, app_len);
        p->first_seen_ms = p->last_seen_ms = now;
        emit(d, NET_DISCOVERY_FOUND, p);
        return;
    }

    net_discovery_peer *p = &d->peers[i];
    int changed = p->addr.ip != addr.ip || p->addr.port != addr.port ||
                  p->version != version || p->app_len != app_len ||
                  memcmp(p->app, app, app_len) != 0;
    p->last_seen_ms = now;
    if (changed) {
        p->addr = addr;
        p->version = version;
        p->app_len = app_len;
        memcpy(p->app, app, app_len);
        emit(d, NET_DISCOVERY_UPDATED, p);
    }
}

static void handle_datagram(net_discovery *d, const uint8_t *buf, size_t len,
                            const net_addr *from, uint64_t now) {
    net_rbuf r;
    net_rbuf_init(&r, buf, len);
    uint32_t magic = net_get_u32(&r);
    uint8_t  proto = net_get_u8(&r);
    uint8_t  kind  = net_get_u8(&r);
    uint64_t instance = net_get_u64(&r);
    char service[NET_DISCOVERY_SERVICE_MAX];
    net_get_str(&r, service, sizeof service);

    if (!net_rbuf_ok(&r) || magic != DISC_MAGIC || proto != DISC_PROTO ||
        instance == 0) {
        d->stats.rejected++;
        return;
    }
    if (instance == d->instance || strcmp(service, d->service) != 0) {
        d->stats.ignored++;
        return;
    }

    switch (kind) {
    case KIND_ANNOUNCE:
        handle_announce(d, &r, instance, from->ip, now);
        break;
    case KIND_QUERY:
        if (net_rbuf_remaining(&r) != 0) { d->stats.rejected++; break; }
        if (d->announce && now - d->last_announce_ms >= QUERY_REPLY_MIN_GAP_MS)
            announce_now(d, now);
        break;
    case KIND_BYE: {
        if (net_rbuf_remaining(&r) != 0) { d->stats.rejected++; break; }
        int i = find_peer(d, instance);
        if (i >= 0) remove_peer(d, i);
        break;
    }
    default:
        d->stats.rejected++;
    }
}

/* ---- public API ---- */

net_discovery *net_discovery_open(const net_discovery_config *cfg) {
    if (!cfg || !cfg->service || !cfg->service[0] ||
        strlen(cfg->service) >= NET_DISCOVERY_SERVICE_MAX ||
        cfg->app_len > NET_DISCOVERY_APP_MAX ||
        cfg->ntargets < 0 || cfg->ntargets > NET_DISCOVERY_TARGETS_MAX ||
        (cfg->announce && cfg->tcp_port == 0))
        return NULL;

    net_discovery *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->sock = net_udp_open(cfg->port, 1);
    if (d->sock == NET_SOCK_INVALID) { free(d); return NULL; }

    strcpy(d->service, cfg->service);
    if (cfg->ntargets == 0) {
        d->targets[0].ip = NET_IP_BROADCAST;
        d->targets[0].port = net_local_port(d->sock);
        d->ntargets = 1;
    } else {
        memcpy(d->targets, cfg->targets, sizeof(net_addr) * (size_t)cfg->ntargets);
        d->ntargets = cfg->ntargets;
    }

    d->announce = cfg->announce;
    d->version  = cfg->version;
    d->tcp_port = cfg->tcp_port;
    d->app_len  = (uint16_t)cfg->app_len;
    if (cfg->app_len) memcpy(d->app, cfg->app, cfg->app_len);
    d->interval_ms = cfg->interval_ms > 0 ? cfg->interval_ms : 1000;
    d->expiry_ms   = cfg->expiry_ms   > 0 ? cfg->expiry_ms   : 3500;
    d->instance = cfg->instance ? cfg->instance : net_random_u64();
    d->on_event = cfg->on_event;
    d->user = cfg->user;

    uint64_t now = net_time_ms();
    send_kind(d, KIND_QUERY);
    if (d->announce) announce_now(d, now);
    return d;
}

void net_discovery_close(net_discovery *d) {
    if (!d) return;
    if (d->announce) send_kind(d, KIND_BYE);
    net_close(d->sock);
    free(d);
}

void net_discovery_poll(net_discovery *d) {
    uint64_t now = net_time_ms();
    uint8_t buf[DISC_MAX_DGRAM];
    for (;;) {
        net_addr from;
        int n = net_udp_recv_from(d->sock, buf, sizeof buf, &from);
        if (n <= 0) break;
        d->stats.received++;
        handle_datagram(d, buf, (size_t)n, &from, now);
    }

    if (d->announce && now >= d->next_announce_ms) announce_now(d, now);

    for (int i = 0; i < d->npeers; ) {
        if (now - d->peers[i].last_seen_ms > (uint64_t)d->expiry_ms)
            remove_peer(d, i);          /* swaps the last one into i */
        else
            i++;
    }
}

void net_discovery_query(net_discovery *d) { send_kind(d, KIND_QUERY); }

int net_discovery_set_app(net_discovery *d, const void *app, size_t len) {
    if (len > NET_DISCOVERY_APP_MAX) return -1;
    if (len) memcpy(d->app, app, len);
    d->app_len = (uint16_t)len;
    if (d->announce) announce_now(d, net_time_ms());
    return 0;
}

const net_discovery_peer *net_discovery_peers(const net_discovery *d, int *count) {
    if (count) *count = d->npeers;
    return d->peers;
}

net_sock net_discovery_socket(const net_discovery *d) { return d->sock; }
uint16_t net_discovery_port(const net_discovery *d) { return net_local_port(d->sock); }
uint64_t net_discovery_instance(const net_discovery *d) { return d->instance; }
net_discovery_stats net_discovery_get_stats(const net_discovery *d) { return d->stats; }
