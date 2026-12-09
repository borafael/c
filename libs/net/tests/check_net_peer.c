#include <check.h>
#include <stdlib.h>
#include <string.h>

#include "net_buf.h"
#include "net_msg.h"
#include "net_peer.h"
#include "net_socket.h"

static void setup(void)    { ck_assert_int_eq(net_init(), 0); }
static void teardown(void) { net_shutdown(); }

static net_peer_config config(uint16_t version) {
    net_peer_config c;
    memset(&c, 0, sizeof c);
    c.service = "test-svc";
    c.version = version;
    c.heartbeat_ms = 50;
    c.timeout_ms = 1000;
    return c;
}

/* A connected client/server pair, server not yet past the handshake. */
typedef struct {
    net_sock  listener;
    net_peer *client;
    net_peer *server;
} pair;

static pair make_pair(const net_peer_config *ccfg, const net_peer_config *scfg) {
    pair p;
    p.listener = net_tcp_listen(0, 4);
    ck_assert(p.listener != NET_SOCK_INVALID);
    net_addr to = { NET_IP_LOOPBACK, net_local_port(p.listener) };
    p.client = net_peer_connect(&to, 2000, ccfg);
    ck_assert_ptr_nonnull(p.client);
    uint8_t ready;
    ck_assert_int_eq(net_wait_readable(&p.listener, 1, 2000, &ready), 1);
    net_addr remote;
    net_sock s = net_tcp_accept(p.listener, &remote);
    ck_assert(s != NET_SOCK_INVALID);
    p.server = net_peer_from_accepted(s, &remote, scfg);
    ck_assert_ptr_nonnull(p.server);
    return p;
}

static void free_pair(pair *p) {
    net_peer_free(p->client);
    net_peer_free(p->server);
    net_close(p->listener);
}

/* Drain one peer, collecting the last application message (copied). */
typedef struct {
    int      count;
    uint16_t type;
    uint8_t *data;
    uint32_t len;
} inbox;

static void drain(net_peer *p, inbox *box) {
    if (!p) return;
    net_msg m;
    while (net_peer_update(p, &m) == 1) {
        if (!box) continue;
        box->count++;
        box->type = m.type;
        free(box->data);
        box->data = malloc(m.len ? m.len : 1);
        memcpy(box->data, m.payload, m.len);
        box->len = m.len;
    }
}

/* Update both sides until cond(ctx) holds or timeout_ms passes. Either
 * side may be NULL (not updated, as if that process froze). */
typedef int (*cond_fn)(void *ctx);
static int pump(net_peer *a, inbox *abox, net_peer *b, inbox *bbox,
                cond_fn cond, void *ctx, int timeout_ms) {
    uint64_t deadline = net_time_ms() + (uint64_t)timeout_ms;
    for (;;) {
        drain(a, abox);
        drain(b, bbox);
        if (cond && cond(ctx)) return 1;
        if (net_time_ms() >= deadline) return cond ? 0 : 1;
        net_sock socks[2];
        int n = 0;
        if (a && net_peer_socket(a) != NET_SOCK_INVALID) socks[n++] = net_peer_socket(a);
        if (b && net_peer_socket(b) != NET_SOCK_INVALID) socks[n++] = net_peer_socket(b);
        uint8_t ready[2];
        if (n) net_wait_readable(socks, n, 5, ready);
    }
}

static int is_pending(void *p)  { return net_peer_get_state(p) == NET_PEER_PENDING; }
static int is_ready(void *p)    { return net_peer_get_state(p) == NET_PEER_READY; }
static int is_closed(void *p)   { return net_peer_get_state(p) == NET_PEER_CLOSED; }
static int got_one(void *box)   { return ((inbox *)box)->count >= 1; }

/* Run the handshake to READY on both sides. */
static void handshake(pair *p, const char *server_blob) {
    ck_assert(pump(p->client, NULL, p->server, NULL, is_pending, p->server, 2000));
    ck_assert_int_eq(net_peer_accept(p->server, server_blob, strlen(server_blob)), 0);
    ck_assert(pump(p->client, NULL, p->server, NULL, is_ready, p->client, 2000));
    ck_assert_int_eq(net_peer_get_state(p->server), NET_PEER_READY);
}

START_TEST(test_handshake_exchanges_blobs)
{
    net_peer_config cc = config(3), sc = config(3);
    cc.hello = "host-info";
    cc.hello_len = 9;
    pair p = make_pair(&cc, &sc);
    ck_assert_int_eq(net_peer_get_state(p.server), NET_PEER_HANDSHAKE);

    /* Can't accept, reject or send before the HELLO arrives. */
    ck_assert_int_eq(net_peer_accept(p.server, "x", 1), -1);
    ck_assert_int_eq(net_peer_send(p.client, 1, "x", 1), -1);

    ck_assert(pump(p.client, NULL, p.server, NULL, is_pending, p.server, 2000));
    size_t len;
    const uint8_t *blob = net_peer_remote_blob(p.server, &len);
    ck_assert_uint_eq(len, 9);
    ck_assert(memcmp(blob, "host-info", 9) == 0);
    ck_assert_uint_eq(net_peer_remote_version(p.server), 3);

    ck_assert_int_eq(net_peer_accept(p.server, "worker-info", 11), 0);
    ck_assert(pump(p.client, NULL, p.server, NULL, is_ready, p.client, 2000));
    blob = net_peer_remote_blob(p.client, &len);
    ck_assert_uint_eq(len, 11);
    ck_assert(memcmp(blob, "worker-info", 11) == 0);
    ck_assert_str_eq(net_peer_close_reason(p.client), "");
    free_pair(&p);
}
END_TEST

START_TEST(test_messages_both_ways)
{
    net_peer_config cc = config(1), sc = config(1);
    pair p = make_pair(&cc, &sc);
    handshake(&p, "ok");

    inbox cbox = {0}, sbox = {0};
    ck_assert_int_eq(net_peer_send(p.client, 42, "tile", 4), 0);
    ck_assert(pump(p.client, &cbox, p.server, &sbox, got_one, &sbox, 2000));
    ck_assert_uint_eq(sbox.type, 42);
    ck_assert_uint_eq(sbox.len, 4);
    ck_assert(memcmp(sbox.data, "tile", 4) == 0);

    /* Built in place, 1 MB, the other way. */
    size_t start;
    net_wbuf *w = net_peer_begin(p.server, 7, &start);
    ck_assert_ptr_nonnull(w);
    for (uint32_t i = 0; i < 262144; i++) net_put_u32(w, i);
    net_peer_end(p.server, start);
    ck_assert(pump(p.client, &cbox, p.server, &sbox, got_one, &cbox, 5000));
    ck_assert_uint_eq(cbox.type, 7);
    ck_assert_uint_eq(cbox.len, 1u << 20);
    net_rbuf r;
    net_rbuf_init(&r, cbox.data, cbox.len);
    r.pos = cbox.len - 4;
    ck_assert_uint_eq(net_get_u32(&r), 262143);

    /* Reserved types are refused. */
    ck_assert_int_eq(net_peer_send(p.client, NET_PEER_TYPE_RESERVED, "x", 1), -1);
    ck_assert_ptr_null(net_peer_begin(p.client, 0xFFFF, &start));

    free(cbox.data);
    free(sbox.data);
    free_pair(&p);
}
END_TEST

START_TEST(test_version_mismatch)
{
    net_peer_config cc = config(2), sc = config(1);
    pair p = make_pair(&cc, &sc);
    ck_assert(pump(p.client, NULL, p.server, NULL, is_closed, p.client, 2000));
    ck_assert_int_eq(net_peer_close_kind_of(p.client), NET_PEER_REJECTED);
    ck_assert_int_eq(net_peer_reject_code(p.client), NET_REJECT_VERSION);
    ck_assert_str_eq(net_peer_close_reason(p.client),
                     "rejected: version mismatch (ours 2, theirs 1)");
    ck_assert_uint_eq(net_peer_remote_version(p.client), 1);
    ck_assert(pump(NULL, NULL, p.server, NULL, is_closed, p.server, 2000));
    ck_assert_str_eq(net_peer_close_reason(p.server),
                     "rejected them: version mismatch (ours 1, theirs 2)");
    free_pair(&p);
}
END_TEST

START_TEST(test_wrong_service)
{
    net_peer_config cc = config(1), sc = config(1);
    cc.service = "something-else";
    pair p = make_pair(&cc, &sc);
    ck_assert(pump(p.client, NULL, p.server, NULL, is_closed, p.client, 2000));
    ck_assert_int_eq(net_peer_reject_code(p.client), NET_REJECT_SERVICE);
    ck_assert_str_eq(net_peer_close_reason(p.client), "rejected: wrong service");
    free_pair(&p);
}
END_TEST

START_TEST(test_application_reject)
{
    net_peer_config cc = config(1), sc = config(1);
    pair p = make_pair(&cc, &sc);
    ck_assert(pump(p.client, NULL, p.server, NULL, is_pending, p.server, 2000));
    ck_assert_int_eq(net_peer_reject(p.server, "busy: hosting"), 0);
    ck_assert(pump(p.client, NULL, p.server, NULL, is_closed, p.client, 2000));
    ck_assert_int_eq(net_peer_reject_code(p.client), NET_REJECT_APP);
    ck_assert_str_eq(net_peer_close_reason(p.client), "rejected: busy: hosting");
    ck_assert(pump(NULL, NULL, p.server, NULL, is_closed, p.server, 2000));
    ck_assert_int_eq(net_peer_close_kind_of(p.server), NET_PEER_CLOSED_LOCALLY);
    free_pair(&p);
}
END_TEST

static int has_rtt(void *p) { return net_peer_get_stats(p).rtt_samples >= 3; }

START_TEST(test_heartbeats_measure_rtt)
{
    net_peer_config cc = config(1), sc = config(1);
    pair p = make_pair(&cc, &sc);
    handshake(&p, "ok");
    ck_assert(pump(p.client, NULL, p.server, NULL, has_rtt, p.client, 2000));
    ck_assert(pump(p.client, NULL, p.server, NULL, has_rtt, p.server, 2000));
    net_peer_stats st = net_peer_get_stats(p.client);
    ck_assert_uint_gt(st.rtt_us, 0);
    ck_assert_uint_lt(st.rtt_us, 200000);       /* loopback: well under 200 ms */
    ck_assert_uint_le(st.rtt_min_us, st.rtt_us + st.jitter_us * 4 + 1);

    /* Heartbeats keep an idle link alive past the timeout. */
    ck_assert(pump(p.client, NULL, p.server, NULL, NULL, NULL, 1500));
    ck_assert_int_eq(net_peer_get_state(p.client), NET_PEER_READY);
    ck_assert_int_eq(net_peer_get_state(p.server), NET_PEER_READY);
    free_pair(&p);
}
END_TEST

START_TEST(test_frozen_peer_times_out)
{
    net_peer_config cc = config(1), sc = config(1);
    cc.timeout_ms = 300;
    pair p = make_pair(&cc, &sc);
    handshake(&p, "ok");
    /* The server stops updating (frozen or suspended): no pongs come back. */
    uint64_t t0 = net_time_ms();
    ck_assert(pump(p.client, NULL, NULL, NULL, is_closed, p.client, 2000));
    ck_assert_uint_ge(net_time_ms() - t0, 250);
    ck_assert_int_eq(net_peer_close_kind_of(p.client), NET_PEER_TIMEOUT);
    ck_assert_str_eq(net_peer_close_reason(p.client), "no response for 300 ms");
    free_pair(&p);
}
END_TEST

START_TEST(test_clean_close_sends_bye)
{
    net_peer_config cc = config(1), sc = config(1);
    pair p = make_pair(&cc, &sc);
    handshake(&p, "ok");
    net_peer_close(p.client);
    ck_assert(pump(p.client, NULL, p.server, NULL, is_closed, p.server, 2000));
    ck_assert_int_eq(net_peer_close_kind_of(p.server), NET_PEER_BYE);
    ck_assert(pump(p.client, NULL, NULL, NULL, is_closed, p.client, 2000));
    ck_assert_int_eq(net_peer_close_kind_of(p.client), NET_PEER_CLOSED_LOCALLY);
    free_pair(&p);
}
END_TEST

static int probed_out(void *p) { return net_peer_get_stats(p).probes_out >= 1; }
static int probed_in(void *p)  { return net_peer_get_stats(p).probes_in >= 1; }

START_TEST(test_bandwidth_probe)
{
    net_peer_config cc = config(1), sc = config(1);
    pair p = make_pair(&cc, &sc);
    handshake(&p, "ok");
    ck_assert_int_eq(net_peer_probe(p.client, 4u << 20), 0);
    ck_assert(pump(p.client, NULL, p.server, NULL, probed_out, p.client, 5000));
    net_peer_stats st = net_peer_get_stats(p.client);
    ck_assert(st.bandwidth_out_bps > 1e6);       /* loopback: far above 1 MB/s */
    ck_assert(st.bandwidth_in_bps == 0);
    ck_assert_uint_ge(st.bytes_sent, 4u << 20);
    /* The server timed it, so it knows its inbound bandwidth too. */
    ck_assert_uint_eq(net_peer_get_stats(p.server).probes_in, 1);
    ck_assert(net_peer_get_stats(p.server).bandwidth_in_bps > 1e6);

    /* The other direction, on request. */
    ck_assert_int_eq(net_peer_request_probe(p.client, 2u << 20), 0);
    ck_assert(pump(p.client, NULL, p.server, NULL, probed_in, p.client, 5000));
    ck_assert(net_peer_get_stats(p.client).bandwidth_in_bps > 1e6);
    /* The client's report travels back, so the server learns its
     * outbound bandwidth. */
    ck_assert(pump(p.client, NULL, p.server, NULL, probed_out, p.server, 5000));

    ck_assert_int_eq(net_peer_probe(p.client, 0), -1);
    ck_assert_int_eq(net_peer_request_probe(p.client, (64u << 20) + 1), -1);
    free_pair(&p);
}
END_TEST

/* ---- a misbehaving client speaking raw bytes ---- */

typedef struct {
    net_sock  listener;
    net_sock  raw;
    net_peer *server;
} raw_pair;

static raw_pair make_raw(void) {
    raw_pair r;
    r.listener = net_tcp_listen(0, 4);
    net_addr to = { NET_IP_LOOPBACK, net_local_port(r.listener) };
    r.raw = net_tcp_connect(&to, 2000);
    ck_assert(r.raw != NET_SOCK_INVALID);
    uint8_t ready;
    ck_assert_int_eq(net_wait_readable(&r.listener, 1, 2000, &ready), 1);
    net_addr remote;
    net_peer_config sc = config(1);
    r.server = net_peer_from_accepted(net_tcp_accept(r.listener, &remote), &remote, &sc);
    ck_assert_ptr_nonnull(r.server);
    return r;
}

static void free_raw(raw_pair *r) {
    net_peer_free(r->server);
    net_close(r->raw);
    net_close(r->listener);
}

START_TEST(test_dropped_connection_detected)
{
    /* A raw client completes the handshake, then vanishes without BYE. */
    raw_pair r = make_raw();
    net_wbuf w;
    net_wbuf_init(&w);
    size_t s = net_msg_begin(&w, NET_PEER_TYPE_RESERVED);   /* HELLO */
    net_put_u32(&w, 0x5054454Eu);
    net_put_u16(&w, 1);
    net_put_str(&w, "test-svc");
    net_put_u16(&w, 1);
    net_put_u32(&w, 0);
    net_msg_end(&w, s);
    ck_assert_int_eq(net_send_all(r.raw, w.data, w.len, 2000), 0);
    ck_assert(pump(NULL, NULL, r.server, NULL, is_pending, r.server, 2000));
    ck_assert_int_eq(net_peer_accept(r.server, NULL, 0), 0);
    ck_assert_int_eq(net_peer_get_state(r.server), NET_PEER_READY);

    net_close(r.raw);
    r.raw = NET_SOCK_INVALID;
    ck_assert(pump(NULL, NULL, r.server, NULL, is_closed, r.server, 2000));
    ck_assert_int_eq(net_peer_close_kind_of(r.server), NET_PEER_DISCONNECTED);
    net_wbuf_free(&w);
    free_raw(&r);
}
END_TEST

static void expect_protocol_error(const void *bytes, size_t len, const char *reason) {
    raw_pair r = make_raw();
    ck_assert_int_eq(net_send_all(r.raw, bytes, len, 2000), 0);
    ck_assert(pump(NULL, NULL, r.server, NULL, is_closed, r.server, 2000));
    ck_assert_int_eq(net_peer_close_kind_of(r.server), NET_PEER_PROTOCOL_ERROR);
    ck_assert_str_eq(net_peer_close_reason(r.server), reason);
    free_raw(&r);
}

START_TEST(test_protocol_errors)
{
    net_wbuf w;
    net_wbuf_init(&w);

    /* An application message before the handshake. */
    size_t s = net_msg_begin(&w, 5);
    net_put_u32(&w, 1);
    net_msg_end(&w, s);
    expect_protocol_error(w.data, w.len, "message before handshake");

    /* A HELLO with the wrong magic. */
    net_wbuf_reset(&w);
    s = net_msg_begin(&w, NET_PEER_TYPE_RESERVED);
    net_put_u32(&w, 0x12345678);
    net_msg_end(&w, s);
    expect_protocol_error(w.data, w.len, "malformed HELLO");

    /* A declared length far above the limit. */
    uint8_t huge[6] = { 0xFF, 0xFF, 0xFF, 0x7F, 0x01, 0x00 };
    expect_protocol_error(huge, sizeof huge, "message too large");

    /* A WELCOME sent to the accepting side. */
    net_wbuf_reset(&w);
    s = net_msg_begin(&w, NET_PEER_TYPE_RESERVED + 1);
    net_msg_end(&w, s);
    expect_protocol_error(w.data, w.len, "unexpected WELCOME");

    net_wbuf_free(&w);
}
END_TEST

START_TEST(test_random_bytes_never_crash)
{
    /* Throw noise at fresh servers; each must end up closed or waiting,
     * never crash or accept. */
    uint64_t seed = 12345;
    for (int round = 0; round < 50; round++) {
        raw_pair r = make_raw();
        uint8_t junk[512];
        size_t len = (size_t)(round * 37 % 500) + 6;
        for (size_t k = 0; k < len; k++) {
            seed = seed * 6364136223846793005ull + 1442695040888963407ull;
            junk[k] = (uint8_t)(seed >> 56);
        }
        /* Half the rounds use a plausible small length and a control type. */
        if (round % 2 == 0) {
            uint32_t plen = (uint32_t)(len - 6);
            memcpy(junk, &plen, 4);
            junk[4] = (uint8_t)(round % 9);
            junk[5] = 0xFF;
        }
        net_send_all(r.raw, junk, len, 2000);
        pump(NULL, NULL, r.server, NULL, NULL, NULL, 30);
        net_peer_state st = net_peer_get_state(r.server);
        ck_assert(st != NET_PEER_READY);
        free_raw(&r);
    }
}
END_TEST

static Suite *net_peer_suite(void) {
    Suite *s = suite_create("net_peer");
    TCase *tc = tcase_create("loopback");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_set_timeout(tc, 30);
    tcase_add_test(tc, test_handshake_exchanges_blobs);
    tcase_add_test(tc, test_messages_both_ways);
    tcase_add_test(tc, test_version_mismatch);
    tcase_add_test(tc, test_wrong_service);
    tcase_add_test(tc, test_application_reject);
    tcase_add_test(tc, test_heartbeats_measure_rtt);
    tcase_add_test(tc, test_frozen_peer_times_out);
    tcase_add_test(tc, test_clean_close_sends_bye);
    tcase_add_test(tc, test_dropped_connection_detected);
    tcase_add_test(tc, test_bandwidth_probe);
    tcase_add_test(tc, test_protocol_errors);
    tcase_add_test(tc, test_random_bytes_never_crash);
    suite_add_tcase(s, tc);
    return s;
}

int main(void) {
    SRunner *sr = srunner_create(net_peer_suite());
    srunner_run_all(sr, CK_NORMAL);
    int failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
