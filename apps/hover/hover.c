#include "hover.h"

#include <math.h>
#include <string.h>

/* Body-frame geometry: x right, y up, z forward (metres). */
static const vector HOVER_LOCAL[HOVER_POINTS] = {
    { -0.70f, -0.15f,  0.95f }, {  0.70f, -0.15f,  0.95f },
    { -0.70f, -0.15f, -0.95f }, {  0.70f, -0.15f, -0.95f },
};
#define BODY_SPHERES 2
static const vector BODY_LOCAL[BODY_SPHERES] = {
    { 0.0f, 0.0f, 0.55f }, { 0.0f, 0.0f, -0.55f },
};
/* Moments of inertia about the body axes (pitch, yaw, roll), unit mass. */
#define I_PITCH 0.9f
#define I_YAW   1.2f
#define I_ROLL  0.5f

hover_params hover_params_default(void) {
    return (hover_params){
        .gravity       = 15.0f,
        .rest_height   = 1.0f,
        .ray_length    = 4.0f,
        .spring_k      = 40.0f,
        .spring_c      = 4.0f,
        .spring_prog   = 6.0f,
        .thrust        = 18.0f,
        .air_thrust    = 0.25f,
        .brake         = 26.0f,
        .traction      = 1.0f,
        .climb_full    = 0.15f,   /* ~9 deg */
        .climb_zero    = 0.50f,   /* 30 deg */
        .reverse       = 9.0f,
        .drag_lin      = 0.08f,
        .drag_quad     = 0.0063f,
        .rough_drag    = 0.55f,
        .grip          = 3.5f,
        .rough_grip    = 2.5f,
        .turn_rate     = 2.1f,
        .turn_response = 9.0f,
        .air_turn      = 0.35f,
        .air_level     = 6.0f,
        .ang_damp      = 2.5f,
        .body_radius   = 0.48f,
        .restitution   = 0.15f,
        .wall_scrape   = 0.6f,
    };
}

static vector to_world(const hover_ship *s, vector l) {
    return vector_add(vector_add(vector_scale(s->right, l.x), vector_scale(s->up, l.y)),
                      vector_scale(s->fwd, l.z));
}

vector hover_point(const hover_ship *s, int k) {
    return vector_add(s->pos, to_world(s, HOVER_LOCAL[k]));
}

float hover_forward_speed(const hover_ship *s) {
    return vector_dot(s->vel, s->fwd);
}

void hover_place(hover_ship *s, vector pos, vector fwd) {
    memset(s, 0, sizeof(*s));
    fwd.y = 0;
    if (vector_magnitude(fwd) < 1e-4f) fwd = (vector){0, 0, 1};
    s->fwd = vector_normalize(fwd);
    s->up = (vector){0, 1, 0};
    s->right = vector_normalize(vector_cross(s->up, s->fwd));
    s->pos = pos;
    for (int k = 0; k < HOVER_POINTS; k++) s->ground_dist[k] = -1.0f;
}

/* Rotate v about unit axis k by angle a (Rodrigues). */
static vector rotate(vector v, vector k, float a) {
    float c = cosf(a), sn = sinf(a);
    vector kxv = vector_cross(k, v);
    float kdv = vector_dot(k, v);
    return vector_add(vector_add(vector_scale(v, c), vector_scale(kxv, sn)),
                      vector_scale(k, kdv * (1.0f - c)));
}

/* Torque (world) to angular acceleration (world) via body inertia. */
static vector ang_accel(const hover_ship *s, vector torque) {
    float tx = vector_dot(torque, s->right) / I_PITCH;
    float ty = vector_dot(torque, s->up) / I_YAW;
    float tz = vector_dot(torque, s->fwd) / I_ROLL;
    return to_world(s, (vector){tx, ty, tz});
}

typedef struct {
    hover_ship *s;
    const hover_params *p;
    float dt;
    vector push;
} contact_ctx;

static void on_contact(void *user, vector n, float depth, surface_kind surf) {
    contact_ctx *cx = user;
    hover_ship *s = cx->s;
    const hover_params *p = cx->p;

    /* Positional fix: keep the deepest push along each direction. */
    vector corr = vector_scale(n, depth);
    float along = vector_dot(cx->push, n);
    if (along < depth) cx->push = vector_add(cx->push, vector_scale(n, depth - along));
    (void)corr;

    float vn = vector_dot(s->vel, n);
    if (vn >= 0) return;
    float speed = vector_magnitude(s->vel);
    if (-vn > s->impact) s->impact = -vn;
    /* A wall is anything steep relative to the ship, not to the world:
     * the loop's floor stands vertical halfway up. */
    int wallish = fabsf(vector_dot(n, s->up)) < 0.6f;
    if (wallish || surf == SURF_WALL) s->hit_wall = 1;

    vector vt = vector_sub(s->vel, vector_scale(n, vn));
    float steep = speed > 1e-3f ? -vn / speed : 0.0f;     /* 0 glancing .. 1 head-on */
    float keep = 1.0f - (wallish ? p->wall_scrape : 0.3f) * steep;
    if (keep < 0) keep = 0;
    s->vel = vector_add(vector_scale(vt, keep), vector_scale(n, -vn * p->restitution));

    /* Scraping a wall turns the nose along it (a rate, applied while in
     * contact), so a scrape feels like being guided, not snagged. Only
     * about the ship's own up: a wall never flips you. */
    if (wallish && speed > 2.0f) {
        vector along_wall = vector_sub(s->fwd, vector_scale(n, vector_dot(s->fwd, n)));
        if (vector_magnitude(along_wall) > 1e-3f) {
            along_wall = vector_normalize(along_wall);
            float yaw = vector_dot(vector_cross(s->fwd, along_wall), s->up);
            s->omega = vector_add(s->omega, vector_scale(s->up, yaw * 40.0f * cx->dt));
        }
    }
}

void hover_step(hover_ship *s, const hover_params *p, course *c,
                hover_input in, float dt) {
    vector lin = {0, -p->gravity, 0};
    vector torque = {0, 0, 0};
    vector down = vector_scale(s->up, -1.0f);
    float load = 0;   /* total spring push this step, m/s^2 */

    /* ---- hover springs ---- */
    s->contacts = 0;
    s->on_road = 0;
    for (int k = 0; k < HOVER_POINTS; k++) {
        vector arm = to_world(s, HOVER_LOCAL[k]);
        vector pw = vector_add(s->pos, arm);
        course_hit h = course_raycast(c, pw, down, p->ray_length);
        s->ground_dist[k] = h.t;
        if (h.t < 0 || h.t >= p->rest_height) continue;
        float facing = vector_dot(h.normal, s->up);   /* walls push little */
        if (facing <= 0.05f) continue;
        s->contacts++;
        if (h.surface == SURF_ROAD) s->on_road++;
        vector vpoint = vector_add(s->vel, vector_cross(s->omega, arm));
        /* Progressive: stiffer as it compresses, so the ~10 g at the
         * bottom of the loop doesn't bottom the ship out. */
        float x = p->rest_height - h.t;
        float f = p->spring_k * x * (1.0f + p->spring_prog * x * x)
                - p->spring_c * vector_dot(vpoint, s->up);
        if (f <= 0) continue;
        f *= facing;
        load += f;
        vector F = vector_scale(s->up, f);
        lin = vector_add(lin, F);
        torque = vector_add(torque, vector_cross(arm, F));
    }
    float gnd = (float)s->contacts / HOVER_POINTS;
    float road = s->contacts ? (float)s->on_road / s->contacts : 1.0f;
    if (s->contacts) s->air_time = 0;
    else s->air_time += dt;

    /* ---- thrust / brake ---- */
    float ctrl = p->air_thrust + (1.0f - p->air_thrust) * gnd;
    float vf = vector_dot(s->vel, s->fwd);
    float a_fwd;
    if (in.throttle >= 0)    a_fwd = in.throttle * p->thrust;
    else if (vf > 0.5f)      a_fwd = in.throttle * p->brake;
    else                     a_fwd = in.throttle * p->reverse;
    /* The fans can't climb: forward thrust fades out between climb_full
     * and climb_zero (sine of the nose's climb angle). Road slopes stay
     * under climb_full; the loop's rising half runs on momentum alone,
     * which is what makes it a speed test. Braking isn't affected. */
    if (a_fwd > 0) {
        float climb = s->fwd.y;
        float k = (p->climb_zero - climb) / (p->climb_zero - p->climb_full);
        a_fwd *= k < 0 ? 0 : (k > 1 ? 1 : k);
    }
    /* Traction: drive and brake force can't exceed traction * load, like
     * tyres. On flat ground load ~ g, so this never bites; high on the
     * loop at low speed the springs barely press and thrust fades. */
    if (s->contacts) {
        float limit = p->traction * load;
        if (a_fwd > limit) a_fwd = limit;
        if (a_fwd < -limit) a_fwd = -limit;
    }
    lin = vector_add(lin, vector_scale(s->fwd, a_fwd * ctrl));

    s->vel = vector_add(s->vel, vector_scale(lin, dt));

    /* ---- drag and grip ---- */
    float speed = vector_magnitude(s->vel);
    float drag = p->drag_lin + p->drag_quad * speed + gnd * (1.0f - road) * p->rough_drag;
    s->vel = vector_scale(s->vel, fmaxf(0.0f, 1.0f - drag * dt));
    if (gnd > 0) {
        float grip = p->rough_grip + (p->grip - p->rough_grip) * road;
        float vlat = vector_dot(s->vel, s->right);
        float g = fminf(1.0f, grip * gnd * dt);
        s->vel = vector_sub(s->vel, vector_scale(s->right, vlat * g));
    }

    /* ---- rotation ---- */
    s->omega = vector_add(s->omega, vector_scale(ang_accel(s, torque), dt));
    if (s->contacts == 0) {
        vector lv = vector_cross(s->up, (vector){0, 1, 0});
        s->omega = vector_add(s->omega, vector_scale(lv, p->air_level * dt));
    }
    float wy = vector_dot(s->omega, s->up);
    float turn = p->turn_rate * (p->air_turn + (1.0f - p->air_turn) * gnd);
    /* Reversing steers the way a car does. */
    float target = in.steer * turn * (vf < -0.5f ? -1.0f : 1.0f);
    s->omega = vector_add(s->omega, vector_scale(s->up, (target - wy) * fminf(1.0f, p->turn_response * dt)));
    vector wpr = vector_sub(s->omega, vector_scale(s->up, vector_dot(s->omega, s->up)));
    s->omega = vector_sub(s->omega, vector_scale(wpr, fminf(1.0f, p->ang_damp * dt)));

    /* ---- integrate ---- */
    s->pos = vector_add(s->pos, vector_scale(s->vel, dt));
    float w = vector_magnitude(s->omega);
    if (w > 1e-6f) {
        vector axis = vector_scale(s->omega, 1.0f / w);
        s->fwd = rotate(s->fwd, axis, w * dt);
        s->up = rotate(s->up, axis, w * dt);
    }
    s->fwd = vector_normalize(s->fwd);
    s->right = vector_normalize(vector_cross(s->up, s->fwd));
    s->up = vector_cross(s->fwd, s->right);

    /* ---- body collisions ---- */
    for (int b = 0; b < BODY_SPHERES; b++) {
        contact_ctx cx = { s, p, dt, {0, 0, 0} };
        vector center = vector_add(s->pos, to_world(s, BODY_LOCAL[b]));
        if (course_sphere_contacts(c, center, p->body_radius, on_contact, &cx))
            s->pos = vector_add(s->pos, cx.push);
    }
}

int hover_advance(hover_ship *s, const hover_params *p, course *c,
                  hover_input in, float frame_dt, float *accum) {
    float impact = 0;
    int wall = 0, steps = 0;
    *accum += frame_dt;
    while (*accum >= HOVER_DT) {
        s->impact = 0;
        s->hit_wall = 0;
        hover_step(s, p, c, in, HOVER_DT);
        if (s->impact > impact) impact = s->impact;
        wall |= s->hit_wall;
        *accum -= HOVER_DT;
        steps++;
    }
    s->impact = impact;
    s->hit_wall = wall;
    return steps;
}
