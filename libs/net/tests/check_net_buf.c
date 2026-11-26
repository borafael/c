#include <check.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "net_buf.h"
#include "net_msg.h"

/* ---- net_buf ---- */

START_TEST(test_roundtrip_all_types)
{
    net_wbuf w;
    net_wbuf_init(&w);
    net_put_u8(&w, 0xAB);
    net_put_u16(&w, 0xBEEF);
    net_put_u32(&w, 0xDEADBEEFu);
    net_put_u64(&w, 0x0123456789ABCDEFull);
    net_put_i32(&w, -123456);
    net_put_f32(&w, 3.5f);
    net_put_f64(&w, -2.25);
    net_put_str(&w, "hello");
    net_put_str(&w, "");
    ck_assert(net_wbuf_ok(&w));

    net_rbuf r;
    net_rbuf_init(&r, w.data, w.len);
    ck_assert_uint_eq(net_get_u8(&r), 0xAB);
    ck_assert_uint_eq(net_get_u16(&r), 0xBEEF);
    ck_assert_uint_eq(net_get_u32(&r), 0xDEADBEEFu);
    ck_assert(net_get_u64(&r) == 0x0123456789ABCDEFull);
    ck_assert_int_eq(net_get_i32(&r), -123456);
    ck_assert(net_get_f32(&r) == 3.5f);
    ck_assert(net_get_f64(&r) == -2.25);
    char s[16];
    net_get_str(&r, s, sizeof s);
    ck_assert_str_eq(s, "hello");
    net_get_str(&r, s, sizeof s);
    ck_assert_str_eq(s, "");
    ck_assert(net_rbuf_ok(&r));
    ck_assert_uint_eq(net_rbuf_remaining(&r), 0);
    net_wbuf_free(&w);
}
END_TEST

START_TEST(test_wire_is_little_endian)
{
    net_wbuf w;
    net_wbuf_init(&w);
    net_put_u32(&w, 0x11223344u);
    ck_assert_uint_eq(w.len, 4);
    ck_assert_uint_eq(w.data[0], 0x44);
    ck_assert_uint_eq(w.data[1], 0x33);
    ck_assert_uint_eq(w.data[2], 0x22);
    ck_assert_uint_eq(w.data[3], 0x11);
    net_wbuf_free(&w);
}
END_TEST

START_TEST(test_float_bits_preserved)
{
    net_wbuf w;
    net_wbuf_init(&w);
    net_put_f32(&w, INFINITY);
    net_put_f32(&w, -0.0f);
    net_put_f32(&w, NAN);
    net_rbuf r;
    net_rbuf_init(&r, w.data, w.len);
    ck_assert(isinf(net_get_f32(&r)));
    float nz = net_get_f32(&r);
    ck_assert(nz == 0.0f && signbit(nz));
    ck_assert(isnan(net_get_f32(&r)));
    net_wbuf_free(&w);
}
END_TEST

START_TEST(test_read_past_end_fails_and_sticks)
{
    uint8_t bytes[3] = { 1, 2, 3 };
    net_rbuf r;
    net_rbuf_init(&r, bytes, sizeof bytes);
    ck_assert_uint_eq(net_get_u16(&r), 0x0201);
    ck_assert_uint_eq(net_get_u32(&r), 0);      /* only 1 byte left */
    ck_assert(!net_rbuf_ok(&r));
    /* Sticky: even a read that would fit now returns 0. */
    ck_assert_uint_eq(net_get_u8(&r), 0);
    ck_assert_uint_eq(net_rbuf_remaining(&r), 0);
}
END_TEST

START_TEST(test_get_bytes_zero_fills_on_failure)
{
    uint8_t bytes[2] = { 9, 9 };
    uint8_t out[4] = { 7, 7, 7, 7 };
    net_rbuf r;
    net_rbuf_init(&r, bytes, sizeof bytes);
    net_get_bytes(&r, out, sizeof out);
    ck_assert(!net_rbuf_ok(&r));
    for (int i = 0; i < 4; i++) ck_assert_uint_eq(out[i], 0);
}
END_TEST

START_TEST(test_view)
{
    uint8_t bytes[5] = { 1, 2, 3, 4, 5 };
    net_rbuf r;
    net_rbuf_init(&r, bytes, sizeof bytes);
    const uint8_t *v = net_get_view(&r, 3);
    ck_assert_ptr_eq(v, bytes);
    ck_assert_ptr_null(net_get_view(&r, 3));
    ck_assert(!net_rbuf_ok(&r));
}
END_TEST

START_TEST(test_str_too_long_for_dst)
{
    net_wbuf w;
    net_wbuf_init(&w);
    net_put_str(&w, "longer than eight");
    net_rbuf r;
    net_rbuf_init(&r, w.data, w.len);
    char s[8] = "junk";
    net_get_str(&r, s, sizeof s);
    ck_assert(!net_rbuf_ok(&r));
    ck_assert_str_eq(s, "");
    net_wbuf_free(&w);
}
END_TEST

START_TEST(test_str_length_beyond_buffer)
{
    /* Declares 200 bytes but only 2 follow. */
    uint8_t bytes[4] = { 200, 0, 'h', 'i' };
    net_rbuf r;
    net_rbuf_init(&r, bytes, sizeof bytes);
    char s[256];
    net_get_str(&r, s, sizeof s);
    ck_assert(!net_rbuf_ok(&r));
    ck_assert_str_eq(s, "");
}
END_TEST

START_TEST(test_str_with_embedded_nul_rejected)
{
    uint8_t bytes[5] = { 3, 0, 'a', 0, 'b' };
    net_rbuf r;
    net_rbuf_init(&r, bytes, sizeof bytes);
    char s[16];
    net_get_str(&r, s, sizeof s);
    ck_assert(!net_rbuf_ok(&r));
}
END_TEST

START_TEST(test_put_str_over_64k_fails)
{
    size_t n = 70000;
    char *big = malloc(n + 1);
    memset(big, 'x', n);
    big[n] = '\0';
    net_wbuf w;
    net_wbuf_init(&w);
    net_put_str(&w, big);
    ck_assert(!net_wbuf_ok(&w));
    free(big);
    net_wbuf_free(&w);
}
END_TEST

START_TEST(test_patch_out_of_range_fails)
{
    net_wbuf w;
    net_wbuf_init(&w);
    net_put_u16(&w, 1);
    net_patch_u32(&w, 0, 5);
    ck_assert(!net_wbuf_ok(&w));
    net_wbuf_free(&w);
}
END_TEST

START_TEST(test_reset_keeps_allocation)
{
    net_wbuf w;
    net_wbuf_init(&w);
    for (int i = 0; i < 1000; i++) net_put_u32(&w, (uint32_t)i);
    size_t cap = w.cap;
    net_wbuf_reset(&w);
    ck_assert_uint_eq(w.len, 0);
    ck_assert_uint_eq(w.cap, cap);
    net_wbuf_free(&w);
}
END_TEST

/* ---- net_msg ---- */

static void build_two_messages(net_wbuf *w) {
    size_t a = net_msg_begin(w, 7);
    net_put_str(w, "first");
    net_msg_end(w, a);
    size_t b = net_msg_begin(w, 9);
    net_put_u32(w, 42);
    net_msg_end(w, b);
}

START_TEST(test_msg_roundtrip)
{
    net_wbuf w;
    net_wbuf_init(&w);
    build_two_messages(&w);
    ck_assert(net_wbuf_ok(&w));

    net_msg_stream s;
    net_msg_stream_init(&s, 1024);
    ck_assert_int_eq(net_msg_stream_feed(&s, w.data, w.len), 0);

    net_msg m;
    ck_assert_int_eq(net_msg_stream_next(&s, &m), 1);
    ck_assert_uint_eq(m.type, 7);
    net_rbuf r;
    net_rbuf_init(&r, m.payload, m.len);
    char str[16];
    net_get_str(&r, str, sizeof str);
    ck_assert_str_eq(str, "first");
    ck_assert_uint_eq(net_rbuf_remaining(&r), 0);

    ck_assert_int_eq(net_msg_stream_next(&s, &m), 1);
    ck_assert_uint_eq(m.type, 9);
    ck_assert_uint_eq(m.len, 4);
    net_rbuf_init(&r, m.payload, m.len);
    ck_assert_uint_eq(net_get_u32(&r), 42);

    ck_assert_int_eq(net_msg_stream_next(&s, &m), 0);
    net_msg_stream_free(&s);
    net_wbuf_free(&w);
}
END_TEST

START_TEST(test_msg_byte_at_a_time)
{
    net_wbuf w;
    net_wbuf_init(&w);
    build_two_messages(&w);

    net_msg_stream s;
    net_msg_stream_init(&s, 1024);
    int got = 0;
    uint16_t types[2] = { 0, 0 };
    for (size_t i = 0; i < w.len; i++) {
        ck_assert_int_eq(net_msg_stream_feed(&s, w.data + i, 1), 0);
        net_msg m;
        int r;
        while ((r = net_msg_stream_next(&s, &m)) == 1) {
            ck_assert_int_lt(got, 2);
            types[got++] = m.type;
        }
        ck_assert_int_eq(r, 0);
    }
    ck_assert_int_eq(got, 2);
    ck_assert_uint_eq(types[0], 7);
    ck_assert_uint_eq(types[1], 9);
    net_msg_stream_free(&s);
    net_wbuf_free(&w);
}
END_TEST

START_TEST(test_msg_empty_payload)
{
    net_wbuf w;
    net_wbuf_init(&w);
    size_t a = net_msg_begin(&w, 3);
    net_msg_end(&w, a);
    ck_assert_uint_eq(w.len, NET_MSG_HEADER_SIZE);

    net_msg_stream s;
    net_msg_stream_init(&s, 16);
    net_msg_stream_feed(&s, w.data, w.len);
    net_msg m;
    ck_assert_int_eq(net_msg_stream_next(&s, &m), 1);
    ck_assert_uint_eq(m.type, 3);
    ck_assert_uint_eq(m.len, 0);
    net_msg_stream_free(&s);
    net_wbuf_free(&w);
}
END_TEST

START_TEST(test_msg_oversize_rejected_from_header)
{
    /* Header alone declares 1 MB against a 1 KB limit: rejected before
     * any payload arrives, and the stream stays failed. */
    uint8_t hdr[6] = { 0x00, 0x00, 0x10, 0x00, 1, 0 };
    net_msg_stream s;
    net_msg_stream_init(&s, 1024);
    net_msg_stream_feed(&s, hdr, sizeof hdr);
    net_msg m;
    ck_assert_int_eq(net_msg_stream_next(&s, &m), -1);
    ck_assert_int_eq(net_msg_stream_next(&s, &m), -1);
    ck_assert_int_eq(net_msg_stream_feed(&s, hdr, sizeof hdr), -1);
    net_msg_stream_free(&s);
}
END_TEST

START_TEST(test_msg_at_exact_limit_accepted)
{
    net_wbuf w;
    net_wbuf_init(&w);
    size_t a = net_msg_begin(&w, 1);
    uint8_t payload[64] = { 0 };
    net_put_bytes(&w, payload, sizeof payload);
    net_msg_end(&w, a);

    net_msg_stream s;
    net_msg_stream_init(&s, 64);
    net_msg_stream_feed(&s, w.data, w.len);
    net_msg m;
    ck_assert_int_eq(net_msg_stream_next(&s, &m), 1);
    ck_assert_uint_eq(m.len, 64);
    net_msg_stream_free(&s);
    net_wbuf_free(&w);
}
END_TEST

START_TEST(test_msg_random_chunking)
{
    /* Many messages fed in pseudo-random chunk sizes come out intact. */
    net_wbuf w;
    net_wbuf_init(&w);
    for (uint32_t i = 0; i < 200; i++) {
        size_t a = net_msg_begin(&w, (uint16_t)(i % 5));
        for (uint32_t k = 0; k < i % 17; k++) net_put_u32(&w, i * 1000u + k);
        net_msg_end(&w, a);
    }

    net_msg_stream s;
    net_msg_stream_init(&s, 4096);
    uint32_t seed = 12345, next_msg = 0;
    size_t off = 0;
    while (off < w.len) {
        seed = seed * 1103515245u + 12345u;
        size_t chunk = 1 + (seed >> 16) % 37;
        if (chunk > w.len - off) chunk = w.len - off;
        ck_assert_int_eq(net_msg_stream_feed(&s, w.data + off, chunk), 0);
        off += chunk;
        net_msg m;
        while (net_msg_stream_next(&s, &m) == 1) {
            ck_assert_uint_eq(m.type, next_msg % 5);
            ck_assert_uint_eq(m.len, 4 * (next_msg % 17));
            net_rbuf r;
            net_rbuf_init(&r, m.payload, m.len);
            for (uint32_t k = 0; k < next_msg % 17; k++)
                ck_assert_uint_eq(net_get_u32(&r), next_msg * 1000u + k);
            next_msg++;
        }
    }
    ck_assert_uint_eq(next_msg, 200);
    net_msg_stream_free(&s);
    net_wbuf_free(&w);
}
END_TEST

static Suite *net_buf_suite(void) {
    Suite *s = suite_create("net_buf");
    TCase *buf = tcase_create("buf");
    tcase_add_test(buf, test_roundtrip_all_types);
    tcase_add_test(buf, test_wire_is_little_endian);
    tcase_add_test(buf, test_float_bits_preserved);
    tcase_add_test(buf, test_read_past_end_fails_and_sticks);
    tcase_add_test(buf, test_get_bytes_zero_fills_on_failure);
    tcase_add_test(buf, test_view);
    tcase_add_test(buf, test_str_too_long_for_dst);
    tcase_add_test(buf, test_str_length_beyond_buffer);
    tcase_add_test(buf, test_str_with_embedded_nul_rejected);
    tcase_add_test(buf, test_put_str_over_64k_fails);
    tcase_add_test(buf, test_patch_out_of_range_fails);
    tcase_add_test(buf, test_reset_keeps_allocation);
    suite_add_tcase(s, buf);

    TCase *msg = tcase_create("msg");
    tcase_add_test(msg, test_msg_roundtrip);
    tcase_add_test(msg, test_msg_byte_at_a_time);
    tcase_add_test(msg, test_msg_empty_payload);
    tcase_add_test(msg, test_msg_oversize_rejected_from_header);
    tcase_add_test(msg, test_msg_at_exact_limit_accepted);
    tcase_add_test(msg, test_msg_random_chunking);
    suite_add_tcase(s, msg);
    return s;
}

int main(void) {
    SRunner *sr = srunner_create(net_buf_suite());
    srunner_run_all(sr, CK_NORMAL);
    int failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
