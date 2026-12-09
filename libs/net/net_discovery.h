#ifndef NET_DISCOVERY_H
#define NET_DISCOVERY_H

#include <stddef.h>
#include <stdint.h>

#include "net_socket.h"

/*
 * LAN service discovery over UDP broadcast.
 *
 * A process that offers a service *announces* it: every interval it
 * sends a small datagram naming the service, its version, the TCP port
 * to connect to, and an opaque application blob (hardware summary,
 * status, ...). Processes looking for the service *listen* and keep a
 * table of who is out there. A peer that stops announcing expires; one
 * that shuts down cleanly sends a goodbye and disappears at once. A
 * listener can also send a query, which makes announcers announce
 * straight away instead of waiting for their next interval.
 *
 * Every datagram goes to the configured targets, the broadcast address
 * by default. Replies to queries are announces to those same targets,
 * never unicasts to the querier: several processes on one machine may
 * share the discovery port, and a unicast datagram reaches only one of
 * them.
 *
 * Datagrams for other services, malformed datagrams and our own
 * announces are ignored. Nothing here is authenticated: this is for
 * finding peers on a trusted home network, and the TCP handshake
 * (net_peer) is where a connection is accepted or refused.
 *
 * Single-threaded and non-blocking: call net_discovery_poll regularly,
 * or wait on net_discovery_socket with net_wait_readable.
 */

#define NET_DISCOVERY_SERVICE_MAX  32    /* bytes, including the NUL */
#define NET_DISCOVERY_APP_MAX      1024  /* application blob */
#define NET_DISCOVERY_TARGETS_MAX  8
#define NET_DISCOVERY_PEERS_MAX    256

typedef struct {
    uint64_t instance;          /* random per process: the peer's identity */
    net_addr addr;              /* sender's IP + announced TCP port */
    uint16_t version;
    uint16_t app_len;
    uint8_t  app[NET_DISCOVERY_APP_MAX];
    uint64_t first_seen_ms;
    uint64_t last_seen_ms;
} net_discovery_peer;

typedef enum {
    NET_DISCOVERY_FOUND,        /* first announce from this instance */
    NET_DISCOVERY_UPDATED,      /* address, version or app blob changed */
    NET_DISCOVERY_LOST          /* expired or said goodbye */
} net_discovery_event;

typedef void (*net_discovery_cb)(void *user, net_discovery_event ev,
                                 const net_discovery_peer *peer);

typedef struct {
    const char *service;        /* required; shorter than SERVICE_MAX */
    uint16_t    port;           /* UDP port to bind (0 = any, for tests) */

    /* Where datagrams go. ntargets == 0 means {broadcast, port}. */
    net_addr    targets[NET_DISCOVERY_TARGETS_MAX];
    int         ntargets;

    /* Announcing. Leave announce at 0 to only listen. */
    int         announce;
    uint16_t    version;
    uint16_t    tcp_port;
    const void *app;
    size_t      app_len;        /* at most APP_MAX */

    int         interval_ms;    /* announce period (default 1000) */
    int         expiry_ms;      /* forget silent peers (default 3500) */
    uint64_t    instance;       /* 0 = pick a random one */

    net_discovery_cb on_event;  /* optional */
    void            *user;
} net_discovery_config;

typedef struct {
    uint64_t received;          /* datagrams read */
    uint64_t rejected;          /* malformed, or the peer table was full */
    uint64_t ignored;           /* other services, or our own */
    uint64_t sent;
} net_discovery_stats;

typedef struct net_discovery net_discovery;

/* Open the socket and, if listening, send a first query; if announcing,
 * send a first announce. Returns NULL on failure (bad config, or the
 * port could not be bound). */
net_discovery *net_discovery_open(const net_discovery_config *cfg);
/* Send a goodbye (if announcing) and close. */
void net_discovery_close(net_discovery *d);

/* Read pending datagrams, announce when due, expire silent peers. Fires
 * events through the callback. Never blocks. */
void net_discovery_poll(net_discovery *d);

/* Ask announcers to announce now. */
void net_discovery_query(net_discovery *d);

/* Replace the application blob (e.g. status changed) and announce it. */
int  net_discovery_set_app(net_discovery *d, const void *app, size_t len);

/* The current peer table (valid until the next poll). */
const net_discovery_peer *net_discovery_peers(const net_discovery *d, int *count);

net_sock  net_discovery_socket(const net_discovery *d);
uint16_t  net_discovery_port(const net_discovery *d);
uint64_t  net_discovery_instance(const net_discovery *d);
net_discovery_stats net_discovery_get_stats(const net_discovery *d);

/* 64 random-ish bits from the clock, process id and address-space
 * layout. Good enough to tell processes apart, not for cryptography. */
uint64_t net_random_u64(void);

#endif /* NET_DISCOVERY_H */
