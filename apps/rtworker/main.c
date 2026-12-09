/*
 * rtworker: lends this machine's GPU and CPU to raytracing apps on other
 * machines of the LAN.
 *
 *   rtworker                      offer the GPU and all CPU threads but one
 *   rtworker --threads 2          the GPU and two CPU threads
 *   rtworker --threads 0          the GPU only
 *   rtworker --no-gpu             CPU only
 *   rtworker --config worker.ini  read the settings below from a file
 *
 * It announces itself on UDP (service "rtrender", port 7420), accepts
 * one host at a time on TCP (same port), and renders the bands that host
 * sends it. A second host is turned away with the reason ("busy: in use
 * by 192.168.1.10:51234"), which the host prints.
 *
 * The machine decides what it offers, never the host: the HELLO answer
 * advertises only the offered devices, and the renderer is built with
 * just those. Rendering runs at low OS priority so the machine stays
 * usable while it works.
 *
 * The GPU renders through the OpenGL compute backend on a context with
 * nothing on screen (libs/raytrace/tools/headless_gl.h): a hidden window
 * from a desktop session, or EGL without a display. On a laptop with two
 * GPUs it asks for the discrete one. With both a GPU and CPU threads, the
 * host's band is split between them here, and the split leaves the CPU
 * out when frames are faster without it (multi/renderer.c).
 *
 * worker.ini (every key optional; command-line flags win):
 *
 *   [worker]
 *   name     = attic-laptop      ; default: the host name
 *   port     = 7420
 *   threads  = 3                 ; default: logical CPUs - 1 (one stays
 *                                ; for networking and the OS); 0 = none
 *   gpu      = auto              ; auto: offer it if there is one; yes:
 *                                ; fail without one; no: CPU only
 *   announce = yes               ; no = only reachable by address
 *   nice     = yes               ; lower this process's priority
 */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <sys/resource.h>
#endif

#include "ini.h"
#include "net_discovery.h"
#include "net_peer.h"
#include "net_socket.h"
#include "remote/session.h"
#include "renderer.h"
#include "sysinfo.h"
#include "tools/bench_scene.h"
#include "tools/headless_gl.h"
#include "viewport.h"

rt_renderer *rt_cpu_renderer_create_threads(int threads);

static volatile sig_atomic_t g_quit;
static void on_signal(int sig) { (void)sig; g_quit = 1; }

typedef struct {
    char name[64];
    int  port;
    int  threads;
    int  gpu;           /* -1 auto, 0 no, 1 required */
    int  announce;
    int  nice;
    int  quiet;
    net_addr targets[NET_DISCOVERY_TARGETS_MAX];
    int  ntargets;
} options;

static void usage(void) {
    fprintf(stderr,
        "usage: rtworker [--config FILE] [--name NAME] [--port PORT] [--threads N]\n"
        "                [--gpu | --no-gpu] [--no-announce] [--no-nice]\n"
        "                [--target IP]... [--quiet]\n"
        "Lends this machine's GPU and CPU to raytracing apps on the LAN.\n"
        "--threads 0 offers no CPU; --gpu fails if there's no usable GPU.\n");
}

static void log_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void log_line(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    fflush(stdout);
}

static void lower_priority(void) {
#ifdef _WIN32
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
#else
    setpriority(PRIO_PROCESS, 0, 10);
#endif
}

static void load_config(const char *path, options *o) {
    ini_file *ini = ini_load(path);
    if (!ini) { fprintf(stderr, "rtworker: can't read %s\n", path); exit(2); }
    const char *v = ini_get(ini, "worker", "name");
    if (v) snprintf(o->name, sizeof o->name, "%s", v);
    o->port = ini_get_int(ini, "worker", "port", o->port);
    o->threads = ini_get_int(ini, "worker", "threads", o->threads);
    v = ini_get(ini, "worker", "gpu");
    if (v) o->gpu = !strcmp(v, "auto") ? -1 : ini_get_bool(ini, "worker", "gpu", 0);
    o->announce = ini_get_bool(ini, "worker", "announce", o->announce);
    o->nice = ini_get_bool(ini, "worker", "nice", o->nice);
    ini_free(ini);
}

static void parse_args(int argc, char **argv, options *o) {
    /* The config file first, so flags override it wherever they are. */
    for (int i = 1; i < argc - 1; i++)
        if (!strcmp(argv[i], "--config")) load_config(argv[i + 1], o);
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--config") && v) { i++; continue; }
        if (!strcmp(a, "--name") && v) { snprintf(o->name, sizeof o->name, "%s", v); i++; }
        else if (!strcmp(a, "--port") && v) { o->port = atoi(v); i++; }
        else if (!strcmp(a, "--threads") && v) { o->threads = atoi(v); i++; }
        else if (!strcmp(a, "--target") && v) {
            if (o->ntargets < NET_DISCOVERY_TARGETS_MAX &&
                net_addr_parse(v, (uint16_t)o->port, &o->targets[o->ntargets]) == 0)
                o->ntargets++;
            else fprintf(stderr, "rtworker: bad target %s\n", v);
            i++;
        }
        else if (!strcmp(a, "--gpu")) o->gpu = 1;
        else if (!strcmp(a, "--no-gpu")) o->gpu = 0;
        else if (!strcmp(a, "--no-announce")) o->announce = 0;
        else if (!strcmp(a, "--no-nice")) o->nice = 0;
        else if (!strcmp(a, "--quiet")) o->quiet = 1;
        else { usage(); exit(!strcmp(a, "--help") || !strcmp(a, "-h") ? 0 : 2); }
    }
}

/* ---- state ---- */

typedef struct {
    options            opt;
    sysinfo            info;
    char               devices[48];
    char               gpu_name[48];
    char               machine_id[33];
    net_discovery     *disc;
    net_sock           listener;
    net_peer_config    pcfg;
    headless_gl        hg;
    rt_renderer       *cpu, *gl;
    rt_renderer       *local;         /* one of the two, or a split of both */
    rt_remote_session *session;
    net_peer          *host;          /* the one we serve */
    char               host_name[32];
    uint64_t           host_since_ms;
    net_peer          *refused[8];    /* others, being told why */
    uint64_t           last_report_ms;
    uint64_t           frames_at_report;
} worker;

/* The GPU, if there's a usable one: a context with nothing on screen and
 * the OpenGL compute backend on it. Leaves w->gl NULL and says why not. */
static void open_gpu(worker *w, char *why, size_t n) {
    if (headless_gl_open(&w->hg) != 0) {
        snprintf(why, n, "no OpenGL 4.3 context: %s", w->hg.why);
        return;
    }
    if ((strstr(w->hg.renderer, "llvmpipe") || strstr(w->hg.renderer, "softpipe")) &&
        w->opt.gpu != 1) {
        snprintf(why, n, "only software GL here (%s), which is just the CPU again",
                 w->hg.renderer);
        headless_gl_close(&w->hg);
        return;
    }
    w->gl = rt_renderer_create(RT_BACKEND_OPENGL);
    if (!w->gl) {
        snprintf(why, n, "the OpenGL backend can't use %s (needs compute shaders)",
                 w->hg.renderer);
        headless_gl_close(&w->hg);
        return;
    }
    headless_gl_short_name(w->hg.renderer, w->gpu_name, sizeof w->gpu_name);
}

/* Render two small frames before offering anything. A GPU driver may
 * only finish compiling the shader at its first dispatch (minutes on
 * llvmpipe, and on NVIDIA until its disk cache has it), and the first
 * band would otherwise block this thread long enough for the host to
 * give up on the connection. */
static double warm_up(rt_renderer *r) {
    uint64_t t0 = net_time_us();
    scene *s = bench_scene_create();
    scene_camera *cam = scene_camera_create((vector){0, 0, 0}, (vector){0, 0, 1});
    rt_viewport vp = {64, 36, 1.0f};
    uint32_t px[64 * 36];
    uint32_t ids[64 * 36];
    float depth[64 * 36], normal[3 * 64 * 36];
    rt_gbuffer g = {ids, depth, normal};
    for (int f = 0; f < 2; f++) {
        bench_scene_animate(s, cam, f);
        rt_renderer_render(r, s, cam, &vp, px, &g);
    }
    scene_camera_destroy(cam);
    scene_destroy(s);
    return (double)(net_time_us() - t0) / 1000.0;
}

static void announce(worker *w) {
    if (!w->disc) return;
    rt_remote_announce a;
    memset(&a, 0, sizeof a);
    snprintf(a.name, sizeof a.name, "%s", w->opt.name);
    snprintf(a.devices, sizeof a.devices, "%s", w->devices);
    snprintf(a.machine_id, sizeof a.machine_id, "%s", w->machine_id);
    a.threads = w->opt.threads;
    a.in_use = w->host != NULL;
    snprintf(a.host, sizeof a.host, "%s", w->host ? w->host_name : "");
    uint8_t blob[NET_DISCOVERY_APP_MAX];
    size_t n = rt_remote_announce_encode(&a, blob, sizeof blob);
    net_discovery_set_app(w->disc, blob, n);
}

static void accept_connections(worker *w) {
    for (;;) {
        net_addr from;
        net_sock s = net_tcp_accept(w->listener, &from);
        if (s == NET_SOCK_INVALID) return;
        net_peer *p = net_peer_from_accepted(s, &from, &w->pcfg);
        if (!p) continue;
        if (!w->host) {
            w->host = p;
            continue;
        }
        int slot = -1;
        for (int i = 0; i < 8; i++) if (!w->refused[i]) { slot = i; break; }
        if (slot < 0) net_peer_free(p);        /* too many at once: just drop */
        else w->refused[slot] = p;
    }
}

static void service_refused(worker *w) {
    for (int i = 0; i < 8; i++) {
        net_peer *p = w->refused[i];
        if (!p) continue;
        if (net_peer_get_state(p) == NET_PEER_PENDING) {
            char why[96];
            snprintf(why, sizeof why, "busy: in use by %s", w->host_name);
            net_peer_reject(p, why);
            char a[32];
            net_addr ra = net_peer_remote_addr(p);
            log_line("turned away %s (%s)", net_addr_format(&ra, a, sizeof a), why);
        }
        net_msg m;
        int rc;
        while ((rc = net_peer_update(p, &m)) == 1) {}
        if (rc < 0) { net_peer_free(p); w->refused[i] = NULL; }
    }
}

static void drop_host(worker *w, const char *why) {
    rt_remote_session_stats st = rt_remote_session_get_stats(w->session);
    double secs = (double)(net_time_ms() - w->host_since_ms) / 1000.0;
    log_line("host %s left after %.0f s, %llu bands: %s", w->host_name, secs,
             (unsigned long long)st.frames, why);
    net_peer_free(w->host);
    w->host = NULL;
    w->host_name[0] = 0;
    /* A fresh session for the next host: its blob cache starts empty. */
    rt_remote_session_destroy(w->session);
    w->session = rt_remote_session_create(w->local);
    w->frames_at_report = 0;
    announce(w);
}

static void service_host(worker *w) {
    net_peer *p = w->host;
    if (!p) return;
    if (net_peer_get_state(p) == NET_PEER_PENDING) {
        net_addr ra = net_peer_remote_addr(p);
        net_addr_format(&ra, w->host_name, sizeof w->host_name);
        uint8_t blob[128];
        size_t n = rt_remote_welcome(blob, sizeof blob, w->opt.name, w->devices);
        net_peer_accept(p, blob, n);
        w->host_since_ms = net_time_ms();
        w->last_report_ms = w->host_since_ms;
        log_line("host %s connected", w->host_name);
        announce(w);
    }
    net_msg m;
    int rc;
    while ((rc = net_peer_update(p, &m)) == 1) {
        if (rt_remote_session_handle(w->session, p, &m) != 0) {
            net_peer_close(p);
            log_line("host %s sent a malformed message, closing", w->host_name);
            break;
        }
    }
    if (rc < 0) {
        const char *why = net_peer_close_reason(p);
        if (w->host_name[0]) drop_host(w, why[0] ? why : "closed");
        else { net_peer_free(p); w->host = NULL; }   /* never finished its hello */
    }
}

static void report(worker *w) {
    if (!w->host || !w->host_name[0] || w->opt.quiet) return;
    uint64_t now = net_time_ms();
    if (now - w->last_report_ms < 5000) return;
    rt_remote_session_stats st = rt_remote_session_get_stats(w->session);
    double secs = (double)(now - w->last_report_ms) / 1000.0;
    double fps = (double)(st.frames - w->frames_at_report) / secs;
    char cache[32];
    net_peer_stats ps = net_peer_get_stats(w->host);
    /* With a GPU and a CPU, how this machine split its last band. */
    char split[128] = "";
    rt_multi_stats ms;
    if (rt_multi_get_stats(w->local, &ms) == 0) {
        size_t len = 0;
        for (int i = 0; i < ms.workers && len < sizeof split; i++) {
            int rows = ms.w[i].y1 - ms.w[i].y0;
            len += (size_t)snprintf(split + len, sizeof split - len, "%s%s %d%%%s",
                                    i ? " / " : " (", i == 0 && w->gl ? w->gpu_name : ms.w[i].name,
                                    st.rows > 0 ? (100 * rows + st.rows / 2) / st.rows : 0,
                                    ms.w[i].benched ? " left out" : "");
        }
        if (len < sizeof split) snprintf(split + len, sizeof split - len, ")");
    }
    log_line("serving %s: %.1f bands/s, last %d of %d rows (%dx%d) in %.1f ms%s, "
             "rtt %.1f ms, cache %s%s%s",
             w->host_name, fps, st.rows, st.height, st.width, st.height, st.render_ms, split,
             (double)ps.rtt_us / 1000.0, sysinfo_format_bytes(st.blob_bytes, cache, sizeof cache),
             st.last_error[0] ? ", last error: " : "", st.last_error);
    w->last_report_ms = now;
    w->frames_at_report = st.frames;
}

int main(int argc, char **argv) {
    worker w;
    memset(&w, 0, sizeof w);
    w.listener = NET_SOCK_INVALID;
    sysinfo_query(&w.info);
    int logical = w.info.cpu_logical > 0 ? w.info.cpu_logical : sysinfo_cpu_logical();
    w.opt.port = RT_REMOTE_PORT;
    w.opt.threads = logical > 1 ? logical - 1 : 1;
    w.opt.gpu = -1;
    w.opt.announce = 1;
    w.opt.nice = 1;
    snprintf(w.opt.name, sizeof w.opt.name, "%s", w.info.hostname[0] ? w.info.hostname : "rtworker");
    parse_args(argc, argv, &w.opt);
    if (w.opt.threads < 0) w.opt.threads = 0;
    if (w.opt.threads > logical) {
        log_line("only %d CPU threads here; offering %d", logical, logical);
        w.opt.threads = logical;
    }
    if (w.opt.port <= 0 || w.opt.port > 65535) { fprintf(stderr, "rtworker: bad port\n"); return 2; }

    if (net_init() != 0) { fprintf(stderr, "rtworker: networking unavailable\n"); return 1; }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    if (w.opt.nice) lower_priority();

    /* The GPU first: its context belongs to this thread, which is also
     * the one that renders (rt_remote_session_handle, from the loop). */
    char no_gpu[384] = "turned off (--no-gpu)";
    if (w.opt.gpu != 0) open_gpu(&w, no_gpu, sizeof no_gpu);
    if (!w.gl && w.opt.gpu == 1) { fprintf(stderr, "rtworker: --gpu: %s\n", no_gpu); return 1; }
    if (!w.gl && w.opt.threads == 0) {
        fprintf(stderr, "rtworker: nothing to offer: --threads 0 and no GPU (%s)\n", no_gpu);
        return 1;
    }
    if (w.opt.threads > 0) {
        w.cpu = rt_cpu_renderer_create_threads(w.opt.threads);
        if (!w.cpu) { fprintf(stderr, "rtworker: CPU renderer failed to start\n"); return 1; }
    }
    if (w.gl && w.cpu) {
        rt_renderer *both[2] = { w.gl, w.cpu };
        w.local = rt_multi_create_with(both, 2);
        if (!w.local) { fprintf(stderr, "rtworker: can't split between GPU and CPU\n"); return 1; }
        snprintf(w.devices, sizeof w.devices, "%s + CPU x%d", w.gpu_name, w.opt.threads);
    } else if (w.gl) {
        w.local = w.gl;
        snprintf(w.devices, sizeof w.devices, "%s", w.gpu_name);
    } else {
        w.local = w.cpu;
        snprintf(w.devices, sizeof w.devices, "CPU x%d", w.opt.threads);
    }
    if (w.gl) {
        log_line("warming up the GPU (%s): the first start can take minutes while the "
                 "driver compiles and caches the shader...", w.gpu_name);
        log_line("  ready in %.1f s", warm_up(w.local) / 1000.0);
    }
    w.session = rt_remote_session_create(w.local);
    if (sysinfo_machine_id("rtworker", w.machine_id) != 0) w.machine_id[0] = 0;

    w.listener = net_tcp_listen((uint16_t)w.opt.port, 8);
    if (w.listener == NET_SOCK_INVALID) {
        fprintf(stderr, "rtworker: can't listen on TCP port %d (another rtworker?)\n", w.opt.port);
        return 1;
    }
    w.pcfg.service = RT_REMOTE_SERVICE;
    w.pcfg.version = RT_REMOTE_VERSION;
    w.pcfg.max_payload = 256u << 20;   /* a big texture arrives in one message */
    w.pcfg.timeout_ms = 5000;

    if (w.opt.announce) {
        net_discovery_config dc;
        memset(&dc, 0, sizeof dc);
        dc.service = RT_REMOTE_SERVICE;
        dc.port = (uint16_t)w.opt.port;
        memcpy(dc.targets, w.opt.targets, sizeof dc.targets);
        dc.ntargets = w.opt.ntargets;
        dc.announce = 1;
        dc.version = RT_REMOTE_VERSION;
        dc.tcp_port = (uint16_t)w.opt.port;
        w.disc = net_discovery_open(&dc);
        if (!w.disc) log_line("can't open UDP port %d: not announcing (hosts can still connect "
                              "by address)", w.opt.port);
        announce(&w);
    }

    log_line("rtworker \"%s\": %s (%s, %d threads) on port %d%s", w.opt.name, w.devices,
             w.info.cpu_model[0] ? w.info.cpu_model : "unknown CPU", logical, w.opt.port,
             w.disc ? ", announcing" : "");
    if (w.gl) log_line("GPU: %s, OpenGL %s%s%s%s", w.hg.renderer, w.hg.version,
                       w.hg.picked[0] ? " (via " : "", w.hg.picked, w.hg.picked[0] ? ")" : "");
    else log_line("GPU: not offered: %s", no_gpu);
    if (!w.machine_id[0]) log_line("no OS machine ID here (a container?); hosts will see "
                                   "this worker as new on every start");

    while (!g_quit) {
        net_sock socks[11];
        int n = 0;
        socks[n++] = w.listener;
        if (w.disc) socks[n++] = net_discovery_socket(w.disc);
        if (w.host) socks[n++] = net_peer_socket(w.host);
        for (int i = 0; i < 8; i++) if (w.refused[i]) socks[n++] = net_peer_socket(w.refused[i]);
        uint8_t ready[11];
        int busy = w.host && net_peer_pending_out(w.host) > 0;
        net_wait_readable(socks, n, busy ? 1 : 50, ready);
        if (w.hg.win) SDL_PumpEvents();   /* keep the hidden window's queue empty */

        accept_connections(&w);
        service_host(&w);
        service_refused(&w);
        if (w.disc) net_discovery_poll(w.disc);
        report(&w);
    }

    log_line("shutting down");
    if (w.host) {
        net_peer_close(w.host);
        uint64_t until = net_time_ms() + 300;
        net_msg m;
        while (net_time_ms() < until && net_peer_update(w.host, &m) >= 0) {}
        net_peer_free(w.host);
    }
    for (int i = 0; i < 8; i++) if (w.refused[i]) net_peer_free(w.refused[i]);
    if (w.disc) net_discovery_close(w.disc);
    net_close(w.listener);
    rt_remote_session_destroy(w.session);
    if (w.local != w.gl && w.local != w.cpu) rt_renderer_destroy(w.local);   /* the split */
    rt_renderer_destroy(w.gl);      /* while its context is still current */
    rt_renderer_destroy(w.cpu);
    headless_gl_close(&w.hg);
    net_shutdown();
    return 0;
}
