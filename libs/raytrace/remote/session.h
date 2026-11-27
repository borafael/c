/*
 * Worker side of remote rendering: one host connection's state (the
 * blob cache and the rebuilt scene) and the message handler that turns
 * FRAME requests into BAND replies. rtworker wraps this in discovery,
 * connection handling and resource offers; tests drive it directly.
 */
#ifndef RT_REMOTE_SESSION_H
#define RT_REMOTE_SESSION_H

#include <stddef.h>
#include <stdint.h>

#include "net_msg.h"
#include "net_peer.h"
#include "renderer.h"

typedef struct rt_remote_session rt_remote_session;

/* `local` draws the bands (borrowed; a multi renderer is fine, it then
 * splits each band across this machine's devices). */
rt_remote_session *rt_remote_session_create(rt_renderer *local);
void               rt_remote_session_destroy(rt_remote_session *s);

/* Handle one application message from the host, replying on p.
 * Returns 0, or -1 on a protocol error (close the connection). A frame
 * that can't be drawn is answered with FAIL and still returns 0. */
int rt_remote_session_handle(rt_remote_session *s, net_peer *p, const net_msg *msg);

typedef struct {
    uint64_t frames;          /* bands drawn */
    uint64_t failed;          /* frames answered with FAIL */
    float    render_ms;       /* last band */
    int      rows;            /* last band's height */
    int      width, height;   /* last frame size */
    size_t   blob_bytes;      /* cached large buffers */
    char     last_error[128];
} rt_remote_session_stats;

rt_remote_session_stats rt_remote_session_get_stats(const rt_remote_session *s);

/* The WELCOME blob a worker sends: its name and what it renders with.
 * The host shows "name (devices)". */
size_t rt_remote_welcome(uint8_t *out, size_t cap, const char *name, const char *devices);

/* What an rtworker announces on the LAN (the discovery app blob), for
 * hosts looking for workers and for rtscan. */
typedef struct {
    char     name[64];
    char     devices[48];      /* what it offers, e.g. "CPU x7" */
    char     machine_id[33];   /* sysinfo_machine_id, or empty */
    int      threads;          /* CPU threads offered */
    int      in_use;           /* serving a host right now */
    char     host[32];         /* which one, "a.b.c.d:port" */
} rt_remote_announce;

size_t rt_remote_announce_encode(const rt_remote_announce *a, uint8_t *out, size_t cap);
int    rt_remote_announce_decode(const uint8_t *in, size_t len, rt_remote_announce *a);

#endif
