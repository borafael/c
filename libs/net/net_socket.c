#include "net_socket.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  ifndef _WIN32_WINNT
#    define _WIN32_WINNT 0x0600   /* Vista+: WSAPoll and struct pollfd */
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <windows.h>
typedef SOCKET sys_sock;
typedef int    sys_len;
#  define SYS_INVALID INVALID_SOCKET
#  define poll WSAPoll
#else
#  include <arpa/inet.h>
#  include <errno.h>
#  include <fcntl.h>
#  include <netdb.h>
#  include <netinet/in.h>
#  include <netinet/tcp.h>
#  include <poll.h>
#  include <signal.h>
#  include <sys/socket.h>
#  include <time.h>
#  include <unistd.h>
typedef int       sys_sock;
typedef socklen_t sys_len;
#  define SYS_INVALID (-1)
#endif

/* MSG_NOSIGNAL (Linux) stops send() raising SIGPIPE on a dead peer;
 * elsewhere net_init ignores SIGPIPE instead. */
#ifndef MSG_NOSIGNAL
#  define MSG_NOSIGNAL 0
#endif

static sys_sock to_sys(net_sock s) { return (sys_sock)s; }
static net_sock from_sys(sys_sock s) {
    return s == SYS_INVALID ? NET_SOCK_INVALID : (net_sock)s;
}

/* Non-zero if the last socket call failed only because it would block. */
static int would_block(void) {
#ifdef _WIN32
    int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS;
#endif
}

static int interrupted(void) {
#ifdef _WIN32
    return WSAGetLastError() == WSAEINTR;
#else
    return errno == EINTR;
#endif
}

static int set_nonblocking(sys_sock s) {
#ifdef _WIN32
    u_long on = 1;
    return ioctlsocket(s, FIONBIO, &on) == 0 ? 0 : -1;
#else
    int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0) return -1;
    return fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0 ? 0 : -1;
#endif
}

static void set_opt_int(sys_sock s, int level, int name, int value) {
    setsockopt(s, level, name, (const char *)&value, sizeof value);
}

static void to_sockaddr(const net_addr *a, struct sockaddr_in *sa) {
    memset(sa, 0, sizeof *sa);
    sa->sin_family = AF_INET;
    sa->sin_addr.s_addr = htonl(a->ip);
    sa->sin_port = htons(a->port);
}

static void from_sockaddr(const struct sockaddr_in *sa, net_addr *a) {
    a->ip = ntohl(sa->sin_addr.s_addr);
    a->port = ntohs(sa->sin_port);
}

int net_init(void) {
#ifdef _WIN32
    WSADATA wsa;
    return WSAStartup(MAKEWORD(2, 2), &wsa) == 0 ? 0 : -1;
#else
    signal(SIGPIPE, SIG_IGN);
    return 0;
#endif
}

void net_shutdown(void) {
#ifdef _WIN32
    WSACleanup();
#endif
}

uint64_t net_time_us(void) {
#ifdef _WIN32
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (uint64_t)(now.QuadPart / freq.QuadPart) * 1000000u +
           (uint64_t)(now.QuadPart % freq.QuadPart) * 1000000u / (uint64_t)freq.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
#endif
}

uint64_t net_time_ms(void) {
    return net_time_us() / 1000u;
}

int net_addr_parse(const char *text, uint16_t default_port, net_addr *out) {
    if (!text || !*text) return -1;
    char host[256];
    long port = default_port;

    const char *colon = strrchr(text, ':');
    size_t host_len = colon ? (size_t)(colon - text) : strlen(text);
    if (host_len == 0 || host_len >= sizeof host) return -1;
    memcpy(host, text, host_len);
    host[host_len] = '\0';
    if (colon) {
        char *end = NULL;
        port = strtol(colon + 1, &end, 10);
        if (end == colon + 1 || *end != '\0' || port < 0 || port > 65535) return -1;
    }

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) return -1;
    struct sockaddr_in sa;
    memcpy(&sa, res->ai_addr, sizeof sa);
    freeaddrinfo(res);

    out->ip = ntohl(sa.sin_addr.s_addr);
    out->port = (uint16_t)port;
    return 0;
}

char *net_addr_format(const net_addr *a, char *buf, size_t size) {
    snprintf(buf, size, "%u.%u.%u.%u:%u",
             (unsigned)(a->ip >> 24) & 0xFF, (unsigned)(a->ip >> 16) & 0xFF,
             (unsigned)(a->ip >> 8) & 0xFF, (unsigned)a->ip & 0xFF,
             (unsigned)a->port);
    return buf;
}

void net_close(net_sock s) {
    if (s == NET_SOCK_INVALID) return;
#ifdef _WIN32
    closesocket(to_sys(s));
#else
    close(to_sys(s));
#endif
}

/* ---- TCP ---- */

void net_tcp_shutdown_write(net_sock s) {
    if (s == NET_SOCK_INVALID) return;
#ifdef _WIN32
    shutdown(to_sys(s), SD_SEND);
#else
    shutdown(to_sys(s), SHUT_WR);
#endif
}

net_sock net_tcp_listen(uint16_t port, int backlog) {
    sys_sock s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == SYS_INVALID) return NET_SOCK_INVALID;
#ifndef _WIN32
    /* On Windows SO_REUSEADDR lets another process steal the port, so
     * only set it on POSIX, where it just allows quick restarts. */
    set_opt_int(s, SOL_SOCKET, SO_REUSEADDR, 1);
#endif
    net_addr any = { NET_IP_ANY, port };
    struct sockaddr_in sa;
    to_sockaddr(&any, &sa);
    if (bind(s, (struct sockaddr *)&sa, sizeof sa) != 0 ||
        listen(s, backlog > 0 ? backlog : 8) != 0 ||
        set_nonblocking(s) != 0) {
        net_close(from_sys(s));
        return NET_SOCK_INVALID;
    }
    return from_sys(s);
}

net_sock net_tcp_accept(net_sock listener, net_addr *peer) {
    struct sockaddr_in sa;
    sys_len len = sizeof sa;
    sys_sock s = accept(to_sys(listener), (struct sockaddr *)&sa, &len);
    if (s == SYS_INVALID) return NET_SOCK_INVALID;
    if (set_nonblocking(s) != 0) {
        net_close(from_sys(s));
        return NET_SOCK_INVALID;
    }
    set_opt_int(s, IPPROTO_TCP, TCP_NODELAY, 1);
    if (peer) from_sockaddr(&sa, peer);
    return from_sys(s);
}

net_sock net_tcp_connect(const net_addr *to, int timeout_ms) {
    sys_sock s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == SYS_INVALID) return NET_SOCK_INVALID;
    if (set_nonblocking(s) != 0) {
        net_close(from_sys(s));
        return NET_SOCK_INVALID;
    }
    set_opt_int(s, IPPROTO_TCP, TCP_NODELAY, 1);

    struct sockaddr_in sa;
    to_sockaddr(to, &sa);
    if (connect(s, (struct sockaddr *)&sa, sizeof sa) == 0) return from_sys(s);
    if (!would_block()) {
        net_close(from_sys(s));
        return NET_SOCK_INVALID;
    }

    /* Wait for the connect to finish, then check whether it succeeded. */
    struct pollfd pfd = { .fd = s, .events = POLLOUT };
    int r = poll(&pfd, 1, timeout_ms);
    if (r <= 0) {
        net_close(from_sys(s));
        return NET_SOCK_INVALID;
    }
    int err = 0;
    sys_len len = sizeof err;
    if (getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&err, &len) != 0 || err != 0) {
        net_close(from_sys(s));
        return NET_SOCK_INVALID;
    }
    return from_sys(s);
}

int net_send(net_sock s, const void *buf, size_t len) {
    if (len == 0) return 0;
    if (len > 0x40000000u) len = 0x40000000u;   /* keep the result in int range */
    for (;;) {
#ifdef _WIN32
        int n = send(to_sys(s), (const char *)buf, (int)len, 0);
#else
        ssize_t n = send(to_sys(s), buf, len, MSG_NOSIGNAL);
#endif
        if (n >= 0) return (int)n;
        if (interrupted()) continue;
        return would_block() ? 0 : NET_ERR;
    }
}

int net_recv(net_sock s, void *buf, size_t cap) {
    if (cap == 0) return 0;
    if (cap > 0x40000000u) cap = 0x40000000u;
    for (;;) {
#ifdef _WIN32
        int n = recv(to_sys(s), (char *)buf, (int)cap, 0);
#else
        ssize_t n = recv(to_sys(s), buf, cap, 0);
#endif
        if (n > 0) return (int)n;
        if (n == 0) return NET_ERR_CLOSED;
        if (interrupted()) continue;
        return would_block() ? 0 : NET_ERR;
    }
}

int net_send_all(net_sock s, const void *buf, size_t len, int timeout_ms) {
    const uint8_t *p = buf;
    uint64_t deadline = net_time_ms() + (uint64_t)(timeout_ms > 0 ? timeout_ms : 0);
    while (len > 0) {
        int n = net_send(s, p, len);
        if (n < 0) return NET_ERR;
        if (n > 0) {
            p += n;
            len -= (size_t)n;
            continue;
        }
        uint64_t now = net_time_ms();
        if (now >= deadline) return NET_ERR;
        struct pollfd pfd = { .fd = to_sys(s), .events = POLLOUT };
        if (poll(&pfd, 1, (int)(deadline - now)) < 0 && !interrupted()) return NET_ERR;
    }
    return 0;
}

/* ---- UDP ---- */

net_sock net_udp_open(uint16_t port, int allow_broadcast) {
    sys_sock s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == SYS_INVALID) return NET_SOCK_INVALID;
    set_opt_int(s, SOL_SOCKET, SO_REUSEADDR, 1);
#ifdef SO_REUSEPORT
    /* BSD/macOS need SO_REUSEPORT for several processes to bind the
     * same UDP port; broadcasts are then delivered to all of them. */
    set_opt_int(s, SOL_SOCKET, SO_REUSEPORT, 1);
#endif
    if (allow_broadcast) set_opt_int(s, SOL_SOCKET, SO_BROADCAST, 1);

    net_addr any = { NET_IP_ANY, port };
    struct sockaddr_in sa;
    to_sockaddr(&any, &sa);
    if (bind(s, (struct sockaddr *)&sa, sizeof sa) != 0 || set_nonblocking(s) != 0) {
        net_close(from_sys(s));
        return NET_SOCK_INVALID;
    }
    return from_sys(s);
}

int net_udp_send_to(net_sock s, const net_addr *to, const void *buf, size_t len) {
    struct sockaddr_in sa;
    to_sockaddr(to, &sa);
    for (;;) {
#ifdef _WIN32
        int n = sendto(to_sys(s), (const char *)buf, (int)len, 0,
                       (struct sockaddr *)&sa, sizeof sa);
#else
        ssize_t n = sendto(to_sys(s), buf, len, 0, (struct sockaddr *)&sa, sizeof sa);
#endif
        if (n >= 0) return (int)n;
        if (interrupted()) continue;
        return would_block() ? 0 : NET_ERR;
    }
}

int net_udp_recv_from(net_sock s, void *buf, size_t cap, net_addr *from) {
    struct sockaddr_in sa;
    sys_len len = sizeof sa;
    for (;;) {
#ifdef _WIN32
        int n = recvfrom(to_sys(s), (char *)buf, (int)cap, 0, (struct sockaddr *)&sa, &len);
        /* A datagram larger than buf: Winsock reports an error, POSIX
         * truncates silently. Treat both as a received (truncated) packet. */
        if (n < 0 && WSAGetLastError() == WSAEMSGSIZE) n = (int)cap;
        /* ICMP port-unreachable from an earlier sendto surfaces here on
         * Windows; it says nothing about this socket, so skip it. */
        if (n < 0 && WSAGetLastError() == WSAECONNRESET) continue;
#else
        ssize_t n = recvfrom(to_sys(s), buf, cap, 0, (struct sockaddr *)&sa, &len);
#endif
        if (n >= 0) {
            if (from) from_sockaddr(&sa, from);
            return (int)n;
        }
        if (interrupted()) continue;
        return would_block() ? 0 : NET_ERR;
    }
}

/* ---- Misc ---- */

uint16_t net_local_port(net_sock s) {
    struct sockaddr_in sa;
    sys_len len = sizeof sa;
    if (getsockname(to_sys(s), (struct sockaddr *)&sa, &len) != 0) return 0;
    return ntohs(sa.sin_port);
}

int net_wait_readable(const net_sock *socks, int n, int timeout_ms, uint8_t *ready) {
    struct pollfd stack_fds[16];
    struct pollfd *fds = n <= 16 ? stack_fds : malloc(sizeof *fds * (size_t)n);
    if (!fds) return NET_ERR;
    for (int i = 0; i < n; i++) {
        fds[i].fd = to_sys(socks[i]);
        fds[i].events = POLLIN;
        fds[i].revents = 0;
    }
    int r;
    do {
        r = poll(fds, (unsigned)n, timeout_ms);
    } while (r < 0 && interrupted());
    if (r > 0) {
        for (int i = 0; i < n; i++)
            ready[i] = (fds[i].revents & (POLLIN | POLLHUP | POLLERR)) ? 1 : 0;
    } else if (r == 0) {
        memset(ready, 0, (size_t)n);
    }
    if (fds != stack_fds) free(fds);
    return r < 0 ? NET_ERR : r;
}
