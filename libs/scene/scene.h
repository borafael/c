#ifndef SCENE_H
#define SCENE_H

#include <stdint.h>
#include "vector.h"
#include "matrix.h"

/* =========================================================================
 * libs/scene — renderer-agnostic scene representation.
 *
 * The scene is a graphical description of a frame to be rendered. Game
 * state (entities, physics bodies, AI, ...) is extracted into a scene
 * each frame; renderers (raytracer, future wireframe/rasterizer) consume
 * the scene read-only and produce pixels.
 *
 * Design invariants:
 *   - Scene types are pure data. No intersection logic, no acceleration
 *     structures. Those live in renderers.
 *   - Field semantics are conceptually universal. Each renderer reads
 *     what it cares about and ignores the rest (a wireframe renderer
 *     ignores texture_index and reflectivity; a flat-shader ignores
 *     procedural textures).
 *   - The scene never references game state: no entity IDs, no physics
 *     bodies, no gameplay flags.
 *   - The camera is a sibling type but NOT a field of `scene` — one
 *     world, potentially many views. Renderers take scene and camera
 *     separately.
 *
 * Ownership:
 *   - Texture pixels, sprite frame pixels, heightfield buffers are
 *     BORROWED — the caller retains ownership and must keep them alive
 *     while the scene references them. scene_destroy frees only the
 *     top-level arrays it grew.
 *   - Mesh vertex and index buffers passed to scene_add_mesh ARE owned
 *     by the scene and freed by scene_destroy.
 * ========================================================================= */

/* ============================== Color ==================================== */
typedef struct {
    uint8_t r, g, b;
} scene_color;

/* ============================== Texture ================================== */
typedef struct {
    uint32_t *pixels;   /* ARGB8888, NOT owned by the scene */
    int width;
    int height;
} scene_texture;

typedef enum {
    SCENE_TEX_NONE     = 0,
    SCENE_TEX_CHECKER  = 1,
    SCENE_TEX_IMAGE    = 2,
    SCENE_TEX_GRADIENT = 3,   /* albedo → albedo2 along +Y over tex_scale units */
    SCENE_TEX_NOISE    = 4,   /* value-noise lerp, tex_scale = world/cell */
    SCENE_TEX_WOOD     = 5,   /* turbulent rings in XZ, tex_scale = ring width */
    SCENE_TEX_MARBLE   = 6,   /* turbulent veins along X, tex_scale = band width */
    SCENE_TEX_CELLS    = 7,   /* Voronoi F1: smooth cell interiors */
    SCENE_TEX_CRACKS   = 8,   /* Voronoi F2-F1: cracks at cell borders */
    SCENE_TEX_STRIPES  = 9,   /* alternating bands along X */
    SCENE_TEX_DOTS     = 10,  /* polka dots in XZ grid */
    SCENE_TEX_BRICKS   = 11,  /* 2:1 staggered bricks in XZ */
    SCENE_TEX_CLOUDS   = 12,  /* soft fBm clouds */
    SCENE_TEX_SPOTS    = 13,  /* thresholded noise (leopard) */
} scene_tex_kind;

/* ============================== Material ================================= */
/* Bump: fake surface relief. The surface stays where it is (rays hit the
 * flat primitive) but lighting and reflections use a normal tilted by
 * the slope of a height pattern, so it looks bumpy without costing any
 * geometry. kind NONE (or strength 0) = off. */
typedef enum {
    SCENE_BUMP_NONE    = 0,
    SCENE_BUMP_RIPPLES = 1,   /* four moving water waves, world space;
                               * scale = longest wavelength */
} scene_bump_kind;

typedef struct {
    scene_bump_kind kind;
    float           strength;  /* typical slope of the tilt (~0.05-0.2) */
    float           scale;     /* feature size, world units */
    float           time;      /* seconds: advance it to animate (ripples) */
} scene_bump;

/* What colour the surface is where a ray hits it: a procedural pattern
 * (blending albedo and color2) or an image. kind NONE = flat albedo. */
typedef struct {
    scene_tex_kind kind;
    scene_color    color2;   /* second colour: checker tile B, gradient end, ... */
    float          scale;    /* checker: object units per tile; image: UV repeat */
    int            index;    /* SCENE_TEX_IMAGE: index into scene->textures */
} scene_tex;

typedef struct {
    scene_color    albedo;        /* base color; checker: tile A */
    scene_tex      tex;           /* colour pattern over the albedo */
    float          reflectivity;  /* 0 = matte, 1 = perfect mirror */
    int            unlit;         /* 1 = skip shading, use raw albedo */
    int            no_shadow;     /* 1 = never blocks a shadow-casting light
                                   * (see scene_light.casts_shadows); 0 = casts,
                                   * the default */
    int            portal_index;  /* -1 = not a portal; >= 0 indexes scene->portals.
                                   * When set, the surface acts as a portal:
                                   * rays are teleported via the portal's exit
                                   * frame rather than shaded/reflected. */
    mat4           world_to_obj;  /* transforms world hit-point to object space
                                   * for procedural textures. Identity = world
                                   * space (backward-compatible default). Set
                                   * per-frame to make textures follow the
                                   * primitive (e.g. a rolling marble). */
    scene_bump     bump;          /* fake relief: tilts the shading normal */
} scene_material;

scene_material scene_material_default(void);

/* ============================== Portals ==================================
 *
 * A portal is a *material modifier*: any primitive carrying a material whose
 * portal_index is set becomes a portal-shaped surface. The primitive defines
 * the entry shape (a disc, a sphere, a mesh face); the portal record defines
 * where rays come out and continue.
 *
 * Simplest kind — PORTAL_FIXED:
 *   The exit is a static frame in world space (position + outward normal).
 *   No partner primitive required; the exit can be anywhere.
 *
 * Geometry of the math (renderer-side, but recorded here so the data shape
 * makes sense): at hit, an orthonormal entry frame is built from the
 * primitive's local normal at the hit point, with a deterministic "up"
 * derived from world Y. The hit's offset within that frame, plus the
 * incoming direction expressed in it, is re-emitted from the matching exit
 * frame derived the same way from `target_normal`. The direction component
 * along the normal is flipped so "going in" becomes "going out."
 */
typedef enum {
    SCENE_PORTAL_FIXED             = 0,  /* exit is a stored world-space frame */
    SCENE_PORTAL_PAIRED_RIGID      = 1,  /* exit reads a partner primitive's pose;
                                          * preserves world-space in-plane offset
                                          * for discs (shape-matched), antipodal
                                          * correspondence for spheres */
    SCENE_PORTAL_PAIRED_PARAMETRIC = 2,  /* exit at the matching (u, v) on the
                                          * partner, normalized to [-1, 1]. Works
                                          * across mismatched shapes (disc ↔ sphere
                                          * and any future pair that defines UV) */
} scene_portal_kind;

/* Which primitive array `partner_index` refers to. Only kinds listed here
 * are portal-capable as exits. Extend the enum (and the renderer's dispatch)
 * to support more shapes (boxes, cylinders, etc.) as needed. */
typedef enum {
    SCENE_PRIM_DISC   = 0,
    SCENE_PRIM_SPHERE = 1,
} scene_primitive_kind;

typedef struct {
    scene_portal_kind kind;
    /* SCENE_PORTAL_FIXED: */
    vector target_position;   /* where rays emerge, world space */
    vector target_normal;     /* unit; exit "outward" direction */
    /* SCENE_PORTAL_PAIRED_RIGID: */
    scene_primitive_kind partner_kind;
    int                  partner_index; /* index into the array selected by
                                         * partner_kind (scene->discs or
                                         * scene->spheres). Read each hit, so
                                         * moving the partner moves the exit. */
} scene_portal;

/* ============================== Primitives =============================== */
#define SCENE_MAX_PORTAL_TRAVERSALS 4

/* Portal-traversal tag semantics (shared by scene_sphere and scene_mesh):
 *
 * Each slot in portal_disc1[] / portal_sphere1[] is 1-based so designated-
 * initializer zero-init naturally means "unused":
 *   0     = unused slot (default).
 *   N + 1 = the primitive is straddling scene->discs[N]  (portal_disc1)
 *                       or scene->spheres[N]            (portal_sphere1),
 *           which must carry a SCENE_PORTAL_PAIRED_RIGID portal whose
 *           partner is the same kind of primitive (disc->disc, sphere->
 *           sphere).
 *
 * The two arrays are independent — an object can carry both disc-portal
 * tags and sphere-portal tags, and the renderer applies all of them.
 *
 * Disc clip = front of the entry plane. Sphere clip = OUTSIDE the entry
 * sphere. Virtual copy:
 *   - Disc portal: full rigid-motion map (tangent components preserved,
 *     normal-axis flipped). Shape preserved exactly.
 *   - Sphere portal: rigid-translation approximation — the true radial-
 *     inversion + antipodal map distorts shapes, so we just translate the
 *     object so its center lands at the antipodal partner-relative point.
 *     Looks right at the surface crossing and for fully-inside/fully-
 *     outside states; not physically consistent with rays looking THROUGH
 *     the sphere portal at the virtual copy (step 5 would fix this).
 *
 * Multiple non-zero slots stack: the renderer clips the original to the
 * INTERSECTION of all tagged portals' clip regions, and emits one virtual
 * copy per tagged slot (each clipped to its own partner's clip region).
 * Slots can be filled in any order; zeros are skipped.
 *
 * Slot priority de-duplicates the "behind multiple portals" overlap. Each
 * piece of the object lives at exactly one partner — the higher-priority
 * portal's. Priority is just array index: portal_disc1[0] wins over
 * portal_disc1[1], and all disc slots win over all sphere slots. (For
 * a region that's behind both A and C, the virtual at A's partner shows
 * it; C's partner skips it.) */

typedef struct {
    vector center;
    float  radius;
    int    material;
    int    portal_disc1  [SCENE_MAX_PORTAL_TRAVERSALS];   /* see above */
    int    portal_sphere1[SCENE_MAX_PORTAL_TRAVERSALS];   /* see above */
} scene_sphere;

typedef struct {
    vector normal;
    vector point;
    int    material;
} scene_plane;

typedef struct {
    vector center;
    vector normal;
    float  radius;
    int    material;
} scene_disc;

typedef struct {
    vector center;
    vector axis;
    float  radius;
    float  half_height;
    int    material;
} scene_cylinder;

/* Finite cone. Apex is the pointy end; `axis` (unit) points from the
 * apex toward the base circle, which sits at `apex + axis * height` with
 * radius `radius`. Lateral surface only — no base cap (drop a scene_disc
 * at the base if you want a closed cone). */
typedef struct {
    vector apex;
    vector axis;
    float  height;
    float  radius;
    int    material;
} scene_cone;

/* Torus. A circle of `minor_radius` swept around the `axis` (unit) at
 * distance `major_radius` from the `center`. The swept central circle
 * lies in the plane through `center` perpendicular to `axis`. */
typedef struct {
    vector center;
    vector axis;
    float  major_radius;   /* R: distance from center to tube center */
    float  minor_radius;   /* r: tube thickness */
    int    material;
} scene_torus;

typedef struct {
    vector v0, v1, v2;
    int    material;
} scene_triangle;

/* Oriented box. `ux`, `uy`, `uz` are the world-space directions of the
 * box's local +X / +Y / +Z axes (unit vectors, mutually orthogonal); for
 * an axis-aligned box they are the world basis. `half_extents` are the
 * positive half-widths along those local axes. Build with the helpers
 * below — `scene_box_aabb` for the legacy axis-aligned case,
 * `scene_box_obb` for a rotated cube. */
typedef struct {
    vector center;
    vector half_extents;
    vector ux, uy, uz;
    int    material;
} scene_box;

static inline scene_box scene_box_aabb(vector min, vector max, int material) {
    return (scene_box){
        .center       = vector_scale(vector_add(min, max), 0.5f),
        .half_extents = vector_scale(vector_sub(max, min), 0.5f),
        .ux           = (vector){1, 0, 0},
        .uy           = (vector){0, 1, 0},
        .uz           = (vector){0, 0, 1},
        .material     = material,
    };
}

/* Build an OBB from center, positive half-extents, and Tait-Bryan XYZ
 * Euler angles (radians) — same convention as mat4_rotate_xyz and
 * scene_anim_sample. */
static inline scene_box scene_box_obb(vector center, vector half_extents,
                                       vector euler_xyz, int material) {
    mat4 R = mat4_rotate_xyz(euler_xyz);
    return (scene_box){
        .center       = center,
        .half_extents = half_extents,
        .ux           = mat4_transform_dir(R, (vector){1, 0, 0}),
        .uy           = mat4_transform_dir(R, (vector){0, 1, 0}),
        .uz           = mat4_transform_dir(R, (vector){0, 0, 1}),
        .material     = material,
    };
}

typedef struct {
    uint32_t *pixels;   /* ARGB8888, NOT owned */
    int       width;
    int       height;
} scene_frame;

typedef struct {
    vector       position;      /* center in world space */
    vector       direction;     /* facing direction (for angle selection only) */
    float        width;         /* world-space quad width */
    float        height;        /* world-space quad height */
    int          frame_count;   /* number of viewing angles */
    scene_frame *frames;        /* NOT owned */
} scene_sprite;

typedef struct {
    float   *heights;           /* rows*cols vertex heights (NOT owned) */
    uint8_t *colors;            /* (rows-1)*(cols-1)*3 RGB per cell (NOT owned) */
    float   *normals;           /* rows*cols*3 vertex normals (NOT owned) */
    int      rows, cols;
    float    world_width;
    float    world_depth;
    float    origin_x, origin_z;
    float    max_height;
    int      material;          /* scene material index, or -1 for raw cell colors */
} scene_heightfield;

/* ============================== Meshes ===================================
 *
 * Forward-looking. Not yet consumed by the raytracer; included so game
 * code and future renderers can start building against the type.
 * Vertex and index buffers ARE owned by the scene.
 */
typedef struct {
    vector position;
    vector normal;
    float  u, v;
} scene_vertex;

typedef struct {
    scene_vertex *vertices;
    int           vertex_count;
    uint32_t     *indices;        /* 3 per triangle */
    int           index_count;
    int           material_index;
    /* Bounding sphere for O(1) ray-mesh reject. Populated by the OBJ
     * loader; call scene_mesh_compute_bounds after any post-load vertex
     * transformation to keep them in sync. A radius of 0 means "no
     * bounds known" and renderers must iterate all triangles. */
    vector        bounds_center;
    float         bounds_radius;
    /* Opaque renderer-built acceleration cache (BVH on CPU). Owned by
     * the scene — freed by scene_destroy / scene_clear. Renderers are
     * responsible for building + interpreting the bytes; scene code just
     * allocates and frees. accel == NULL means "no accel, fall back to
     * linear triangle scan." */
    void         *accel;
    int           accel_count;    /* renderer-defined units (e.g. BVH nodes) */
    /* Skin index into scene->skins, or -1 for a rigid mesh (default). A
     * skinned mesh has its `vertices` rewritten each frame by
     * scene_apply_skinning from the skin's preserved rest pose. */
    int           skin_index;
    /* Portal-traversal tags — same encoding as scene_sphere. See the
     * comment block above scene_sphere. Disc and sphere arrays are
     * independent; both apply if non-zero. */
    int           portal_disc1  [SCENE_MAX_PORTAL_TRAVERSALS];
    int           portal_sphere1[SCENE_MAX_PORTAL_TRAVERSALS];
} scene_mesh;

/* Recompute bounds_center / bounds_radius from the current vertex positions.
 * Safe to call on an empty mesh (sets radius = 0). */
void scene_mesh_compute_bounds(scene_mesh *mesh);

/* ============================== Skinning =================================
 *
 * A skin deforms a single mesh's vertices each frame as a weighted blend
 * of "bone" transforms. Bones are scene_nodes — the existing animation
 * runtime drives them as usual (animation tracks → scene_node.transform).
 *
 * Coexists with rigid animation: meshes with skin_index >= 0 are
 * deformed by scene_apply_skinning; meshes with skin_index < 0 follow
 * the existing rigid path (mesh attached to a node, world transform
 * applied at intersect time).
 *
 * Output convention: scene_apply_skinning writes vertex positions in
 * MESH-LOCAL space (relative to the owning_node_index). The renderer
 * then applies the owning node's world transform exactly once via the
 * existing rigid path, so the mesh tracks any animation on the owning
 * node (e.g., translating the whole character) without special-case
 * handling. The cost is one mat4 inverse per skin per frame. */
#define SCENE_SKIN_INFLUENCES_PER_VERTEX 4

typedef struct {
    int  bone_node_index;   /* into scene->nodes */
    mat4 bind_inv;          /* ufbx_skin_cluster.geometry_to_bone, the bone's
                             * bind-pose-relative transform from mesh geometry
                             * into bone-local space. Per-frame skin matrix:
                             *   owning_inv * node_world[bone] * bind_inv. */
} scene_skin_bone;

typedef struct {
    int32_t bone[SCENE_SKIN_INFLUENCES_PER_VERTEX];   /* index into skin->bones; -1 = unused slot */
    float   weight[SCENE_SKIN_INFLUENCES_PER_VERTEX]; /* renormalized to sum ~1 */
} scene_skin_vertex;

typedef struct {
    scene_skin_bone   *bones;             /* owned */
    int                bone_count;
    scene_skin_vertex *influences;        /* owned, length == vertex_count */
    int                vertex_count;      /* matches scene_mesh.vertex_count */
    vector            *rest_positions;    /* owned, mesh-local rest pose */
    vector            *rest_normals;      /* owned, mesh-local rest pose */
    int                owning_node_index; /* node that carries the skinned mesh */
} scene_skin;

/* ============================== Lights =================================== */
typedef struct {
    vector direction;      /* towards the light (unit) */
    float  intensity;
    int    casts_shadows;  /* 1 = a surface lit by it first checks the path
                            * towards it (one shadow ray per shaded point)
                            * and loses this light's n·l term if anything
                            * blocks it. 0 (default) = plain n·l, no rays,
                            * exactly the pre-shadow behaviour.
                            * Both backends (CPU, OpenGL). */
} scene_light;

/* ============================ Black holes ================================
 *
 * A point mass that bends light (gravitational lensing). Consumed only by
 * the curved-ray tracer in libs/raytrace; the straight-ray path ignores
 * black holes entirely (zero cost when blackhole_count == 0). Units are
 * geometric (G = c = 1): `mass` is the geometric mass M, and the event
 * horizon (Schwarzschild) radius is r_s = 2M — a photon whose integrated
 * path crosses r_s is captured. See libs/raytrace/geodesic.h for the
 * null-geodesic force law that turns this into ray curvature. */
typedef struct {
    vector center;
    float  mass;   /* geometric mass M; horizon radius r_s = 2*mass */
} scene_blackhole;

/* ============================== Nodes ====================================
 *
 * A node is a transform in space, optionally carrying a mesh. Nodes form
 * a tree via parent_index — a node's world transform is the product of
 * its local transform and all ancestor transforms. This is the hook for
 * skeletal-style rigid animation: upper arm is parented to shoulder,
 * forearm to upper arm, etc. The animator rewrites local transforms each
 * frame; renderers resolve world transforms when intersecting meshes.
 *
 * A mesh_index of -1 denotes a transform-only "joint" node.
 * A parent_index of -1 denotes a root (no parent). Parents must appear
 * before their children in scene->nodes so a single forward pass can
 * resolve world transforms.
 */
typedef struct {
    vector position;
    vector rotation;   /* Euler XYZ, radians */
    vector scale;      /* (1,1,1) for no scaling */
} scene_transform;

scene_transform scene_transform_identity(void);

typedef struct {
    char            name[64];     /* loader-provided identifier; "" if unset */
    scene_transform transform;    /* local, relative to parent */
    int             mesh_index;   /* into scene->meshes, or -1 */
    int             parent_index; /* into scene->nodes, or -1 for root */
} scene_node;

/* ============================== Animation ================================
 *
 * An animation is a bundle of per-node transform tracks sampled over time.
 * Format-agnostic: populated today by the FBX loader, potentially glTF or
 * hand-authored keyframes later. Purely data — sampling lives in
 * scene_anim_sample, which writes into scene_node.transform. Renderers see
 * only the resolved node transforms and remain animation-unaware.
 *
 * Each track targets one node and one of its 9 transform channels
 * (pos.x/y/z, rot.x/y/z, scale.x/y/z). Keys are (time_seconds, value) with
 * linear interpolation between them — sufficient for rigid animation;
 * cubic curves can be added later without breaking callers.
 *
 * Ownership: keys arrays and tracks arrays are owned by the scene and
 * freed by scene_destroy / scene_clear.
 */
typedef enum {
    SCENE_ANIM_POS_X = 0, SCENE_ANIM_POS_Y, SCENE_ANIM_POS_Z,
    SCENE_ANIM_ROT_X,     SCENE_ANIM_ROT_Y, SCENE_ANIM_ROT_Z,
    SCENE_ANIM_SCL_X,     SCENE_ANIM_SCL_Y, SCENE_ANIM_SCL_Z,
    SCENE_ANIM_CHANNEL_COUNT
} scene_anim_channel;

typedef struct {
    float time;     /* seconds from clip start */
    float value;
} scene_anim_key;

typedef struct {
    int                 node_index;    /* into scene->nodes */
    scene_anim_channel  channel;
    scene_anim_key     *keys;          /* owned by the scene */
    int                 key_count;
} scene_anim_track;

typedef struct {
    char              name[64];        /* e.g. "Walk", "Idle" */
    float             duration;        /* seconds; 0 = still pose */
    scene_anim_track *tracks;          /* owned by the scene */
    int               track_count;
} scene_animation;

/* scene_anim_sample is declared below, after the `scene` type. */

/* ============================== Camera ===================================
 *
 * Camera lives in the scene lib (it's a graphics concept) but is NOT a
 * field of `scene` — one world can be viewed by many cameras. Renderers
 * take a scene* and a camera* as separate parameters.
 *
 * scene_camera_place / scene_camera_create recompute right/up from
 * forward + world-up. Callers that set forward directly should call
 * scene_camera_refresh to re-derive the orthonormal basis.
 */
typedef struct {
    vector origin;
    vector forward;
    vector right;
    vector up;
} scene_camera;

scene_camera *scene_camera_create(vector position, vector direction);
void          scene_camera_place(scene_camera *cam, vector position, vector direction);
/* Like scene_camera_place, but "up" comes from up_hint instead of world
 * +Y: for a camera standing on a sphere, or any frame that isn't level
 * with the world. up_hint needn't be unit or perpendicular to direction;
 * the camera's up is the part of it perpendicular to direction. When it is
 * (nearly) parallel to direction, any perpendicular up is chosen. */
void          scene_camera_place_up(scene_camera *cam, vector position,
                                    vector direction, vector up_hint);
void          scene_camera_destroy(scene_camera *cam);
void          scene_camera_get_basis(const scene_camera *cam,
                                     vector *origin, vector *forward,
                                     vector *right, vector *up);

/* ============================== Scene ==================================== */
typedef struct {
    scene_sphere      *spheres;      int sphere_count,      sphere_capacity;
    scene_plane       *planes;       int plane_count,       plane_capacity;
    scene_disc        *discs;        int disc_count,        disc_capacity;
    scene_cylinder    *cylinders;    int cylinder_count,    cylinder_capacity;
    scene_cone        *cones;        int cone_count,         cone_capacity;
    scene_torus       *toruses;      int torus_count,        torus_capacity;
    scene_triangle    *triangles;    int triangle_count,    triangle_capacity;
    scene_box         *boxes;        int box_count,         box_capacity;
    scene_sprite      *sprites;      int sprite_count,      sprite_capacity;
    scene_heightfield *heightfields; int heightfield_count, heightfield_capacity;
    scene_light       *lights;       int light_count,       light_capacity;
    scene_blackhole   *blackholes;   int blackhole_count,   blackhole_capacity;
    scene_material    *materials;    int material_count,    material_capacity;
    scene_portal      *portals;      int portal_count,      portal_capacity;
    scene_texture     *textures;     int texture_count,     texture_capacity;
    scene_mesh        *meshes;       int mesh_count,        mesh_capacity;
    scene_skin        *skins;        int skin_count,        skin_capacity;
    scene_node        *nodes;        int node_count,        node_capacity;
    scene_animation   *animations;   int animation_count,   animation_capacity;
    scene_color        background;       /* solid fallback when no texture */
    int                background_tex_index;  /* index into textures[], -1 = none */
    float              ambient;
} scene;

/* Lifecycle */
scene *scene_create(void);
void   scene_destroy(scene *s);
void   scene_clear(scene *s);

/* Mutation.
 *
 * Every scene_add_* returns the index of the added item on success, or
 * -1 on allocation failure. Callers that don't need the index may ignore
 * the return value.
 *
 * scene_add_mesh takes ownership of mesh.vertices and mesh.indices
 * (freed by scene_destroy). All other add functions copy by value; the
 * caller retains ownership of pointer fields (texture pixels, sprite
 * frames, heightfield buffers).
 */
int scene_add_sphere(scene *s, scene_sphere sphere);
int scene_add_plane(scene *s, scene_plane plane);
int scene_add_disc(scene *s, scene_disc disc);
int scene_add_cylinder(scene *s, scene_cylinder cylinder);
int scene_add_cone(scene *s, scene_cone cone);
int scene_add_torus(scene *s, scene_torus torus);
int scene_add_triangle(scene *s, scene_triangle triangle);
int scene_add_box(scene *s, scene_box box);
int scene_add_sprite(scene *s, scene_sprite sprite);
int scene_add_heightfield(scene *s, const scene_heightfield *hf);
int scene_add_light(scene *s, scene_light light);
int scene_add_blackhole(scene *s, scene_blackhole blackhole);
int scene_add_material(scene *s, scene_material material);
int scene_add_portal(scene *s, scene_portal portal);
int scene_add_texture(scene *s, scene_texture texture);

/* Load a PNG/JPG/etc. from disk into ARGB8888 pixels. The returned
 * scene_texture owns its `pixels` buffer — callers must release it
 * with scene_texture_free after the scene that references it has
 * been destroyed. Pixel layout matches the renderer's expectation:
 * A in bits 24-31, R in 16-23, G in 8-15, B in 0-7.
 * Returns 0 on success, -1 on failure (file missing, decode error). */
int  scene_texture_load(const char *path, scene_texture *out);
void scene_texture_free(scene_texture *t);
int scene_add_mesh(scene *s, scene_mesh mesh);
/* Append a skin record. Takes ownership of all owned buffers (bones,
 * influences, rest_positions, rest_normals) — they are freed by
 * scene_destroy / scene_clear. */
int scene_add_skin(scene *s, scene_skin skin);
int scene_add_node(scene *s, scene_node node);

/* Returns the index of the first node whose name matches `name`, or -1
 * if none. Case-sensitive, exact match. Use after importing a rig to
 * resolve incoming animation tracks from a separate FBX. */
int scene_find_node_by_name(const scene *s, const char *name);

/* Appends an animation. Takes ownership of `anim.tracks` (and each
 * track's keys array) — freed by scene_destroy / scene_clear. */
int scene_add_animation(scene *s, scene_animation anim);

/* Sample `anim` at time `t` (seconds), writing into the local transforms
 * of the nodes each track targets. If loop != 0, wraps via fmodf(t,
 * duration); otherwise clamps to [0, duration]. Nodes and channels not
 * covered by a track are left untouched — callers should seed node
 * transforms to a neutral pose before sampling if desired. */
void scene_anim_sample(scene *s, const scene_animation *anim,
                       float t, int loop);

/* One forward sweep over scene->nodes, writing each node's world-space
 * 4x4 transform (parent_world * T * R * S) into out_world[i]. Requires
 * parents to precede children — true for nodes added by scene_add_fbx
 * and any caller that follows the same convention.
 *
 * out_world must point at a buffer of at least s->node_count entries.
 * Properly composes rotations as matrices, so chains rotating around
 * mixed axes are exact (unlike summing Euler angles channel-wise). */
void scene_resolve_world_transforms(const scene *s, mat4 *out_world);

/* For every mesh whose skin_index >= 0, deforms mesh->vertices[] from
 * the skin's preserved rest pose using the resolved world transforms in
 * `node_world` (typically produced by scene_resolve_world_transforms).
 * Output positions / normals are in MESH-LOCAL space — the owning node's
 * world transform is applied later by the renderer as for rigid meshes.
 * Updates each touched mesh's bounds_center / bounds_radius. No-op for
 * scenes without any skinned meshes. */
void scene_apply_skinning(scene *s, const mat4 *node_world);

void scene_set_ambient(scene *s, float ambient);

/* Set background: solid color and optionally an equirectangular texture
 * loaded into scene->textures[]. Pass tex_index = -1 for solid color only. */
void scene_set_background(scene *s, scene_color color, int tex_index);

#endif /* SCENE_H */
