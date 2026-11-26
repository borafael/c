/*
 * netprobe: exercise libs/net on a real network.
 *
 *   netprobe worker [--name N] [--version V] [--reject REASON]
 *       Announce on the LAN and accept handshakes (or refuse them all
 *       with REASON).
 *
 *   netprobe host [--duration MS] [--probe BYTES] [--version V]
 *       Discover workers, connect to each, measure RTT, jitter and
 *       bandwidth, and report.
 *
 * Common: --service S (default "netprobe"), --udp PORT (7421),
 * --tcp PORT (7420, worker only), --target IP (repeatable; default
 * broadcast).
 *
 * Output is one event per line, "<event> key=value ... t=<ms>", for scripts
 * (docker/net-test.sh) to check.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "net_discovery.h"
#include "net_peer.h"
#include "net_socket.h"

#define MAX_LINKS 64

typedef struct {
    net_peer *peer;
    char      name[64];
    int       ready_reported;
    int       rtt_reported;
    int       probe_started;
    int       measured;
    int       closed_reported;
} conn;

static struct {
    const char *mode;
    const char *service;
    const char *name;
    const char *reject;
    uint16_t    version;
    uint16_t    udp_port;
    uint16_t    tcp_port;
    int         duration_ms;
    uint32_t    probe_bytes;
    net_addr    targets[NET_DISCOVERY_TARGETS_MAX];
    int         ntargets;
} opt;

static conn conns[MAX_LINKS];
static int  nconns;

static uint64_t start_ms;

/* One event per line, ending with t=<ms since start>. */
static void say(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf(" t=%llu\n", (unsigned long long)(net_time_ms() - start_ms));
    fflush(stdout);
}

static void blob_to_name(const uint8_t *blob, size_t len, char *out, size_t cap) {
    size_t n = len < cap - 1 ? len : cap - 1;
    for (size_t i = 0; i < n; i++)
        out[i] = (blob[i] >= 33 && blob[i] < 127) ? (char)blob[i] : '_';
    out[n] = 0;
}

static net_peer_config peer_cfg(void) {
    net_peer_config c;
    memset(&c, 0, sizeof c);
    c.service = opt.service;
    c.version = opt.version;
    c.hello = opt.name;
    c.hello_len = strlen(opt.name);
    c.heartbeat_ms = 100;      /* measure quickly */
    return c;
}

static conn *add_conn(net_peer *p, const char *name) {
    if (!p || nconns == MAX_LINKS) { net_peer_free(p); return NULL; }
    conn *l = &conns[nconns++];
    memset(l, 0, sizeof *l);
    l->peer = p;
    snprintf(l->name, sizeof l->name, "%s", name);
    return l;
}

/* ---- host ---- */

static void on_discovery(void *user, net_discovery_event ev,
                         const net_discovery_peer *p) {
    (void)user;
    char name[64], addr[32];
    blob_to_name(p->app, p->app_len, name, sizeof name);
    net_addr_format(&p->addr, addr, sizeof addr);
    if (ev == NET_DISCOVERY_LOST) { say("lost name=%s", name); return; }
    if (ev == NET_DISCOVERY_UPDATED) { say("updated name=%s", name); return; }
    say("found name=%s addr=%s version=%u", name, addr, (unsigned)p->version);
    if (strcmp(opt.mode, "host") != 0) return;
    net_peer_config c = peer_cfg();
    net_peer *peer = net_peer_connect(&p->addr, 1000, &c);
    if (!peer) { say("connect_failed name=%s", name); return; }
    add_conn(peer, name);
}

static void host_step(conn *l) {
    net_msg m;
    int r;
    while ((r = net_peer_update(l->peer, &m)) == 1) { /* no app messages */ }
    net_peer_state st = net_peer_get_state(l->peer);
    if (st == NET_PEER_READY && !l->ready_reported) {
        l->ready_reported = 1;
        say("ready name=%s", l->name);
    }
    /* Latency first, on an idle link; then bandwidth, both directions.
     * (Pings sent during a probe wait behind it, inflating RTT.) */
    net_peer_stats s = net_peer_get_stats(l->peer);
    if (st == NET_PEER_READY && !l->rtt_reported && s.rtt_samples >= 10) {
        l->rtt_reported = 1;
        say("rtt name=%s rtt_ms=%.2f min_ms=%.2f jitter_ms=%.2f", l->name,
            s.rtt_us / 1000.0, s.rtt_min_us / 1000.0, s.jitter_us / 1000.0);
    }
    if (st == NET_PEER_READY && l->rtt_reported && opt.probe_bytes && !l->probe_started) {
        l->probe_started = 1;
        net_peer_probe(l->peer, opt.probe_bytes);
        net_peer_request_probe(l->peer, opt.probe_bytes);
    }
    if (st == NET_PEER_READY && l->probe_started && !l->measured &&
        s.probes_out > 0 && s.probes_in > 0) {
        l->measured = 1;
        say("bandwidth name=%s in_mbit=%.1f out_mbit=%.1f", l->name,
            s.bandwidth_in_bps * 8 / 1e6, s.bandwidth_out_bps * 8 / 1e6);
    }
    if (r < 0 && !l->closed_reported) {
        l->closed_reported = 1;
        say("closed name=%s kind=%d reason=\"%s\"", l->name,
            (int)net_peer_close_kind_of(l->peer), net_peer_close_reason(l->peer));
    }
}

/* ---- worker ---- */

static void worker_step(conn *l) {
    net_msg m;
    int r;
    while ((r = net_peer_update(l->peer, &m)) == 1) { }
    if (net_peer_get_state(l->peer) == NET_PEER_PENDING) {
        size_t len;
        const uint8_t *blob = net_peer_remote_blob(l->peer, &len);
        blob_to_name(blob, len, l->name, sizeof l->name);
        if (opt.reject) {
            net_peer_reject(l->peer, opt.reject);
            say("refused name=%s", l->name);
        } else {
            net_peer_accept(l->peer, opt.name, strlen(opt.name));
            say("accepted name=%s", l->name);
        }
    }
    if (r < 0 && !l->closed_reported) {
        l->closed_reported = 1;
        say("closed name=%s reason=\"%s\"", l->name, net_peer_close_reason(l->peer));
    }
}

/* ---- main ---- */

static int usage(void) {
    fprintf(stderr,
            "usage: netprobe worker|host [--name N] [--service S] [--version V]\n"
            "       [--udp PORT] [--tcp PORT] [--target IP]... [--reject REASON]\n"
            "       [--duration MS] [--probe BYTES]\n");
    return 2;
}

int main(int argc, char **argv) {
    if (argc < 2) return usage();
    opt.mode = argv[1];
    opt.service = "netprobe";
    opt.name = "netprobe";
    opt.version = 1;
    opt.udp_port = 7421;
    opt.tcp_port = 7420;
    opt.duration_ms = 0;
    for (int i = 2; i < argc; i += 2) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!v) return usage();
        if      (!strcmp(a, "--name"))     opt.name = v;
        else if (!strcmp(a, "--service"))  opt.service = v;
        else if (!strcmp(a, "--reject"))   opt.reject = v;
        else if (!strcmp(a, "--version"))  opt.version = (uint16_t)atoi(v);
        else if (!strcmp(a, "--udp"))      opt.udp_port = (uint16_t)atoi(v);
        else if (!strcmp(a, "--tcp"))      opt.tcp_port = (uint16_t)atoi(v);
        else if (!strcmp(a, "--duration")) opt.duration_ms = atoi(v);
        else if (!strcmp(a, "--probe"))    opt.probe_bytes = (uint32_t)strtoul(v, NULL, 10);
        else if (!strcmp(a, "--target")) {
            if (opt.ntargets == NET_DISCOVERY_TARGETS_MAX) return usage();
            if (net_addr_parse(v, opt.udp_port, &opt.targets[opt.ntargets++]) != 0) {
                fprintf(stderr, "bad target %s\n", v);
                return 2;
            }
        } else return usage();
    }
    int worker = !strcmp(opt.mode, "worker");
    if (!worker && strcmp(opt.mode, "host") != 0) return usage();

    start_ms = net_time_ms();
    if (net_init() != 0) { fprintf(stderr, "net_init failed\n"); return 1; }

    net_sock listener = NET_SOCK_INVALID;
    if (worker) {
        listener = net_tcp_listen(opt.tcp_port, 16);
        if (listener == NET_SOCK_INVALID) {
            fprintf(stderr, "cannot listen on tcp %u\n", (unsigned)opt.tcp_port);
            return 1;
        }
    }

    net_discovery_config dc;
    memset(&dc, 0, sizeof dc);
    dc.service = opt.service;
    dc.port = opt.udp_port;
    memcpy(dc.targets, opt.targets, sizeof opt.targets);
    dc.ntargets = opt.ntargets;
    dc.announce = worker;
    dc.version = opt.version;
    dc.tcp_port = opt.tcp_port;
    dc.app = opt.name;
    dc.app_len = strlen(opt.name);
    dc.on_event = on_discovery;
    net_discovery *d = net_discovery_open(&dc);
    if (!d) { fprintf(stderr, "cannot open discovery on udp %u\n", (unsigned)opt.udp_port); return 1; }
    say("started mode=%s name=%s version=%u", opt.mode, opt.name, (unsigned)opt.version);

    uint64_t end = opt.duration_ms ? net_time_ms() + (uint64_t)opt.duration_ms : 0;
    while (!end || net_time_ms() < end) {
        net_sock socks[2 + MAX_LINKS];
        int n = 0;
        socks[n++] = net_discovery_socket(d);
        if (listener != NET_SOCK_INVALID) socks[n++] = listener;
        for (int i = 0; i < nconns; i++)
            if (net_peer_socket(conns[i].peer) != NET_SOCK_INVALID)
                socks[n++] = net_peer_socket(conns[i].peer);
        uint8_t ready[2 + MAX_LINKS];
        net_wait_readable(socks, n, 20, ready);   /* also paces heartbeats */

        net_discovery_poll(d);
        if (listener != NET_SOCK_INVALID) {
            net_addr from;
            net_sock s;
            while ((s = net_tcp_accept(listener, &from)) != NET_SOCK_INVALID) {
                net_peer_config c = peer_cfg();
                add_conn(net_peer_from_accepted(s, &from, &c), "?");
            }
        }
        for (int i = 0; i < nconns; i++) {
            if (worker) worker_step(&conns[i]);
            else host_step(&conns[i]);
        }
        /* Forget closed links so a worker can be reconnected to. */
        for (int i = 0; i < nconns; ) {
            if (conns[i].closed_reported) {
                net_peer_free(conns[i].peer);
                conns[i] = conns[--nconns];
            } else i++;
        }
    }

    /* Say goodbye, give the BYEs a moment to go out, then free. */
    for (int i = 0; i < nconns; i++) net_peer_close(conns[i].peer);
    uint64_t grace = net_time_ms() + 500;
    for (int open = 1; open && net_time_ms() < grace; ) {
        open = 0;
        for (int i = 0; i < nconns; i++) {
            net_msg m;
            if (net_peer_update(conns[i].peer, &m) >= 0) open = 1;
        }
    }
    for (int i = 0; i < nconns; i++) net_peer_free(conns[i].peer);
    net_discovery_close(d);
    net_close(listener);
    net_shutdown();
    say("done");
    return 0;
}
