/* Remote rendering over loopback: a worker thread in this process runs
 * the same session code as rtworker, and every band it draws must match
 * a local render bit for bit (same machine, same code). Also: large
 * buffers go once, a worker that disappears has its rows taken back
 * without a visible glitch, and a mangled message never crashes the
 * worker. */

#include <check.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "matrix.h"
#include "mesh.h"
#include "net_peer.h"
#include "net_socket.h"
#include "remote/session.h"
#include "remote/wire.h"
#include "renderer.h"
#include "scene.h"
#include "viewport.h"

#define W 96
#define H 72

rt_renderer *rt_cpu_renderer_create_threads(int threads);

#include "test_scenes.h"

/* ---- an in-process worker ---- */

typedef struct {
    net_sock        listener;
    uint16_t        port;
    uint16_t        version;      /* RT_REMOTE_VERSION unless testing a mismatch */
    const char     *local_spec;   /* NULL: CPU with 2 threads */
    int             die_after;    /* drop the connection after this many bands (0 = never) */
    pthread_t       thread;
    pthread_mutex_t mu;
    int             quit;
    rt_remote_session_stats stats;
} worker;

static void *worker_main(void *arg) {
    worker *w = arg;
    rt_renderer *local = w->local_spec ? rt_multi_create(w->local_spec)
                                       : rt_cpu_renderer_create_threads(2);
    rt_remote_session *ses = rt_remote_session_create(local);
    net_peer_config cfg = {0};
    cfg.service = RT_REMOTE_SERVICE;
    cfg.version = w->version;
    cfg.max_payload = 256u << 20;
    net_peer *p = NULL;
    int dead = 0;
    for (;;) {
        pthread_mutex_lock(&w->mu);
        int quit = w->quit;
        pthread_mutex_unlock(&w->mu);
        if (quit) break;
        if (!p && !dead) {
            net_addr from;
            net_sock c = net_tcp_accept(w->listener, &from);
            if (c != NET_SOCK_INVALID) p = net_peer_from_accepted(c, &from, &cfg);
        }
        net_sock socks[2] = { w->listener, p ? net_peer_socket(p) : NET_SOCK_INVALID };
        if (p) {
            if (net_peer_get_state(p) == NET_PEER_PENDING) {
                uint8_t blob[128];
                size_t n = rt_remote_welcome(blob, sizeof blob, "loopback", "CPU x2");
                net_peer_accept(p, blob, n);
            }
            net_msg m;
            int rc;
            while ((rc = net_peer_update(p, &m)) == 1) {
                if (rt_remote_session_handle(ses, p, &m) != 0) { net_peer_close(p); break; }
                rt_remote_session_stats st = rt_remote_session_get_stats(ses);
                pthread_mutex_lock(&w->mu);
                w->stats = st;
                pthread_mutex_unlock(&w->mu);
                if (w->die_after && st.frames >= (uint64_t)w->die_after) {
                    /* Vanish without a goodbye, like a laptop closing its lid. */
                    net_peer_free(p);
                    p = NULL;
                    dead = 1;
                    break;
                }
            }
            if (p && rc < 0) { net_peer_free(p); p = NULL; }
        }
        uint8_t ready[2];
        net_wait_readable(socks, p ? 2 : 1, 5, ready);
    }
    if (p) net_peer_free(p);
    rt_remote_session_destroy(ses);
    rt_renderer_destroy(local);
    return NULL;
}

static void worker_start(worker *w) {
    if (!w->version) w->version = RT_REMOTE_VERSION;
    net_init();
    w->listener = net_tcp_listen(0, 4);
    ck_assert(w->listener != NET_SOCK_INVALID);
    w->port = net_local_port(w->listener);
    pthread_mutex_init(&w->mu, NULL);
    ck_assert_int_eq(pthread_create(&w->thread, NULL, worker_main, w), 0);
}

static void worker_stop(worker *w) {
    pthread_mutex_lock(&w->mu);
    w->quit = 1;
    pthread_mutex_unlock(&w->mu);
    pthread_join(w->thread, NULL);
    net_close(w->listener);
    pthread_mutex_destroy(&w->mu);
}

static rt_renderer *connect_to(const worker *w) {
    char addr[32];
    snprintf(addr, sizeof addr, "127.0.0.1:%u", (unsigned)w->port);
    return rt_remote_create(addr);
}

/* ---- frames ---- */

typedef struct {
    uint32_t px[W * H];
    uint32_t id[W * H];
    float    depth[W * H];
    float    normal[3 * W * H];
} frame;

static void render(rt_renderer *r, const scene *s, const scene_camera *cam, frame *f) {
    memset(f, 0, sizeof *f);
    rt_gbuffer g = {f->id, f->depth, f->normal};
    rt_viewport vp = {W, H, (float)M_PI / 3.0f};
    rt_renderer_render(r, s, cam, &vp, f->px, &g);
}

static int frames_differ(const frame *a, const frame *b) {
    int bad = 0;
    for (int i = 0; i < W * H; i++) bad += a->px[i] != b->px[i] || a->id[i] != b->id[i];
    if (memcmp(a->depth, b->depth, sizeof a->depth)) bad++;
    if (memcmp(a->normal, b->normal, sizeof a->normal)) bad++;
    return bad;
}

#define assert_same(a, b, what) \
    ck_assert_msg(frames_differ((a), (b)) == 0, "%s: %d pixels differ", (what), frames_differ((a), (b)))

/* A textured, BVH-accelerated grid: exercises mesh, BVH and texture blobs. */
static uint32_t tex_pixels[64 * 64];

static scene *textured_scene(void) {
    scene *s = spheres_scene();
    for (int i = 0; i < 64 * 64; i++)
        tex_pixels[i] = 0xFF000000u | (uint32_t)((i * 2654435761u) & 0x00FFFFFFu);
    int ti = scene_add_texture(s, (scene_texture){tex_pixels, 64, 64});
    scene_material m = scene_material_default();
    m.tex.kind = SCENE_TEX_IMAGE;
    m.tex.index = ti;
    m.tex.scale = 1;
    enum { N = 10 };
    scene_vertex *v = calloc((N + 1) * (N + 1), sizeof *v);
    uint32_t *idx = calloc(N * N * 6, sizeof *idx);
    for (int z = 0; z <= N; z++)
        for (int x = 0; x <= N; x++) {
            float fx = (float)x / N, fz = (float)z / N;
            v[z * (N + 1) + x] = (scene_vertex){
                .position = {-1.5f + 3 * fx, 1.2f + 0.4f * sinf(6 * fx) * cosf(5 * fz), -1.5f + 3 * fz},
                .normal = {0, 1, 0}, .u = fx, .v = fz};
        }
    for (int z = 0; z < N; z++)
        for (int x = 0; x < N; x++) {
            uint32_t a = (uint32_t)(z * (N + 1) + x), b = a + 1, c = a + N + 1, d = c + 1;
            uint32_t *t = idx + 6 * (z * N + x);
            t[0] = a; t[1] = c; t[2] = b; t[3] = b; t[4] = c; t[5] = d;
        }
    scene_mesh mesh;
    memset(&mesh, 0, sizeof mesh);
    mesh.vertices = v;
    mesh.vertex_count = (N + 1) * (N + 1);
    mesh.indices = idx;
    mesh.index_count = N * N * 6;
    mesh.material_index = scene_add_material(s, m);
    mesh.skin_index = -1;
    scene_mesh_compute_bounds(&mesh);
    scene_add_mesh(s, mesh);
    rt_scene_build_accel(s);
    scene_set_background(s, (scene_color){20, 30, 50}, ti);   /* sky uses it too */
    return s;
}

/* ---- tests ---- */

START_TEST(test_remote_matches_local)
{
    worker w = {0};
    worker_start(&w);
    scene *s = spheres_scene();
    scene_camera *cam = camera();
    rt_renderer *local = rt_cpu_renderer_create_threads(2);
    rt_renderer *remote = connect_to(&w);
    ck_assert_ptr_nonnull(remote);
    ck_assert(rt_renderer_supports_bands(remote));
    ck_assert_str_eq(rt_renderer_name(remote), "loopback (CPU x2)");

    static frame want, got;
    render(local, s, cam, &want);
    for (int f = 0; f < 3; f++) {
        render(remote, s, cam, &got);
        assert_same(&want, &got, "remote frame");
    }
    /* A band touches only its rows. */
    static frame band;
    for (int i = 0; i < W * H; i++) band.px[i] = 0xDEADBEEFu;
    rt_viewport vp = {W, H, (float)M_PI / 3.0f};
    ck_assert_int_eq(rt_renderer_render_band(remote, s, cam, &vp, band.px, NULL, 20, 30, 0), 0);
    for (int i = 0; i < W * H; i++) {
        int y = i / W;
        ck_assert_uint_eq(band.px[i], (y >= 20 && y < 30) ? want.px[i] : 0xDEADBEEFu);
    }
    rt_remote_stats st;
    ck_assert_int_eq(rt_remote_get_stats(remote, &st), 0);
    ck_assert(st.connected);
    ck_assert_uint_eq(st.frames, 4);
    ck_assert_uint_eq(st.blobs_last, 0);               /* spheres only: nothing large */
    ck_assert_int_eq(rt_remote_get_stats(local, &st), -1);

    rt_renderer_destroy(remote);
    rt_renderer_destroy(local);
    scene_camera_destroy(cam);
    scene_destroy(s);
    worker_stop(&w);
}
END_TEST

START_TEST(test_large_buffers_sent_once)
{
    worker w = {0};
    worker_start(&w);
    scene *s = textured_scene();
    scene_camera *cam = camera();
    rt_renderer *local = rt_cpu_renderer_create_threads(2);
    rt_renderer *remote = connect_to(&w);
    ck_assert_ptr_nonnull(remote);
    static frame want, got;
    rt_remote_stats st;

    render(local, s, cam, &want);
    render(remote, s, cam, &got);
    assert_same(&want, &got, "first frame");
    rt_remote_get_stats(remote, &st);
    ck_assert_uint_eq(st.blobs_last, 4);       /* texture, vertices, indices, BVH */
    uint64_t first = st.sent_last;

    render(remote, s, cam, &got);
    assert_same(&want, &got, "second frame");
    rt_remote_get_stats(remote, &st);
    ck_assert_uint_eq(st.blobs_last, 0);
    ck_assert_msg(st.sent_last * 4 < first, "second frame sent %llu bytes, first %llu",
                  (unsigned long long)st.sent_last, (unsigned long long)first);

    /* Borrowed pixels edited in place are not noticed until the app
     * says so (hashing every texture every frame would cost too much). */
    for (int i = 0; i < 64 * 64; i++) tex_pixels[i] ^= 0x00FFFFFFu;
    render(local, s, cam, &want);
    render(remote, s, cam, &got);
    ck_assert(frames_differ(&want, &got) > 0);
    rt_remote_buffers_changed();
    render(remote, s, cam, &got);
    assert_same(&want, &got, "after rt_remote_buffers_changed");
    rt_remote_get_stats(remote, &st);
    ck_assert_uint_eq(st.blobs_last, 1);

    /* Re-adding everything, as apps do each frame, sends no new blobs. */
    scene_destroy(s);
    s = textured_scene();
    for (int i = 0; i < 64 * 64; i++) tex_pixels[i] ^= 0x00FFFFFFu;  /* same as before */
    render(local, s, cam, &want);
    render(remote, s, cam, &got);
    assert_same(&want, &got, "rebuilt scene");
    rt_remote_get_stats(remote, &st);
    ck_assert_uint_eq(st.blobs_last, 0);

    rt_renderer_destroy(remote);
    rt_renderer_destroy(local);
    scene_camera_destroy(cam);
    scene_destroy(s);
    worker_stop(&w);
}
END_TEST

START_TEST(test_skinned_mesh_skinned_on_worker)
{
    worker w = {0};
    worker_start(&w);
    scene *s = skinned_scene();
    scene_camera *cam = camera();
    rt_renderer *local = rt_cpu_renderer_create_threads(2);
    rt_renderer *remote = connect_to(&w);
    ck_assert_ptr_nonnull(remote);
    static frame want, got;
    rt_remote_stats st;
    for (int f = 0; f < 6; f++) {
        s->nodes[2].transform.rotation = (vector){0, 0, 0.3f * (float)f};
        render(local, s, cam, &want);
        render(remote, s, cam, &got);
        assert_same(&want, &got, "skinned pose");
        rt_remote_get_stats(remote, &st);
        /* The pose changes every frame, the skin never: only node
         * transforms travel after the first frame. */
        if (f == 0) ck_assert_uint_gt(st.blobs_last, 0);
        else ck_assert_uint_eq(st.blobs_last, 0);
    }
    rt_renderer_destroy(remote);
    rt_renderer_destroy(local);
    scene_camera_destroy(cam);
    scene_destroy(s);
    worker_stop(&w);
}
END_TEST

START_TEST(test_multi_with_remote)
{
    worker w = {0};
    w.local_spec = "cpu:1,cpu:1";      /* the worker splits its band too */
    worker_start(&w);
    scene *s = textured_scene();
    scene_camera *cam = camera();
    rt_renderer *single = rt_cpu_renderer_create_threads(2);
    char spec[64];
    snprintf(spec, sizeof spec, "cpu:2,remote:127.0.0.1:%u", (unsigned)w.port);
    rt_renderer *m = rt_multi_create(spec);
    ck_assert_ptr_nonnull(m);
    rt_multi_stats ms;
    rt_multi_get_stats(m, &ms);
    static frame want, got;
    render(single, s, cam, &want);
    for (int f = 0; f < 8; f++) {
        render(m, s, cam, &got);
        assert_same(&want, &got, "cpu + remote");
    }
    ck_assert_int_eq(rt_multi_get_stats(m, &ms), 0);
    ck_assert_int_eq(ms.workers, 2);
    ck_assert_int_gt(ms.w[1].y1 - ms.w[1].y0, 0);
    ck_assert(!ms.w[1].dead);
    rt_renderer_destroy(m);
    rt_renderer_destroy(single);
    scene_camera_destroy(cam);
    scene_destroy(s);
    worker_stop(&w);
}
END_TEST

START_TEST(test_worker_vanishes)
{
    worker w = {0};
    w.die_after = 3;
    worker_start(&w);
    scene *s = spheres_scene();
    scene_camera *cam = camera();
    rt_renderer *single = rt_cpu_renderer_create_threads(2);
    rt_renderer *cpu = rt_cpu_renderer_create_threads(2);
    rt_renderer *remote = connect_to(&w);
    ck_assert_ptr_nonnull(remote);
    rt_renderer *workers[2] = { cpu, remote };
    rt_renderer *m = rt_multi_create_with(workers, 2);
    static frame want, got;
    render(single, s, cam, &want);
    /* Every frame is complete, including the one where the worker goes. */
    for (int f = 0; f < 8; f++) {
        render(m, s, cam, &got);
        assert_same(&want, &got, "frame around the disconnect");
    }
    rt_multi_stats ms;
    rt_multi_get_stats(m, &ms);
    ck_assert(ms.w[1].dead);
    ck_assert_int_eq(ms.w[0].y0, 0);
    ck_assert_int_eq(ms.w[0].y1, H);
    rt_remote_stats rs;
    rt_remote_get_stats(remote, &rs);
    ck_assert(!rs.connected);
    ck_assert(rs.reason[0] != 0);
    rt_renderer_destroy(m);
    rt_renderer_destroy(remote);
    rt_renderer_destroy(cpu);
    rt_renderer_destroy(single);
    scene_camera_destroy(cam);
    scene_destroy(s);
    worker_stop(&w);
}
END_TEST

START_TEST(test_refused_connections)
{
    worker w = {0};
    w.version = RT_REMOTE_VERSION + 1;
    worker_start(&w);
    ck_assert_ptr_null(connect_to(&w));        /* version mismatch */
    worker_stop(&w);
    /* Nobody listening there any more. */
    ck_assert_ptr_null(connect_to(&w));
    ck_assert_ptr_null(rt_remote_create(""));
    ck_assert_ptr_null(rt_multi_create("remote:"));
}
END_TEST

/* The worker must survive anything the network hands it. */
/* Shadow flags travel with the scene: a shadow-casting light and a
 * material that doesn't block come out of the decoder as they went in.
 * So do a material's ripples. */
START_TEST(test_wire_carries_shadow_flags)
{
    scene *s = scene_create();
    scene_add_light(s, (scene_light){.direction = {0, 1, 0}, .intensity = 0.7f, .casts_shadows = 1});
    scene_add_light(s, (scene_light){.direction = {1, 0, 0}, .intensity = 0.2f});
    scene_material m = scene_material_default();
    int plain = scene_add_material(s, m);
    m.no_shadow = 1;
    m.bump.kind = SCENE_BUMP_RIPPLES;
    m.bump.strength = 0.12f;
    m.bump.scale = 3.5f;
    m.bump.time = 7.25f;
    int ghost = scene_add_material(s, m);
    scene_add_sphere(s, (scene_sphere){.center = {0, 1, 0}, .radius = 1, .material = ghost});
    scene_add_plane(s, (scene_plane){.normal = {0, 1, 0}, .point = {0, 0, 0}, .material = plain});
    scene_camera *cam = camera();
    rt_blob_set *have = rt_blob_set_create();
    net_wbuf blobs, fr;
    net_wbuf_init(&blobs);
    net_wbuf_init(&fr);
    rt_wire_encoder enc = { have, &blobs, &fr, 1, 0, 0 };
    rt_viewport vp = {W, H, 1.0f};
    rt_wire_encode_frame(&enc, s, cam, &vp, 0, H, 0, -1, 0);

    rt_wire_decoder *d = rt_wire_decoder_create();
    size_t at = 0;
    while (at < blobs.len) {
        uint32_t len = (uint32_t)blobs.data[at] | (uint32_t)blobs.data[at + 1] << 8 |
                       (uint32_t)blobs.data[at + 2] << 16 | (uint32_t)blobs.data[at + 3] << 24;
        ck_assert_int_eq(rt_wire_decode_blob(d, blobs.data + at + 6, len), 0);
        at += 6 + len;
    }
    rt_wire_frame out;
    char err[128];
    ck_assert_int_eq(rt_wire_decode_frame(d, fr.data, fr.len, &out, err, sizeof err), 0);
    ck_assert_int_eq(out.scene->light_count, 2);
    ck_assert_int_eq(out.scene->lights[0].casts_shadows, 1);
    ck_assert_int_eq(out.scene->lights[1].casts_shadows, 0);
    ck_assert_int_eq(out.scene->materials[plain].no_shadow, 0);
    ck_assert_int_eq(out.scene->materials[ghost].no_shadow, 1);
    ck_assert_int_eq(out.scene->materials[plain].bump.kind, SCENE_BUMP_NONE);
    ck_assert_float_eq(out.scene->materials[plain].bump.strength, 0.0f);
    ck_assert_int_eq(out.scene->materials[ghost].bump.kind, SCENE_BUMP_RIPPLES);
    ck_assert_float_eq(out.scene->materials[ghost].bump.strength, 0.12f);
    ck_assert_float_eq(out.scene->materials[ghost].bump.scale, 3.5f);
    ck_assert_float_eq(out.scene->materials[ghost].bump.time, 7.25f);

    rt_wire_decoder_destroy(d);
    net_wbuf_free(&blobs);
    net_wbuf_free(&fr);
    rt_blob_set_destroy(have);
    scene_camera_destroy(cam);
    scene_destroy(s);
}
END_TEST

START_TEST(test_decoder_survives_garbage)
{
    scene *s = textured_scene();
    scene_camera *cam = camera();
    rt_blob_set *have = rt_blob_set_create();
    net_wbuf blobs, fr;
    net_wbuf_init(&blobs);
    net_wbuf_init(&fr);
    rt_wire_encoder enc = { have, &blobs, &fr, 1, 0, 0 };
    rt_viewport vp = {W, H, 1.0f};
    rt_wire_encode_frame(&enc, s, cam, &vp, 0, H, RT_GBUF_ID, -1, 0);

    rt_wire_decoder *d = rt_wire_decoder_create();
    rt_wire_frame out;
    char err[128];
    /* Without its blobs, the frame is refused cleanly. */
    ck_assert_int_eq(rt_wire_decode_frame(d, fr.data, fr.len, &out, err, sizeof err), -1);
    ck_assert_str_eq(err, "frame names a blob the worker doesn't have");

    /* Feed the blobs, then the frame decodes. */
    size_t at = 0;
    while (at < blobs.len) {
        uint32_t len = (uint32_t)blobs.data[at] | (uint32_t)blobs.data[at + 1] << 8 |
                       (uint32_t)blobs.data[at + 2] << 16 | (uint32_t)blobs.data[at + 3] << 24;
        ck_assert_int_eq(rt_wire_decode_blob(d, blobs.data + at + 6, len), 0);
        /* Every truncation of a blob is refused. */
        for (uint32_t cut = 0; cut < len; cut += 1 + len / 50)
            ck_assert_int_eq(rt_wire_decode_blob(d, blobs.data + at + 6, cut), -1);
        at += 6 + len;
    }
    ck_assert_int_eq(rt_wire_decode_frame(d, fr.data, fr.len, &out, err, sizeof err), 0);
    ck_assert_int_eq(out.scene->mesh_count, 1);
    ck_assert_ptr_nonnull(out.scene->meshes[0].accel);

    /* Every truncation fails without crashing; then flipped bytes. */
    for (size_t cut = 0; cut < fr.len; cut++)
        ck_assert_int_eq(rt_wire_decode_frame(d, fr.data, cut, &out, err, sizeof err), -1);
    uint8_t *copy = malloc(fr.len);
    srand(7);
    for (int k = 0; k < 3000; k++) {
        memcpy(copy, fr.data, fr.len);
        for (int f = 0; f < 1 + k % 4; f++)
            copy[(size_t)rand() % fr.len] ^= (uint8_t)(1 + rand() % 255);
        rt_wire_decode_frame(d, copy, fr.len, &out, err, sizeof err);
    }
    /* And the decoder still works afterwards. */
    ck_assert_int_eq(rt_wire_decode_frame(d, fr.data, fr.len, &out, err, sizeof err), 0);
    free(copy);

    rt_wire_decoder_destroy(d);
    net_wbuf_free(&blobs);
    net_wbuf_free(&fr);
    rt_blob_set_destroy(have);
    scene_camera_destroy(cam);
    scene_destroy(s);
}
END_TEST

static Suite *remote_suite(void) {
    Suite *s = suite_create("remote");
    TCase *tc = tcase_create("loopback");
    tcase_set_timeout(tc, 60);
    tcase_add_test(tc, test_remote_matches_local);
    tcase_add_test(tc, test_large_buffers_sent_once);
    tcase_add_test(tc, test_skinned_mesh_skinned_on_worker);
    tcase_add_test(tc, test_multi_with_remote);
    tcase_add_test(tc, test_worker_vanishes);
    tcase_add_test(tc, test_refused_connections);
    tcase_add_test(tc, test_decoder_survives_garbage);
    tcase_add_test(tc, test_wire_carries_shadow_flags);
    suite_add_tcase(s, tc);
    return s;
}

int main(void) {
    SRunner *sr = srunner_create(remote_suite());
    srunner_run_all(sr, CK_NORMAL);
    int failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
