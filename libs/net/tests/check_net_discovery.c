#include <check.h>
#include <stdlib.h>
#include <string.h>

#include "net_buf.h"
#include "net_discovery.h"
#include "net_socket.h"

/* Loopback tests. Broadcast isn't reliable on loopback (and unicast to a
 * port shared by several sockets reaches only one), so each side sends
 * straight to the other's port. Real broadcast is covered by the
 * multi-container tests under docker/. */

static void setup(void)    { ck_assert_int_eq(net_init(), 0); }
static void teardown(void) { net_shutdown(); }

/* ---- event recording ---- */

typedef struct {
    int found, updated, lost;
    net_discovery_peer last;
} events;

static void on_event(void *user, net_discovery_event ev, const net_discovery_peer *p) {
    events *e = user;
    if (ev == NET_DISCOVERY_FOUND)   e->found++;
    if (ev == NET_DISCOVERY_UPDATED) e->updated++;
    if (ev == NET_DISCOVERY_LOST)    e->lost++;
    e->last = *p;
}

/* A free UDP port: bind, read, release. */
static uint16_t free_udp_port(void) {
    net_sock s = net_udp_open(0, 0);
    ck_assert(s != NET_SOCK_INVALID);
    uint16_t port = net_local_port(s);
    net_close(s);
    return port;
}

/* Poll both until *counter reaches want or timeout_ms passes. */
static int pump_until(net_discovery *a, net_discovery *b, const int *counter,
                      int want, int timeout_ms) {
    uint64_t deadline = net_time_ms() + (uint64_t)timeout_ms;
    while (*counter < want && net_time_ms() < deadline) {
        net_sock socks[2];
        int n = 0;
        if (a) socks[n++] = net_discovery_socket(a);
        if (b) socks[n++] = net_discovery_socket(b);
        uint8_t ready[2];
        net_wait_readable(socks, n, 10, ready);
        if (a) net_discovery_poll(a);
        if (b) net_discovery_poll(b);
    }
    return *counter >= want;
}

/* A listener on port pl that talks to pa, and an announcer on pa that
 * talks to pl. */
static net_discovery_config listener_cfg(uint16_t pl, uint16_t pa, events *e) {
    net_discovery_config c;
    memset(&c, 0, sizeof c);
    c.service = "test-svc";
    c.port = pl;
    c.targets[0] = (net_addr){ NET_IP_LOOPBACK, pa };
    c.ntargets = 1;
    c.on_event = on_event;
    c.user = e;
    return c;
}

static net_discovery_config announcer_cfg(uint16_t pa, uint16_t pl) {
    net_discovery_config c;
    memset(&c, 0, sizeof c);
    c.service = "test-svc";
    c.port = pa;
    c.targets[0] = (net_addr){ NET_IP_LOOPBACK, pl };
    c.ntargets = 1;
    c.announce = 1;
    c.version = 7;
    c.tcp_port = 4242;
    c.app = "cpu=8";
    c.app_len = 5;
    return c;
}

START_TEST(test_open_rejects_bad_config)
{
    net_discovery_config c;
    memset(&c, 0, sizeof c);
    ck_assert_ptr_null(net_discovery_open(&c));              /* no service */
    c.service = "0123456789012345678901234567890123456789";  /* too long */
    ck_assert_ptr_null(net_discovery_open(&c));
    c.service = "svc";
    c.announce = 1;                                          /* no tcp port */
    ck_assert_ptr_null(net_discovery_open(&c));
    c.tcp_port = 1;
    c.app_len = NET_DISCOVERY_APP_MAX + 1;
    ck_assert_ptr_null(net_discovery_open(&c));
    c.app_len = 0;
    c.ntargets = NET_DISCOVERY_TARGETS_MAX + 1;
    ck_assert_ptr_null(net_discovery_open(&c));
}
END_TEST

START_TEST(test_announce_found)
{
    events e = {0};
    uint16_t pl = free_udp_port(), pa = free_udp_port();
    net_discovery_config lc = listener_cfg(pl, pa, &e);
    net_discovery *l = net_discovery_open(&lc);
    ck_assert_ptr_nonnull(l);
    net_discovery_config ac = announcer_cfg(pa, pl);
    net_discovery *a = net_discovery_open(&ac);
    ck_assert_ptr_nonnull(a);

    ck_assert(pump_until(l, a, &e.found, 1, 2000));
    ck_assert_uint_eq(e.last.instance, net_discovery_instance(a));
    ck_assert_uint_eq(e.last.addr.ip, NET_IP_LOOPBACK);
    ck_assert_uint_eq(e.last.addr.port, 4242);
    ck_assert_uint_eq(e.last.version, 7);
    ck_assert_uint_eq(e.last.app_len, 5);
    ck_assert(memcmp(e.last.app, "cpu=8", 5) == 0);

    int n;
    const net_discovery_peer *peers = net_discovery_peers(l, &n);
    ck_assert_int_eq(n, 1);
    ck_assert_uint_eq(peers[0].instance, net_discovery_instance(a));

    /* Repeated identical announces don't fire UPDATED. */
    net_discovery_set_app(a, "cpu=8", 5);
    pump_until(l, a, &e.updated, 1, 200);
    ck_assert_int_eq(e.updated, 0);
    ck_assert_int_eq(e.found, 1);

    net_discovery_close(a);
    net_discovery_close(l);
}
END_TEST

START_TEST(test_update_and_bye)
{
    events e = {0};
    uint16_t pl = free_udp_port(), pa = free_udp_port();
    net_discovery_config lc = listener_cfg(pl, pa, &e);
    net_discovery *l = net_discovery_open(&lc);
    net_discovery_config ac = announcer_cfg(pa, pl);
    net_discovery *a = net_discovery_open(&ac);
    ck_assert(pump_until(l, a, &e.found, 1, 2000));

    ck_assert_int_eq(net_discovery_set_app(a, "busy", 4), 0);
    ck_assert(pump_until(l, a, &e.updated, 1, 2000));
    ck_assert(memcmp(e.last.app, "busy", 4) == 0);

    net_discovery_close(a);                     /* sends BYE */
    ck_assert(pump_until(l, NULL, &e.lost, 1, 1000));
    int n;
    net_discovery_peers(l, &n);
    ck_assert_int_eq(n, 0);
    net_discovery_close(l);
}
END_TEST

START_TEST(test_silent_peer_expires)
{
    events e = {0};
    uint16_t pl = free_udp_port(), pa = free_udp_port();
    net_discovery_config lc = listener_cfg(pl, pa, &e);
    lc.expiry_ms = 200;
    net_discovery *l = net_discovery_open(&lc);
    net_discovery_config ac = announcer_cfg(pa, pl);
    net_discovery *a = net_discovery_open(&ac);  /* announces once on open */
    ck_assert(pump_until(l, NULL, &e.found, 1, 2000));

    /* The announcer is never polled again: it goes silent, like a
     * laptop that lost power. */
    uint64_t t0 = net_time_ms();
    ck_assert(pump_until(l, NULL, &e.lost, 1, 2000));
    ck_assert_uint_ge(net_time_ms() - t0, 150);

    net_discovery_close(l);
    net_discovery_close(a);
}
END_TEST

START_TEST(test_query_triggers_announce)
{
    events e = {0};
    uint16_t pl = free_udp_port(), pa = free_udp_port();
    net_discovery_config lc = listener_cfg(pl, pa, &e);
    net_discovery *l = net_discovery_open(&lc);
    net_discovery_config ac = announcer_cfg(pa, pl);
    ac.interval_ms = 60000;                      /* only the opening announce */
    net_discovery *a = net_discovery_open(&ac);
    ck_assert(pump_until(l, a, &e.found, 1, 2000));

    /* Past the query rate limit, a query gets an immediate announce. */
    int dummy = 0;
    pump_until(l, a, &dummy, 1, 250);
    uint64_t sent = net_discovery_get_stats(a).sent;
    net_discovery_query(l);
    uint64_t deadline = net_time_ms() + 1000;
    while (net_discovery_get_stats(a).sent == sent && net_time_ms() < deadline)
        pump_until(l, a, &dummy, 1, 20);
    ck_assert_uint_gt(net_discovery_get_stats(a).sent, sent);

    net_discovery_close(a);
    net_discovery_close(l);
}
END_TEST

START_TEST(test_own_announces_ignored)
{
    net_discovery_config c;
    memset(&c, 0, sizeof c);
    c.service = "test-svc";
    c.port = free_udp_port();
    c.targets[0] = (net_addr){ NET_IP_LOOPBACK, c.port };   /* talk to itself */
    c.ntargets = 1;
    c.announce = 1;
    c.tcp_port = 1;
    net_discovery *d = net_discovery_open(&c);
    ck_assert_ptr_nonnull(d);
    int dummy = 0;
    pump_until(d, NULL, &dummy, 1, 100);
    int n;
    net_discovery_peers(d, &n);
    ck_assert_int_eq(n, 0);
    ck_assert_uint_gt(net_discovery_get_stats(d).ignored, 0);
    net_discovery_close(d);
}
END_TEST

/* Build a datagram by hand, as an attacker or a buggy peer would. */
static void raw_announce(net_wbuf *w, uint32_t magic, uint8_t proto, uint8_t kind,
                         uint64_t instance, const char *service,
                         uint16_t tcp_port, uint16_t app_len, size_t app_bytes) {
    net_wbuf_reset(w);
    net_put_u32(w, magic);
    net_put_u8(w, proto);
    net_put_u8(w, kind);
    net_put_u64(w, instance);
    net_put_str(w, service);
    if (kind == 1) {
        net_put_u16(w, 1);
        net_put_u16(w, tcp_port);
        net_put_u16(w, app_len);
        for (size_t i = 0; i < app_bytes; i++) net_put_u8(w, 'x');
    }
}

START_TEST(test_malformed_datagrams_rejected)
{
    events e = {0};
    uint16_t pl = free_udp_port();
    net_discovery_config lc = listener_cfg(pl, 9, &e);
    net_discovery *l = net_discovery_open(&lc);
    net_sock raw = net_udp_open(0, 0);
    net_addr to = { NET_IP_LOOPBACK, pl };
    const uint32_t M = 0x4454454Eu;

    net_wbuf w;
    net_wbuf_init(&w);
    struct { uint32_t magic; uint8_t proto, kind; uint64_t inst; const char *svc;
             uint16_t port, app_len; size_t app_bytes; int expect_ignored; } cases[] = {
        { 0xDEADBEEF, 1, 1, 5, "test-svc", 1, 0, 0, 0 },   /* bad magic */
        { M,          9, 1, 5, "test-svc", 1, 0, 0, 0 },   /* bad protocol */
        { M,          1, 1, 0, "test-svc", 1, 0, 0, 0 },   /* instance 0 */
        { M,          1, 9, 5, "test-svc", 1, 0, 0, 0 },   /* unknown kind */
        { M,          1, 1, 5, "test-svc", 0, 0, 0, 0 },   /* tcp port 0 */
        { M,          1, 1, 5, "test-svc", 1, 10, 3, 0 },  /* app truncated */
        { M,          1, 1, 5, "test-svc", 1, 2, 5, 0 },   /* trailing bytes */
        { M,          1, 1, 5, "test-svc", 1, 2000, 1300, 0 }, /* app too big */
        { M,          1, 1, 5, "other-svc", 1, 0, 0, 1 },  /* other service */
    };
    int ncases = (int)(sizeof cases / sizeof cases[0]);
    int want_ignored = 0;
    for (int i = 0; i < ncases; i++) {
        raw_announce(&w, cases[i].magic, cases[i].proto, cases[i].kind, cases[i].inst,
                     cases[i].svc, cases[i].port, cases[i].app_len, cases[i].app_bytes);
        net_udp_send_to(raw, &to, w.data, w.len);
        want_ignored += cases[i].expect_ignored;
    }
    /* Pure noise, including a datagram too short for a header. */
    net_udp_send_to(raw, &to, "x", 1);
    uint64_t seed = 1;
    for (int i = 0; i < 200; i++) {
        uint8_t junk[256];
        size_t len = (size_t)(i % 256) + 1;
        for (size_t k = 0; k < len; k++) {
            seed = seed * 6364136223846793005ull + 1442695040888963407ull;
            junk[k] = (uint8_t)(seed >> 56);
        }
        if (i % 2 == 0 && len >= 4) memcpy(junk, &M, 4);   /* get past the magic */
        net_udp_send_to(raw, &to, junk, len);
    }

    uint64_t deadline = net_time_ms() + 1000;
    while (net_discovery_get_stats(l).received < (uint64_t)ncases + 201 &&
           net_time_ms() < deadline) {
        int dummy = 0;
        pump_until(l, NULL, &dummy, 1, 20);
    }
    net_discovery_stats st = net_discovery_get_stats(l);
    ck_assert_uint_eq(st.received, (uint64_t)ncases + 201);
    ck_assert_uint_ge(st.ignored, (uint64_t)want_ignored);
    ck_assert_int_eq(e.found, 0);

    /* After all that, a valid announce still gets through. */
    raw_announce(&w, M, 1, 1, 77, "test-svc", 1234, 2, 2);
    net_udp_send_to(raw, &to, w.data, w.len);
    ck_assert(pump_until(l, NULL, &e.found, 1, 1000));
    ck_assert_uint_eq(e.last.instance, 77);

    net_wbuf_free(&w);
    net_close(raw);
    net_discovery_close(l);
}
END_TEST

START_TEST(test_random_ids_differ)
{
    uint64_t a = net_random_u64(), b = net_random_u64();
    ck_assert_uint_ne(a, 0);
    ck_assert_uint_ne(a, b);
}
END_TEST

static Suite *net_discovery_suite(void) {
    Suite *s = suite_create("net_discovery");
    TCase *tc = tcase_create("loopback");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_set_timeout(tc, 20);
    tcase_add_test(tc, test_open_rejects_bad_config);
    tcase_add_test(tc, test_announce_found);
    tcase_add_test(tc, test_update_and_bye);
    tcase_add_test(tc, test_silent_peer_expires);
    tcase_add_test(tc, test_query_triggers_announce);
    tcase_add_test(tc, test_own_announces_ignored);
    tcase_add_test(tc, test_malformed_datagrams_rejected);
    tcase_add_test(tc, test_random_ids_differ);
    suite_add_tcase(s, tc);
    return s;
}

int main(void) {
    SRunner *sr = srunner_create(net_discovery_suite());
    srunner_run_all(sr, CK_NORMAL);
    int failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
