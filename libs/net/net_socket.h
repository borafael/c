#ifndef NET_SOCKET_H
#define NET_SOCKET_H

#include <stddef.h>
#include <stdint.h>

/*
 * Thin, non-blocking TCP/UDP wrapper over BSD sockets (POSIX) and
 * Winsock (Windows). IPv4 only: this library targets home LANs.
 *
 * Every socket this module returns is non-blocking. I/O calls return:
 *   > 0              bytes transferred
 *   0                nothing to do right now (would block)
 *   NET_ERR          a socket error
 *   NET_ERR_CLOSED   the peer closed the connection (TCP receive only)
 *
 * Call net_init() once before anything else (it starts Winsock on
 * Windows and ignores SIGPIPE on POSIX) and net_shutdown() at exit.
 */

#define NET_ERR         (-1)
#define NET_ERR_CLOSED  (-2)

typedef intptr_t net_sock;
#define NET_SOCK_INVALID ((net_sock)-1)

/* IPv4 address + port, both in host byte order. */
typedef struct {
    uint32_t ip;
    uint16_t port;
} net_addr;

#define NET_IP_ANY        0x00000000u
#define NET_IP_LOOPBACK   0x7F000001u   /* 127.0.0.1 */
#define NET_IP_BROADCAST  0xFFFFFFFFu   /* 255.255.255.255 */

int  net_init(void);
void net_shutdown(void);

/* Monotonic clock in milliseconds and microseconds (arbitrary epoch). */
uint64_t net_time_ms(void);
uint64_t net_time_us(void);

/* Resolve "host" or "host:port" (port falls back to default_port).
 * Returns 0 on success, -1 on failure. Blocking (uses DNS). */
int  net_addr_parse(const char *text, uint16_t default_port, net_addr *out);
/* Format as "a.b.c.d:port" into buf (at least 22 bytes). Returns buf. */
char *net_addr_format(const net_addr *a, char *buf, size_t size);

void net_close(net_sock s);

/* ---- TCP ---- */

/* Listen on all interfaces. port 0 picks a free port (see
 * net_local_port). Returns NET_SOCK_INVALID on failure. */
net_sock net_tcp_listen(uint16_t port, int backlog);
/* Accept one pending connection, or NET_SOCK_INVALID if none is
 * waiting. The accepted socket is non-blocking with TCP_NODELAY. */
net_sock net_tcp_accept(net_sock listener, net_addr *peer);
/* Connect with a timeout (blocks the caller up to timeout_ms). The
 * returned socket is non-blocking with TCP_NODELAY. */
net_sock net_tcp_connect(const net_addr *to, int timeout_ms);

int net_send(net_sock s, const void *buf, size_t len);
int net_recv(net_sock s, void *buf, size_t cap);
/* Send all of buf, waiting for the socket to become writable as needed,
 * for at most timeout_ms in total. Returns 0 on success, NET_ERR on
 * error or timeout. */
int net_send_all(net_sock s, const void *buf, size_t len, int timeout_ms);
/* Half-close: no more sends, but keep receiving. The other side reads
 * everything sent so far and then sees the connection close. Closing a
 * socket outright while received data is unread makes the OS reset the
 * connection, which can destroy data still in flight to the peer. */
void net_tcp_shutdown_write(net_sock s);

/* ---- UDP ---- */

/* Open a UDP socket bound to port on all interfaces (0 = any port).
 * The address is reusable, so several processes on one machine can
 * listen for the same broadcasts. If allow_broadcast is non-zero the
 * socket may send to NET_IP_BROADCAST. */
net_sock net_udp_open(uint16_t port, int allow_broadcast);
int net_udp_send_to(net_sock s, const net_addr *to, const void *buf, size_t len);
int net_udp_recv_from(net_sock s, void *buf, size_t cap, net_addr *from);

/* ---- Misc ---- */

/* The local port a socket is bound to, or 0 on error. */
uint16_t net_local_port(net_sock s);

/* Wait until at least one socket is readable or timeout_ms passes
 * (negative = wait forever). ready[i] is set to 1 for each readable
 * socket (a listener is readable when a connection is pending).
 * Returns the number of ready sockets, 0 on timeout, NET_ERR on error. */
int net_wait_readable(const net_sock *socks, int n, int timeout_ms,
                      uint8_t *ready);

#endif /* NET_SOCKET_H */
