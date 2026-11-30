/* Split-frame rendering must be invisible: bands from any number of
 * workers, in any proportions, stitch into exactly the frame a single
 * renderer produces (pixels and G-buffer), including skinned meshes,
 * which the multi backend skins once and the workers then share. Band
 * heights must follow the workers' speeds. */

#include <check.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "matrix.h"
#include "renderer.h"
#include "scene.h"
#include "viewport.h"

#define W 96
#define H 72

rt_renderer *rt_cpu_renderer_create_threads(int threads);

#include "test_scenes.h"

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

static void assert_frames_equal(const frame *a, const frame *b, const char *what) {
    int bad = 0, first = -1;
    for (int i = 0; i < W * H; i++)
        if (a->px[i] != b->px[i] || a->id[i] != b->id[i]) { bad++; if (first < 0) first = i; }
    ck_assert_msg(bad == 0, "%s: %d pixels differ (first at %d,%d)", what, bad,
                  first % W, first / W);
    ck_assert_msg(memcmp(a->depth, b->depth, sizeof a->depth) == 0, "%s: depth differs", what);
    ck_assert_msg(memcmp(a->normal, b->normal, sizeof a->normal) == 0, "%s: normals differ", what);
}

/* ---- tests ---- */

START_TEST(test_band_touches_only_its_rows)
{
    scene *s = spheres_scene();
    scene_camera *cam = camera();
    rt_renderer *cpu = rt_cpu_renderer_create_threads(3);
    ck_assert(rt_renderer_supports_bands(cpu));

    static frame full, band;
    render(cpu, s, cam, &full);

    for (int i = 0; i < W * H; i++) band.px[i] = 0xDEADBEEFu;
    rt_viewport vp = {W, H, (float)M_PI / 3.0f};
    ck_assert_int_eq(rt_renderer_render_band(cpu, s, cam, &vp, band.px, NULL, 10, 50, 0), 0);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint32_t want = (y >= 10 && y < 50) ? full.px[y * W + x] : 0xDEADBEEFu;
            ck_assert_msg(band.px[y * W + x] == want, "pixel %d,%d", x, y);
        }
    /* Out-of-range bands are clamped, empty ones draw nothing. */
    ck_assert_int_eq(rt_renderer_render_band(cpu, s, cam, &vp, band.px, NULL, -5, 0, 0), 0);
    ck_assert_int_eq(rt_renderer_render_band(cpu, s, cam, &vp, band.px, NULL, 60, 999, 0), 0);
    ck_assert_uint_eq(band.px[(H - 1) * W], full.px[(H - 1) * W]);

    rt_renderer_destroy(cpu);
    scene_camera_destroy(cam);
    scene_destroy(s);
}
END_TEST

START_TEST(test_multi_matches_single)
{
    scene *s = spheres_scene();
    scene_camera *cam = camera();
    rt_renderer *single = rt_cpu_renderer_create_threads(4);
    static frame want, got;
    render(single, s, cam, &want);

    const char *specs[] = { "cpu:2", "cpu:2,cpu:3", "cpu:1,cpu:1,cpu:1,cpu:1,cpu:1" };
    for (size_t k = 0; k < sizeof specs / sizeof *specs; k++) {
        rt_renderer *m = rt_multi_create(specs[k]);
        ck_assert_ptr_nonnull(m);
        /* Several frames: bands move as the rates are learned. */
        for (int frame_no = 0; frame_no < 6; frame_no++) {
            render(m, s, cam, &got);
            assert_frames_equal(&want, &got, specs[k]);
        }
        rt_multi_stats st;
        ck_assert_int_eq(rt_multi_get_stats(m, &st), 0);
        int rows = 0;
        for (int i = 0; i < st.workers; i++) {
            ck_assert_int_eq(st.w[i].y0, rows);         /* bands tile the frame */
            rows = st.w[i].y1;
        }
        ck_assert_int_eq(rows, H);
        rt_renderer_destroy(m);
    }
    ck_assert_int_eq(rt_multi_get_stats(single, &(rt_multi_stats){0}), -1);
    rt_renderer_destroy(single);
    scene_camera_destroy(cam);
    scene_destroy(s);
}
END_TEST

START_TEST(test_multi_skinned_mesh)
{
    scene *s = skinned_scene();
    scene_camera *cam = camera();
    rt_renderer *single = rt_cpu_renderer_create_threads(4);
    rt_renderer *m = rt_multi_create("cpu:2,cpu:2,cpu:2");
    ck_assert_ptr_nonnull(m);
    static frame want, got, prev;

    for (int f = 0; f < 8; f++) {
        s->nodes[2].transform.rotation = (vector){0, 0, 0.25f * (float)f};
        render(single, s, cam, &want);
        render(m, s, cam, &got);
        assert_frames_equal(&want, &got, "skinned");
        /* The pose really changes the picture (the test isn't vacuous). */
        if (f > 0) ck_assert(memcmp(prev.px, want.px, sizeof want.px) != 0);
        prev = want;
    }
    rt_renderer_destroy(m);
    rt_renderer_destroy(single);
    scene_camera_destroy(cam);
    scene_destroy(s);
}
END_TEST

START_TEST(test_tiny_frames)
{
    /* Fewer rows than workers, and a 1-row frame: still exact. */
    scene *s = spheres_scene();
    scene_camera *cam = camera();
    rt_renderer *single = rt_cpu_renderer_create_threads(1);
    rt_renderer *m = rt_multi_create("cpu:1,cpu:1,cpu:1,cpu:1");
    for (int h = 1; h <= 5; h++) {
        uint32_t a[W * 5], b[W * 5];
        rt_viewport vp = {W, h, 1.0f};
        rt_renderer_render(single, s, cam, &vp, a, NULL);
        rt_renderer_render(m, s, cam, &vp, b, NULL);
        rt_renderer_render(m, s, cam, &vp, b, NULL);   /* after a rebalance */
        ck_assert(memcmp(a, b, sizeof(uint32_t) * (size_t)(W * h)) == 0);
    }
    rt_renderer_destroy(m);
    rt_renderer_destroy(single);
    scene_camera_destroy(cam);
    scene_destroy(s);
}
END_TEST

START_TEST(test_multi_renders_bands)
{
    /* An rtworker hands its multi renderer one band of the host's frame;
     * the band is split again across this machine's workers. */
    scene *s = spheres_scene();
    scene_camera *cam = camera();
    rt_renderer *single = rt_cpu_renderer_create_threads(2);
    rt_renderer *m = rt_multi_create("cpu:1,cpu:2");
    static frame full, band;
    render(single, s, cam, &full);
    rt_viewport vp = {W, H, (float)M_PI / 3.0f};
    for (int f = 0; f < 4; f++) {
        for (int i = 0; i < W * H; i++) band.px[i] = 0xDEADBEEFu;
        ck_assert_int_eq(rt_renderer_render_band(m, s, cam, &vp, band.px, NULL, 13, 47, 0), 0);
        for (int i = 0; i < W * H; i++) {
            int y = i / W;
            ck_assert_uint_eq(band.px[i], (y >= 13 && y < 47) ? full.px[i] : 0xDEADBEEFu);
        }
        rt_multi_stats st;
        rt_multi_get_stats(m, &st);
        ck_assert_int_eq(st.w[0].y0, 13);
        ck_assert_int_eq(st.w[1].y1, 47);
    }
    rt_renderer_destroy(m);
    rt_renderer_destroy(single);
    scene_camera_destroy(cam);
    scene_destroy(s);
}
END_TEST

START_TEST(test_bad_specs)
{
    ck_assert_ptr_null(rt_multi_create("nonsense"));
    ck_assert_ptr_null(rt_multi_create_with(NULL, 1));
    rt_renderer *m = rt_multi_create("cpu:1,bogus");    /* bogus skipped */
    ck_assert_ptr_nonnull(m);
    rt_multi_stats st;
    rt_multi_get_stats(m, &st);
    rt_renderer_destroy(m);
    /* A multi renderer renders bands (an rtworker splits the host's band
     * across its devices) but can't be a worker of another. */
    rt_renderer *inner = rt_multi_create("cpu:1");
    ck_assert(rt_renderer_supports_bands(inner));
    ck_assert_ptr_null(rt_multi_create_with(&inner, 1));
    rt_renderer_destroy(inner);
}
END_TEST

/* ---- load balancing, with a deliberately slow worker ---- */

/* Wraps a renderer and makes it take (1 + slow) times as long, plus
 * fixed_ms per band (like a far-away remote worker) and row_ms per row.
 * With no inner renderer it only sleeps: a worker whose rows all cost
 * the same, for testing the balancing itself. */
typedef struct { rt_renderer *inner; double slow, fixed_ms, row_ms; } slow_data;

static double ms_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static int slow_band(rt_renderer *r, const scene *s, const scene_camera *c,
                     const rt_viewport *vp, uint32_t *px, rt_gbuffer *g,
                     int y0, int y1, unsigned flags) {
    slow_data *d = r->backend_data;
    double t0 = ms_now();
    if (d->inner) rt_renderer_render_band(d->inner, s, c, vp, px, g, y0, y1, flags);
    double extra = (ms_now() - t0) * d->slow + (y1 > y0 ? d->fixed_ms : 0) +
                   (y1 - y0) * d->row_ms;
    struct timespec ts = { (time_t)(extra / 1000), (long)(fmod(extra, 1000.0) * 1e6) };
    nanosleep(&ts, NULL);
    return 0;
}
static const char *slow_name(const rt_renderer *r) { (void)r; return "slow"; }

START_TEST(test_balances_towards_faster_worker)
{
    scene *s = spheres_scene();
    scene_camera *cam = camera();
    rt_renderer *fast = rt_cpu_renderer_create_threads(2);
    slow_data sd = { rt_cpu_renderer_create_threads(2), 2.0 };   /* 3x slower */
    rt_renderer slow = { .name_fn = slow_name, .render_band_fn = slow_band, .backend_data = &sd };
    rt_renderer *workers[2] = { fast, &slow };
    rt_renderer *m = rt_multi_create_with(workers, 2);
    ck_assert_ptr_nonnull(m);

    /* Bigger frames so timing noise is small next to the work. */
    enum { BW = 320, BH = 240 };
    uint32_t *px = malloc(sizeof(uint32_t) * BW * BH);
    rt_viewport vp = {BW, BH, (float)M_PI / 3.0f};
    rt_multi_stats st;
    for (int f = 0; f < 25; f++) rt_renderer_render(m, s, cam, &vp, px, NULL);
    ck_assert_int_eq(rt_multi_get_stats(m, &st), 0);

    /* Same speed per row, so the fast one should end up near 3/4 of the
     * rows. Rows differ in cost, and timing is noisy, hence the margin. */
    float fast_rows = (float)(st.w[0].y1 - st.w[0].y0) / BH;
    ck_assert_msg(fast_rows > 0.6f && fast_rows < 0.9f,
                  "fast worker got %.2f of the rows (want ~0.75)", fast_rows);
    /* And the two bands now take similar time. */
    float ratio = st.w[0].ms / st.w[1].ms;
    ck_assert_msg(ratio > 0.5f && ratio < 2.0f, "band times %.2f vs %.2f ms",
                  st.w[0].ms, st.w[1].ms);

    free(px);
    rt_renderer_destroy(m);
    rt_renderer_destroy(fast);
    rt_renderer_destroy(sd.inner);
    scene_camera_destroy(cam);
    scene_destroy(s);
}
END_TEST

/* Fraction of `ms` worth of frames in which worker 1 was left out. */
static float benched_fraction(rt_renderer *m, const scene *s, const scene_camera *cam,
                              uint32_t *px, const rt_viewport *vp, double ms) {
    int frames = 0, benched = 0;
    double end = ms_now() + ms;
    rt_multi_stats st;
    while (ms_now() < end) {
        rt_renderer_render(m, s, cam, vp, px, NULL);
        rt_multi_get_stats(m, &st);
        frames++;
        benched += st.w[1].benched;
        ck_assert_int_eq(st.w[0].y0, 0);           /* bands still tile it */
        ck_assert_int_eq(st.w[1].y1, vp->height);
    }
    return frames ? (float)benched / (float)frames : 0;
}

START_TEST(test_leaves_out_worker_that_slows_frames)
{
    setenv("RT_MULTI_PROBE", "100", 1);   /* trials every 100 ms, not 2 s */
    scene *s = spheres_scene();
    scene_camera *cam = camera();
    uint32_t *px = malloc(sizeof(uint32_t) * 320 * 240);
    rt_viewport vp = {320, 240, (float)M_PI / 3.0f};

    /* Sleeping workers whose rows all cost the same: 0.05 ms a row for
     * the main one, 12 ms a frame alone. */
    slow_data fd = { NULL, 0, 0, 0.05 };
    rt_renderer fast = { .name_fn = slow_name, .render_band_fn = slow_band, .backend_data = &fd };

    /* 25 ms per band whatever its size (a far-away machine): even its
     * minimum share doubles the frame, so it's left out and stays out. */
    slow_data far = { NULL, 0, 25.0, 0.05 };
    rt_renderer slow = { .name_fn = slow_name, .render_band_fn = slow_band, .backend_data = &far };
    rt_renderer *workers[2] = { &fast, &slow };
    rt_renderer *m = rt_multi_create_with(workers, 2);
    benched_fraction(m, s, cam, px, &vp, 800);          /* time to decide */
    float out = benched_fraction(m, s, cam, px, &vp, 800);
    ck_assert_msg(out > 0.8f, "far worker left out of only %.0f%% of frames", 100 * out);
    rt_renderer_destroy(m);

    /* A fifth as fast, no fixed cost: it gets a sixth of the rows, little
     * enough to be tried without, and frames are a sixth faster with it,
     * so those trials fail and it's in for all but the trial frames. */
    slow_data hd = { NULL, 0, 0, 0.25 };
    rt_renderer useful = { .name_fn = slow_name, .render_band_fn = slow_band, .backend_data = &hd };
    workers[1] = &useful;
    m = rt_multi_create_with(workers, 2);
    benched_fraction(m, s, cam, px, &vp, 300);          /* let it balance */
    rt_multi_stats st;
    rt_multi_get_stats(m, &st);
    ck_assert_msg(st.w[1].share > 0.1f && st.w[1].share < 0.25f,
                  "useful worker's share %.2f (want ~1/6: small enough to be tried)", st.w[1].share);
    out = benched_fraction(m, s, cam, px, &vp, 1500);
    ck_assert_msg(out < 0.4f, "useful worker left out of %.0f%% of frames", 100 * out);
    rt_renderer_destroy(m);

    free(px);
    scene_camera_destroy(cam);
    scene_destroy(s);
    unsetenv("RT_MULTI_PROBE");
}
END_TEST

static Suite *multi_suite(void) {
    Suite *s = suite_create("multi");
    TCase *tc = tcase_create("split-frame");
    tcase_set_timeout(tc, 60);
    tcase_add_test(tc, test_band_touches_only_its_rows);
    tcase_add_test(tc, test_leaves_out_worker_that_slows_frames);
    tcase_add_test(tc, test_multi_matches_single);
    tcase_add_test(tc, test_multi_skinned_mesh);
    tcase_add_test(tc, test_tiny_frames);
    tcase_add_test(tc, test_multi_renders_bands);
    tcase_add_test(tc, test_bad_specs);
    tcase_add_test(tc, test_balances_towards_faster_worker);
    suite_add_tcase(s, tc);
    return s;
}

int main(void) {
    SRunner *sr = srunner_create(multi_suite());
    srunner_run_all(sr, CK_NORMAL);
    int failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
