/*
 * Host side of remote rendering: an rt_renderer whose bands are drawn
 * by an rtworker on another machine.
 *
 * Threads. The connection belongs to an I/O thread, which keeps
 * heartbeats going between frames (an app that stops rendering for a
 * while must not lose its workers) and flushes large uploads. A band
 * request runs on whichever thread the multi renderer calls it from:
 * it serializes the scene there (the scene is only valid during the
 * call), hands the bytes to the I/O thread, and sleeps until the rows
 * have been written into the caller's buffers or the connection drops.
 */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "renderer.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "net_discovery.h"
#include "net_msg.h"
#include "net_peer.h"
#include "net_socket.h"
#include "session.h"
#include "wire.h"

#define CONNECT_TIMEOUT_MS   2000
#define HANDSHAKE_TIMEOUT_MS 3000
/* A worker rendering a heavy band can't answer heartbeats; allow it. */
#define PEER_TIMEOUT_MS      5000
#define MAX_REPLY            (256u << 20)

static uint64_t g_epoch;   /* bumped by rt_remote_buffers_changed */

void rt_remote_buffers_changed(void) {
    __atomic_add_fetch(&g_epoch, 1, __ATOMIC_RELAXED);
}

enum { JOB_IDLE, JOB_QUEUED, JOB_SENT, JOB_DONE, JOB_FAILED };

typedef struct {
    net_peer       *peer;
    pthread_t       io;
    int             io_started;
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    net_sock        wake;          /* UDP socket the I/O thread also waits on */
    net_addr        wake_addr;

    /* Guarded by mu. */
    int             job;
    int             quit;
    int             dead;
    char            reason[128];
    rt_remote_stats stats;

    /* The current job: written by the caller before JOB_QUEUED, read by
     * the I/O thread until it sets DONE or FAILED. */
    net_wbuf        blobs, frame;
    uint64_t        seq;
    int             width, y0, y1;
    unsigned        mask;
    uint32_t       *pixels;
    rt_gbuffer     *gbuf;
    float           worker_ms;
    uint64_t        received;

    rt_blob_set    *have;          /* caller's thread only */
    int             interlace;
    char            name[120];
} remote_data;

static void wake_io(remote_data *d) {
    uint8_t b = 1;
    net_udp_send_to(d->wake, &d->wake_addr, &b, 1);
}

/* Send each framed message in buf through the peer. */
static int send_framed(net_peer *p, const net_wbuf *buf) {
    size_t at = 0;
    while (at + NET_MSG_HEADER_SIZE <= buf->len) {
        net_rbuf r;
        net_rbuf_init(&r, buf->data + at, NET_MSG_HEADER_SIZE);
        uint32_t len = net_get_u32(&r);
        uint16_t type = net_get_u16(&r);
        if (net_peer_send(p, type, buf->data + at + NET_MSG_HEADER_SIZE, len) != 0) return -1;
        at += NET_MSG_HEADER_SIZE + len;
    }
    return 0;
}

static void finish_job(remote_data *d, int state) {
    d->job = state;
    pthread_cond_broadcast(&d->cv);
}

/* An application message from the worker (mu held). */
static void on_message(remote_data *d, const net_msg *m) {
    net_rbuf r;
    net_rbuf_init(&r, m->payload, m->len);
    uint64_t seq = net_get_u64(&r);
    if (d->job != JOB_SENT || seq != d->seq) return;     /* stale */
    if (m->type == RT_MSG_FAIL) {
        char why[100];
        net_get_str(&r, why, sizeof why);
        snprintf(d->reason, sizeof d->reason, "worker failed a band: %s", why);
        fprintf(stderr, "rt_remote: %s: %s\n", d->name, d->reason);
        finish_job(d, JOB_FAILED);
        return;
    }
    if (m->type != RT_MSG_BAND) return;
    int y0 = net_get_i32(&r), y1 = net_get_i32(&r);
    unsigned mask = net_get_u8(&r);
    float ms = net_get_f32(&r);
    if (!net_rbuf_ok(&r) || y0 != d->y0 || y1 != d->y1 || mask != d->mask ||
        rt_wire_get_band(&r, d->width, y0, y1, mask, d->pixels, d->gbuf) != 0) {
        snprintf(d->reason, sizeof d->reason, "malformed band from worker");
        finish_job(d, JOB_FAILED);
        return;
    }
    d->worker_ms = ms;
    d->received = m->len + NET_MSG_HEADER_SIZE;
    finish_job(d, JOB_DONE);
}

static void *io_main(void *arg) {
    remote_data *d = arg;
    net_sock socks[2] = { net_peer_socket(d->peer), d->wake };
    for (;;) {
        pthread_mutex_lock(&d->mu);
        if (d->quit) { pthread_mutex_unlock(&d->mu); break; }
        if (d->job == JOB_QUEUED) {
            int bad = send_framed(d->peer, &d->blobs) != 0 ||
                      net_peer_send(d->peer, RT_MSG_FRAME, d->frame.data, d->frame.len) != 0;
            if (bad) {
                snprintf(d->reason, sizeof d->reason, "could not queue the frame");
                finish_job(d, JOB_FAILED);
            } else {
                d->job = JOB_SENT;
            }
        }
        net_msg m;
        int rc;
        while ((rc = net_peer_update(d->peer, &m)) == 1) on_message(d, &m);
        if (rc < 0) {
            d->dead = 1;
            snprintf(d->reason, sizeof d->reason, "%s", net_peer_close_reason(d->peer));
            if (!d->reason[0]) snprintf(d->reason, sizeof d->reason, "connection closed");
            if (d->job == JOB_QUEUED || d->job == JOB_SENT) finish_job(d, JOB_FAILED);
            pthread_cond_broadcast(&d->cv);
            pthread_mutex_unlock(&d->mu);
            break;
        }
        net_peer_stats ps = net_peer_get_stats(d->peer);
        d->stats.rtt_ms = (float)ps.rtt_us / 1000.0f;
        int busy = net_peer_pending_out(d->peer) > 0;
        pthread_mutex_unlock(&d->mu);

        /* Outgoing bytes waiting: come back soon to push more. */
        uint8_t ready[2];
        net_wait_readable(socks, 2, busy ? 1 : 100, ready);
        if (ready[1]) {
            uint8_t junk[64];
            net_addr from;
            while (net_udp_recv_from(d->wake, junk, sizeof junk, &from) > 0) {}
        }
    }
    return NULL;
}

static int remote_band(rt_renderer *r, const scene *s, const scene_camera *cam,
                       const rt_viewport *vp, uint32_t *pixels, rt_gbuffer *gbuf,
                       int y0, int y1, unsigned flags) {
    (void)flags;   /* the worker skins its own copy from the node transforms */
    remote_data *d = r->backend_data;
    pthread_mutex_lock(&d->mu);
    int dead = d->dead;
    pthread_mutex_unlock(&d->mu);
    if (dead) return -1;

    unsigned mask = 0;
    if (gbuf && gbuf->object_id) mask |= RT_GBUF_ID;
    if (gbuf && gbuf->depth)     mask |= RT_GBUF_DEPTH;
    if (gbuf && gbuf->normal)    mask |= RT_GBUF_NORMAL;

    /* Serialize here, on the caller's thread, while the scene is valid. */
    net_wbuf_reset(&d->blobs);
    net_wbuf_reset(&d->frame);
    rt_wire_encoder enc = { d->have, &d->blobs, &d->frame, d->seq + 1, 0, 0 };
    rt_wire_encode_frame(&enc, s, cam, vp, y0, y1, mask, d->interlace,
                         __atomic_load_n(&g_epoch, __ATOMIC_RELAXED));
    if (!net_wbuf_ok(&d->blobs) || !net_wbuf_ok(&d->frame)) return -1;
    double t0 = (double)net_time_us();

    pthread_mutex_lock(&d->mu);
    d->seq++;
    d->width = vp->width;
    d->y0 = y0; d->y1 = y1;
    d->mask = mask;
    d->pixels = pixels;
    d->gbuf = gbuf;
    d->job = JOB_QUEUED;
    pthread_mutex_unlock(&d->mu);
    wake_io(d);

    pthread_mutex_lock(&d->mu);
    while (d->job == JOB_QUEUED || d->job == JOB_SENT) pthread_cond_wait(&d->cv, &d->mu);
    int ok = d->job == JOB_DONE;
    if (!ok) {
        /* A failed band leaves the worker's blob cache in doubt; give
         * up on it (the multi renderer redraws the band elsewhere). */
        if (!d->dead) {
            d->dead = 1;
            d->quit = 1;
        }
    } else {
        d->stats.frames++;
        d->stats.render_ms = d->worker_ms;
        d->stats.total_ms = (float)(((double)net_time_us() - t0) / 1000.0);
        d->stats.sent_last = d->blobs.len + d->frame.len + NET_MSG_HEADER_SIZE;
        d->stats.received_last = d->received;
        d->stats.blobs_last = enc.blobs_new;
    }
    d->job = JOB_IDLE;
    d->pixels = NULL;
    d->gbuf = NULL;
    pthread_mutex_unlock(&d->mu);
    if (!ok) wake_io(d);
    return ok ? 0 : -1;
}

static void remote_render(rt_renderer *r, const scene *s, const scene_camera *cam,
                          const rt_viewport *vp, uint32_t *pixels, rt_gbuffer *gbuf) {
    (void)remote_band(r, s, cam, vp, pixels, gbuf, 0, vp->height, 0);
}

static void remote_set_interlace(rt_renderer *r, int field) {
    ((remote_data *)r->backend_data)->interlace = field;
}

static const char *remote_name(const rt_renderer *r) {
    return ((const remote_data *)r->backend_data)->name;
}

static void free_data(remote_data *d) {
    if (d->peer) net_peer_free(d->peer);
    if (d->wake != NET_SOCK_INVALID) net_close(d->wake);
    net_wbuf_free(&d->blobs);
    net_wbuf_free(&d->frame);
    rt_blob_set_destroy(d->have);
    pthread_mutex_destroy(&d->mu);
    pthread_cond_destroy(&d->cv);
    free(d);
}

static void remote_destroy(rt_renderer *r) {
    remote_data *d = r->backend_data;
    pthread_mutex_lock(&d->mu);
    d->quit = 1;
    pthread_mutex_unlock(&d->mu);
    if (d->io_started) {
        wake_io(d);
        pthread_join(d->io, NULL);
    }
    /* Say goodbye, briefly: the worker then knows we left on purpose. */
    if (net_peer_get_state(d->peer) == NET_PEER_READY) {
        net_peer_close(d->peer);
        uint64_t until = net_time_ms() + 200;
        net_msg m;
        net_sock sock = net_peer_socket(d->peer);
        while (net_time_ms() < until && net_peer_update(d->peer, &m) >= 0) {
            uint8_t ready;
            net_wait_readable(&sock, 1, 5, &ready);
        }
    }
    free_data(d);
    free(r);
}

int rt_remote_get_stats(const rt_renderer *r, rt_remote_stats *out) {
    if (!r || r->name_fn != remote_name) return -1;
    remote_data *d = r->backend_data;
    pthread_mutex_lock(&d->mu);
    *out = d->stats;
    out->connected = !d->dead;
    snprintf(out->reason, sizeof out->reason, "%s", d->reason);
    pthread_mutex_unlock(&d->mu);
    return 0;
}

rt_renderer *rt_remote_create(const char *address) {
    if (!address || !address[0]) return NULL;
    net_init();
    net_addr to;
    if (net_addr_parse(address, RT_REMOTE_PORT, &to) != 0) {
        fprintf(stderr, "rt_remote: can't resolve \"%s\"\n", address);
        return NULL;
    }
    remote_data *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    pthread_mutex_init(&d->mu, NULL);
    pthread_cond_init(&d->cv, NULL);
    net_wbuf_init(&d->blobs);
    net_wbuf_init(&d->frame);
    d->interlace = -1;
    d->wake = NET_SOCK_INVALID;
    d->have = rt_blob_set_create();

    net_peer_config cfg = {0};
    cfg.service = RT_REMOTE_SERVICE;
    cfg.version = RT_REMOTE_VERSION;
    cfg.max_payload = MAX_REPLY;
    cfg.timeout_ms = PEER_TIMEOUT_MS;
    d->peer = d->have ? net_peer_connect(&to, CONNECT_TIMEOUT_MS, &cfg) : NULL;
    if (!d->peer) {
        fprintf(stderr, "rt_remote: can't connect to %s\n", address);
        free_data(d);
        return NULL;
    }

    /* Handshake, on this thread. */
    uint64_t until = net_time_ms() + HANDSHAKE_TIMEOUT_MS;
    net_sock sock = net_peer_socket(d->peer);
    while (net_peer_get_state(d->peer) == NET_PEER_HANDSHAKE && net_time_ms() < until) {
        net_msg m;
        if (net_peer_update(d->peer, &m) < 0) break;
        uint8_t ready;
        net_wait_readable(&sock, 1, 20, &ready);
    }
    if (net_peer_get_state(d->peer) != NET_PEER_READY) {
        const char *why = net_peer_close_reason(d->peer);
        fprintf(stderr, "rt_remote: %s: %s\n", address, why[0] ? why : "no answer to hello");
        free_data(d);
        return NULL;
    }

    size_t blen;
    const uint8_t *blob = net_peer_remote_blob(d->peer, &blen);
    net_rbuf rb;
    net_rbuf_init(&rb, blob, blen);
    char wname[64], devices[48];
    net_get_str(&rb, wname, sizeof wname);
    net_get_str(&rb, devices, sizeof devices);
    if (!net_rbuf_ok(&rb) || !wname[0]) snprintf(wname, sizeof wname, "%s", address);
    if (devices[0]) snprintf(d->name, sizeof d->name, "%s (%s)", wname, devices);
    else snprintf(d->name, sizeof d->name, "%s", wname);
    snprintf(d->stats.worker, sizeof d->stats.worker, "%s", d->name);

    d->wake = net_udp_open(0, 0);
    d->wake_addr.ip = NET_IP_LOOPBACK;
    d->wake_addr.port = d->wake != NET_SOCK_INVALID ? net_local_port(d->wake) : 0;
    rt_renderer *r = calloc(1, sizeof *r);
    if (!r || d->wake == NET_SOCK_INVALID ||
        pthread_create(&d->io, NULL, io_main, d) != 0) {
        free(r);
        free_data(d);
        return NULL;
    }
    d->io_started = 1;

    r->destroy_fn       = remote_destroy;
    r->render_fn        = remote_render;
    r->name_fn          = remote_name;
    r->set_interlace_fn = remote_set_interlace;
    r->render_band_fn   = remote_band;
    r->backend_data     = d;
    return r;
}

int rt_remote_discover(int wait_ms, char (*addrs)[32], int max) {
    net_init();
    net_discovery_config dc;
    memset(&dc, 0, sizeof dc);
    dc.service = RT_REMOTE_SERVICE;
    dc.port = RT_REMOTE_PORT;
    net_discovery *d = net_discovery_open(&dc);
    if (!d) {
        fprintf(stderr, "rt_remote: can't listen on UDP %d for workers\n", RT_REMOTE_PORT);
        return 0;
    }
    /* Ask workers to announce now rather than at their next tick. */
    net_discovery_query(d);
    uint64_t until = net_time_ms() + (uint64_t)(wait_ms > 0 ? wait_ms : 0);
    net_sock sock = net_discovery_socket(d);
    while (net_time_ms() < until) {
        uint8_t ready;
        net_wait_readable(&sock, 1, 20, &ready);
        net_discovery_poll(d);
    }
    int count = 0, found = 0;
    const net_discovery_peer *peers = net_discovery_peers(d, &count);
    for (int i = 0; i < count && found < max; i++) {
        rt_remote_announce a;
        if (peers[i].version != RT_REMOTE_VERSION) continue;
        if (rt_remote_announce_decode(peers[i].app, peers[i].app_len, &a) != 0) continue;
        if (a.in_use) continue;
        net_addr_format(&peers[i].addr, addrs[found], 32);
        found++;
    }
    net_discovery_close(d);
    return found;
}
