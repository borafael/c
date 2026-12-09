#include <check.h>
#include <stdlib.h>
#include <string.h>

#include "net_buf.h"
#include "net_msg.h"
#include "net_socket.h"

/* Loopback tests: everything stays on 127.0.0.1 with OS-assigned ports,
 * so they run without network access and in parallel with other tests. */

static void setup(void)    { ck_assert_int_eq(net_init(), 0); }
static void teardown(void) { net_shutdown(); }

/* Connect a client to a fresh listener and accept it. */
static void tcp_pair(net_sock *listener, net_sock *client, net_sock *server) {
    *listener = net_tcp_listen(0, 4);
    ck_assert(*listener != NET_SOCK_INVALID);
    uint16_t port = net_local_port(*listener);
    ck_assert_uint_ne(port, 0);

    net_addr to = { NET_IP_LOOPBACK, port };
    *client = net_tcp_connect(&to, 2000);
    ck_assert(*client != NET_SOCK_INVALID);

    uint8_t ready = 0;
    ck_assert_int_eq(net_wait_readable(listener, 1, 2000, &ready), 1);
    net_addr peer;
    *server = net_tcp_accept(*listener, &peer);
    ck_assert(*server != NET_SOCK_INVALID);
    ck_assert_uint_eq(peer.ip, NET_IP_LOOPBACK);
}

/* Receive until `want` bytes arrive or 2 s pass. */
static size_t recv_n(net_sock s, uint8_t *buf, size_t want) {
    size_t got = 0;
    uint64_t deadline = net_time_ms() + 2000;
    while (got < want && net_time_ms() < deadline) {
        uint8_t ready;
        net_wait_readable(&s, 1, 100, &ready);
        int n = net_recv(s, buf + got, want - got);
        if (n < 0) break;
        got += (size_t)n;
    }
    return got;
}

START_TEST(test_addr_parse_and_format)
{
    net_addr a;
    ck_assert_int_eq(net_addr_parse("127.0.0.1:7420", 1, &a), 0);
    ck_assert_uint_eq(a.ip, NET_IP_LOOPBACK);
    ck_assert_uint_eq(a.port, 7420);
    ck_assert_int_eq(net_addr_parse("10.1.2.3", 99, &a), 0);
    ck_assert_uint_eq(a.ip, 0x0A010203u);
    ck_assert_uint_eq(a.port, 99);
    char buf[32];
    ck_assert_str_eq(net_addr_format(&a, buf, sizeof buf), "10.1.2.3:99");

    ck_assert_int_eq(net_addr_parse("1.2.3.4:", 1, &a), -1);
    ck_assert_int_eq(net_addr_parse("1.2.3.4:70000", 1, &a), -1);
    ck_assert_int_eq(net_addr_parse(":80", 1, &a), -1);
    ck_assert_int_eq(net_addr_parse("", 1, &a), -1);
}
END_TEST

START_TEST(test_accept_with_nothing_pending)
{
    net_sock l = net_tcp_listen(0, 4);
    ck_assert(l != NET_SOCK_INVALID);
    ck_assert(net_tcp_accept(l, NULL) == NET_SOCK_INVALID);
    net_close(l);
}
END_TEST

START_TEST(test_tcp_roundtrip)
{
    net_sock l, c, s;
    tcp_pair(&l, &c, &s);

    /* Nothing sent yet: a non-blocking recv returns 0. */
    uint8_t buf[64];
    ck_assert_int_eq(net_recv(s, buf, sizeof buf), 0);

    const char *hello = "hello, worker";
    ck_assert_int_eq(net_send_all(c, hello, strlen(hello), 2000), 0);
    ck_assert_uint_eq(recv_n(s, buf, strlen(hello)), strlen(hello));
    ck_assert(memcmp(buf, hello, strlen(hello)) == 0);

    net_close(c);
    net_close(s);
    net_close(l);
}
END_TEST

START_TEST(test_tcp_peer_close_detected)
{
    net_sock l, c, s;
    tcp_pair(&l, &c, &s);
    net_close(c);

    uint8_t buf[8], ready;
    ck_assert_int_eq(net_wait_readable(&s, 1, 2000, &ready), 1);
    ck_assert_int_eq(net_recv(s, buf, sizeof buf), NET_ERR_CLOSED);
    net_close(s);
    net_close(l);
}
END_TEST

START_TEST(test_tcp_large_transfer_with_framing)
{
    /* 4 MB of framed messages: exercises partial sends/receives and the
     * stream reassembling messages across arbitrary recv boundaries. */
    net_sock l, c, s;
    tcp_pair(&l, &c, &s);

    enum { MSGS = 64, WORDS = 16384 };   /* 64 x 64 KB */
    net_wbuf w;
    net_wbuf_init(&w);
    for (uint32_t m = 0; m < MSGS; m++) {
        size_t start = net_msg_begin(&w, (uint16_t)m);
        for (uint32_t k = 0; k < WORDS; k++) net_put_u32(&w, m * WORDS + k);
        net_msg_end(&w, start);
    }
    ck_assert(net_wbuf_ok(&w));

    net_msg_stream st;
    net_msg_stream_init(&st, WORDS * 4);
    size_t sent = 0;
    uint32_t received = 0;
    uint8_t chunk[8192];
    uint64_t deadline = net_time_ms() + 10000;
    while (received < MSGS && net_time_ms() < deadline) {
        if (sent < w.len) {
            int n = net_send(c, w.data + sent, w.len - sent);
            ck_assert_int_ge(n, 0);
            sent += (size_t)n;
        }
        int n = net_recv(s, chunk, sizeof chunk);
        ck_assert_int_ge(n, 0);
        if (n > 0) ck_assert_int_eq(net_msg_stream_feed(&st, chunk, (size_t)n), 0);
        net_msg msg;
        while (net_msg_stream_next(&st, &msg) == 1) {
            ck_assert_uint_eq(msg.type, received);
            ck_assert_uint_eq(msg.len, WORDS * 4);
            net_rbuf r;
            net_rbuf_init(&r, msg.payload, msg.len);
            ck_assert_uint_eq(net_get_u32(&r), received * WORDS);
            r.pos = msg.len - 4;
            ck_assert_uint_eq(net_get_u32(&r), received * WORDS + WORDS - 1);
            received++;
        }
    }
    ck_assert_uint_eq(received, MSGS);

    net_msg_stream_free(&st);
    net_wbuf_free(&w);
    net_close(c);
    net_close(s);
    net_close(l);
}
END_TEST

START_TEST(test_connect_refused)
{
    /* Grab a free port, close it, then connect: nothing listens there. */
    net_sock l = net_tcp_listen(0, 1);
    uint16_t port = net_local_port(l);
    net_close(l);
    net_addr to = { NET_IP_LOOPBACK, port };
    ck_assert(net_tcp_connect(&to, 1000) == NET_SOCK_INVALID);
}
END_TEST

START_TEST(test_udp_roundtrip)
{
    net_sock a = net_udp_open(0, 0);
    net_sock b = net_udp_open(0, 0);
    ck_assert(a != NET_SOCK_INVALID && b != NET_SOCK_INVALID);

    uint8_t buf[64];
    net_addr from;
    ck_assert_int_eq(net_udp_recv_from(b, buf, sizeof buf, &from), 0);

    net_addr to = { NET_IP_LOOPBACK, net_local_port(b) };
    ck_assert_int_eq(net_udp_send_to(a, &to, "ping", 4), 4);

    uint8_t ready;
    ck_assert_int_eq(net_wait_readable(&b, 1, 2000, &ready), 1);
    ck_assert_int_eq(net_udp_recv_from(b, buf, sizeof buf, &from), 4);
    ck_assert(memcmp(buf, "ping", 4) == 0);
    ck_assert_uint_eq(from.ip, NET_IP_LOOPBACK);
    ck_assert_uint_eq(from.port, net_local_port(a));

    net_close(a);
    net_close(b);
}
END_TEST

START_TEST(test_udp_two_listeners_same_port)
{
    /* Discovery relies on several processes binding one UDP port. */
    net_sock a = net_udp_open(0, 1);
    ck_assert(a != NET_SOCK_INVALID);
    net_sock b = net_udp_open(net_local_port(a), 1);
    ck_assert(b != NET_SOCK_INVALID);
    net_close(a);
    net_close(b);
}
END_TEST

START_TEST(test_wait_readable_timeout)
{
    net_sock a = net_udp_open(0, 0);
    uint8_t ready = 1;
    uint64_t t0 = net_time_ms();
    ck_assert_int_eq(net_wait_readable(&a, 1, 50, &ready), 0);
    ck_assert_uint_eq(ready, 0);
    ck_assert_uint_ge(net_time_ms() - t0, 40);
    net_close(a);
}
END_TEST

START_TEST(test_time_monotonic)
{
    uint64_t a = net_time_us();
    uint64_t b = net_time_us();
    ck_assert_uint_ge(b, a);
}
END_TEST

static Suite *net_socket_suite(void) {
    Suite *s = suite_create("net_socket");
    TCase *tc = tcase_create("loopback");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_set_timeout(tc, 20);
    tcase_add_test(tc, test_addr_parse_and_format);
    tcase_add_test(tc, test_accept_with_nothing_pending);
    tcase_add_test(tc, test_tcp_roundtrip);
    tcase_add_test(tc, test_tcp_peer_close_detected);
    tcase_add_test(tc, test_tcp_large_transfer_with_framing);
    tcase_add_test(tc, test_connect_refused);
    tcase_add_test(tc, test_udp_roundtrip);
    tcase_add_test(tc, test_udp_two_listeners_same_port);
    tcase_add_test(tc, test_wait_readable_timeout);
    tcase_add_test(tc, test_time_monotonic);
    suite_add_tcase(s, tc);
    return s;
}

int main(void) {
    SRunner *sr = srunner_create(net_socket_suite());
    srunner_run_all(sr, CK_NORMAL);
    int failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
