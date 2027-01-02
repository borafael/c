/* portal_sphere: object-traversal demo, sphere portal pair.
 *
 * Two spherical "portal volumes" (E and F) paired together. A small
 * orange sphere oscillates along Z through E, with a small Y offset so
 * its path never crosses E's center (the sphere-portal map is singular
 * there). F is lifted in +Y so the antipodal direction from a traveler
 * above E brings the virtual back DOWN to floor level rather than
 * launching it into the air.
 *
 * As the traveler oscillates:
 *   - Outside E (z far from E.z): full original visible.
 *   - Crossing E's surface:        half original + half virtual at F.
 *   - Fully inside E:              full virtual visible near F's floor
 *                                   antipode.
 *
 * Honest caveat: the virtual is rendered with a RIGID-translation
 * approximation of the sphere-portal map (true map would distort the
 * sphere into a non-sphere). Looks right at the surface crossing and
 * for fully-inside/outside; through-portal views are not physically
 * consistent.
 *
 * B toggles a shimmer on both portals: a bump (ripples) on their
 * material bends the rays passing through, so the view on the other
 * side wobbles like through water (on by default).
 *
 * --shot out.ppm renders one frame headless (CPU) and exits;
 * --no-shimmer for the plain portals. */

#include "renderer.h"
#include "viewport.h"
#include "scene.h"
#include "sphere.h"
#include <SDL2/SDL.h>

#define GL_GLEXT_PROTOTYPES 1
#include "gl_compat.h"
#include "sdl_display.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define INIT_WINDOW_W 960
#define INIT_WINDOW_H 600
#define FOV (M_PI / 2.8f)

#define TRAV_X         4.0f
#define TRAV_Y         0.9f
#define TRAV_Z_CENTER  4.0f
#define TRAV_Z_AMP     3.0f
#define TRAV_RADIUS    0.30f
#define TRAV_PERIOD    8.0f

static int traveler_idx = -1;
static int portal_mat[2] = {-1, -1};

#define SHIMMER_STRENGTH 0.15f   /* slope of the bump's tilt */
#define SHIMMER_SCALE    0.8f    /* longest ripple, world units */

/* Portal shimmer: ripples bumped onto both portal materials. */
static void set_shimmer(scene *sc, int on, float t) {
    for (int i = 0; i < 2; i++) {
        if (portal_mat[i] < 0) continue;
        sc->materials[portal_mat[i]].bump = (scene_bump){
            on ? SCENE_BUMP_RIPPLES : SCENE_BUMP_NONE,
            SHIMMER_STRENGTH, SHIMMER_SCALE, t };
    }
}

static void build_scene(scene **scene_out, scene_camera **camera_out) {
    scene *sc = scene_create();

    int m_floor = scene_add_material(sc, (scene_material){
        .albedo = {180, 180, 180}, .tex.color2 = {60, 60, 60},
        .tex.kind = SCENE_TEX_CHECKER, .tex.scale = 1.0f,
        .portal_index = -1});
    scene_add_plane(sc, (scene_plane){
        .point = {0, -0.5f, 0}, .normal = {0, 1, 0}, .material = m_floor});

    int m_red  = scene_add_material(sc, (scene_material){
        .albedo = {220,  70,  70}, .portal_index = -1});
    int m_blue = scene_add_material(sc, (scene_material){
        .albedo = { 70, 120, 220}, .portal_index = -1});
    scene_add_sphere(sc, (scene_sphere){
        .center = { 0.8f, -0.1f,  0.0f}, .radius = 0.35f, .material = m_red});
    scene_add_sphere(sc, (scene_sphere){
        .center = {-2.0f,  0.2f, -1.0f}, .radius = 0.30f, .material = m_blue});

    /* Sphere indices: red=0, blue=1, E=2, F=3, traveler=4. */
    int sph_E = 2, sph_F = 3;
    int pE = scene_add_portal(sc, (scene_portal){
        .kind = SCENE_PORTAL_PAIRED_RIGID,
        .partner_kind = SCENE_PRIM_SPHERE, .partner_index = sph_F});
    int pF = scene_add_portal(sc, (scene_portal){
        .kind = SCENE_PORTAL_PAIRED_RIGID,
        .partner_kind = SCENE_PRIM_SPHERE, .partner_index = sph_E});
    int mE = scene_add_material(sc, (scene_material){
        .albedo = {255, 100, 100}, .portal_index = pE});
    int mF = scene_add_material(sc, (scene_material){
        .albedo = {100, 100, 255}, .portal_index = pF});
    portal_mat[0] = mE;
    portal_mat[1] = mF;

    scene_add_sphere(sc, (scene_sphere){     /* sphere index 2 = E */
        .center = {4.0f, 0.5f, 4.0f}, .radius = 1.0f, .material = mE});
    scene_add_sphere(sc, (scene_sphere){     /* sphere index 3 = F */
        .center = {-5.0f, 1.6f, 4.0f}, .radius = 1.0f, .material = mF});

    int m_trav = scene_add_material(sc, (scene_material){
        .albedo = {255, 140, 40}, .portal_index = -1});
    traveler_idx = scene_add_sphere(sc, (scene_sphere){
        .center = {TRAV_X, TRAV_Y, TRAV_Z_CENTER - TRAV_Z_AMP},
        .radius = TRAV_RADIUS,
        .material = m_trav,
        .portal_sphere1 = {sph_E + 1},
    });

    scene_set_ambient(sc, 0.3f);
    scene_add_light(sc, (scene_light){
        .direction = {0.4f, 0.9f, 0.3f}, .intensity = 0.8f});

    *scene_out  = sc;
    /* Camera starts at +Z looking at the area between E and F. */
    *camera_out = scene_camera_create(
        (vector){2.0f, 1.4f, 8.0f},
        (vector){-0.2f, -0.2f, -1.0f});
}

static vector cam_dir_from_yp(float yaw, float pitch) {
    return (vector){cosf(pitch) * sinf(yaw), sinf(pitch),
                    cosf(pitch) * cosf(yaw)};
}

static void blit(GLuint tex, GLuint fbo, const uint32_t *pixels,
                 int rw, int rh, int ww, int wh) {
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, rw, rh,
                    GL_BGRA, GL_UNSIGNED_BYTE, pixels);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, tex, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, rw, rh, 0, wh, ww, 0,
                      GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
}

static int write_ppm(const char *path, const uint32_t *px, int w, int h) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        unsigned char c[3] = { px[i] >> 16 & 255, px[i] >> 8 & 255, px[i] & 255 };
        fwrite(c, 1, 3, f);
    }
    fclose(f);
    return 1;
}

int main(int argc, char *argv[]) {
    const char *shot = NULL;
    int shimmer = 1;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--no-shimmer")) shimmer = 0;
        else { fprintf(stderr, "usage: %s [--shot out.ppm] [--no-shimmer]\n", argv[0]); return 1; }
    }
    if (shot) {
        scene *sc; scene_camera *cam;
        build_scene(&sc, &cam);
        set_shimmer(sc, shimmer, 1.0f);
        scene_camera_place(cam, (vector){3.2f, 1.1f, 7.2f},
                           vector_normalize((vector){0.2f, -0.15f, -1.0f}));
        int w = 640, h = 400;
        uint32_t *px = malloc((size_t)w * h * sizeof *px);
        rt_renderer *r = rt_renderer_create(RT_BACKEND_CPU);
        rt_viewport svp = {w, h, (float)FOV};
        rt_renderer_render(r, sc, cam, &svp, px, NULL);
        int ok = write_ppm(shot, px, w, h);
        rt_renderer_destroy(r);
        free(px);
        scene_camera_destroy(cam);
        scene_destroy(sc);
        if (!ok) { fprintf(stderr, "can't write %s\n", shot); return 1; }
        return 0;
    }
    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
        fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1;
    }
    sdl_display_request_context();
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    int ww = INIT_WINDOW_W, wh = INIT_WINDOW_H;
    SDL_Window *win = SDL_CreateWindow("portal_sphere — sphere through a sphere portal",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, ww, wh, SDL_WINDOW_OPENGL);
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    SDL_GL_SetSwapInterval(1);
    gl_compat_init((gl_compat_loader_fn)SDL_GL_GetProcAddress);

    rt_renderer *rnd = rt_renderer_create(RT_BACKEND_CPU);
    scene *sc; scene_camera *cam;
    build_scene(&sc, &cam);

    int rw = ww / 2, rh = wh / 2;
    uint32_t *px = calloc((size_t)(rw * rh), sizeof(uint32_t));
    rt_viewport vp = {rw, rh, FOV};

    GLuint tex, fbo;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, rw, rh, 0,
                 GL_BGRA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &fbo);

    vector cam_pos = {2.0f, 1.4f, 8.0f};
    float cam_yaw = -0.2f, cam_pitch = -0.2f;
    float move_speed = 3.0f, look_speed = 1.6f;
    int auto_orbit = 1, running = 1;
    Uint32 start = SDL_GetTicks(), last = start, fps_t = start;
    int fps_n = 0;
    char title[160];

    while (running) {
        Uint32 now = SDL_GetTicks();
        float dt = (now - last) / 1000.0f;
        last = now;
        float t = (now - start) / 1000.0f;

        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = 0;
            if (e.type == SDL_KEYDOWN) {
                if (e.key.keysym.sym == SDLK_ESCAPE) running = 0;
                if (e.key.keysym.sym == SDLK_SPACE)  auto_orbit = !auto_orbit;
                if (e.key.keysym.sym == SDLK_b)      shimmer = !shimmer;
            }
        }
        const Uint8 *k = SDL_GetKeyboardState(NULL);
        if (k[SDL_SCANCODE_W] || k[SDL_SCANCODE_S] || k[SDL_SCANCODE_A] ||
            k[SDL_SCANCODE_D] || k[SDL_SCANCODE_LEFT] || k[SDL_SCANCODE_RIGHT] ||
            k[SDL_SCANCODE_UP] || k[SDL_SCANCODE_DOWN])
            auto_orbit = 0;

        if (auto_orbit) {
            /* Orbit centered between E and F at radius 7, looking at
             * the midpoint so both portals stay roughly in frame. */
            float a = t * 0.18f;
            cam_pos.x = -0.5f + sinf(a) * 7.0f;
            cam_pos.z =  4.0f + cosf(a) * 7.0f;
            cam_pos.y = 1.5f + sinf(t * 0.3f) * 0.3f;
            vector look = {-0.5f, 0.5f, 4.0f};
            vector dir = vector_normalize(vector_sub(look, cam_pos));
            cam_yaw   = atan2f(dir.x, dir.z);
            cam_pitch = asinf(dir.y);
        } else {
            if (k[SDL_SCANCODE_LEFT])  cam_yaw   -= look_speed * dt;
            if (k[SDL_SCANCODE_RIGHT]) cam_yaw   += look_speed * dt;
            if (k[SDL_SCANCODE_UP])    cam_pitch += look_speed * dt;
            if (k[SDL_SCANCODE_DOWN])  cam_pitch -= look_speed * dt;
            if (cam_pitch >  1.4f) cam_pitch =  1.4f;
            if (cam_pitch < -1.4f) cam_pitch = -1.4f;
            vector fwd = {sinf(cam_yaw), 0, cosf(cam_yaw)};
            vector rgt = {cosf(cam_yaw), 0, -sinf(cam_yaw)};
            if (k[SDL_SCANCODE_W]) cam_pos = vector_add(cam_pos, vector_scale(fwd,  move_speed * dt));
            if (k[SDL_SCANCODE_S]) cam_pos = vector_add(cam_pos, vector_scale(fwd, -move_speed * dt));
            if (k[SDL_SCANCODE_D]) cam_pos = vector_add(cam_pos, vector_scale(rgt,  move_speed * dt));
            if (k[SDL_SCANCODE_A]) cam_pos = vector_add(cam_pos, vector_scale(rgt, -move_speed * dt));
        }
        scene_camera_place(cam, cam_pos, cam_dir_from_yp(cam_yaw, cam_pitch));

        if (traveler_idx >= 0) {
            float phase = t * (2.0f * (float)M_PI / TRAV_PERIOD);
            sc->spheres[traveler_idx].center.z =
                TRAV_Z_CENTER + TRAV_Z_AMP * sinf(phase);
        }

        set_shimmer(sc, shimmer, t);
        rt_renderer_render(rnd, sc, cam, &vp, px, NULL);
        blit(tex, fbo, px, rw, rh, ww, wh);
        SDL_GL_SwapWindow(win);

        fps_n++;
        if (now - fps_t >= 1000) {
            snprintf(title, sizeof(title),
                     "portal_sphere - %d FPS (%dx%d) %s%s",
                     fps_n, rw, rh, auto_orbit ? "[orbit]" : "[manual]",
                     shimmer ? " [shimmer: B]" : "");
            SDL_SetWindowTitle(win, title);
            fps_n = 0;
            fps_t = now;
        }
    }
    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &tex);
    rt_renderer_destroy(rnd);
    free(px);
    scene_camera_destroy(cam);
    scene_destroy(sc);
    SDL_GL_DeleteContext(ctx);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
