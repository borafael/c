#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#ifdef RT_HAVE_OPENGL_BACKEND

#include "renderer.h"
#include "sphere.h"
#include "plane.h"
#include "disc.h"
#include "cylinder.h"
#include "cone.h"
#include "torus.h"
#include "triangle.h"
#include "box.h"
#include "sprite.h"
#include "heightfield.h"
#include "mesh.h"
#include "scene_accel.h"
#include "cpu/bvh.h"   /* rt_bvh_node — shared BVH node format across backends */
#include "cpu/scene_bvh.h"
#include "matrix.h"

#define GL_GLEXT_PROTOTYPES 1
/* gl_compat.h pulls in GL/gl.h + GL/glext.h. On Linux it adds nothing (the
 * prototypes above resolve against libGL at link time); on Windows it
 * aliases every post-1.1 entry point used below to a pointer loaded by
 * gl_compat_init(), since opengl32.dll only exports GL 1.1. */
#include "gl_compat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* -- Shader source ---------------------------------------------------- */

static const char *RAYTRACE_SHADER_SOURCE =
"#version 430\n"
"layout(local_size_x = 16, local_size_y = 16) in;\n"
"layout(rgba8,   binding = 0) uniform writeonly image2D       outputImage;\n"
"/* G-buffer images. The host only binds these and sets u_have_gbuf=1\n"
" * when a caller actually wants the data; otherwise the shader skips\n"
" * the writes (the bindings are still legal — an unbound image just\n"
" * makes imageStore a no-op). */\n"
"layout(r32ui,   binding = 1) uniform writeonly uimage2D      gObjectId;\n"
"layout(r32f,    binding = 2) uniform writeonly image2D       gDepth;\n"
"layout(rgba32f, binding = 3) uniform writeonly image2D       gNormal;\n"
"\n"
"uniform int   u_have_gbuf;\n"
"uniform int   u_row_begin;\n"   /* band [u_row_begin, u_row_end) */
"uniform int   u_row_end;\n"
"uniform vec3  u_cam_origin;\n"
"uniform vec3  u_cam_forward;\n"
"uniform vec3  u_cam_right;\n"
"uniform vec3  u_cam_up;\n"
"uniform float u_fov;\n"
"uniform float u_ambient;\n"
"uniform vec3  u_bg_color;\n"
"uniform int   u_bg_tex_index;\n"
"uniform int   u_sphere_count;\n"
"uniform int   u_plane_count;\n"
"uniform int   u_disc_count;\n"
"uniform int   u_cylinder_count;\n"
"uniform int   u_cone_count;\n"
"uniform int   u_torus_count;\n"
"uniform int   u_triangle_count;\n"
"uniform int   u_box_count;\n"
"uniform int   u_sprite_count;\n"
"uniform int   u_heightfield_count;\n"
"uniform int   u_light_count;\n"
"uniform int   u_mesh_count;\n"
"uniform int   u_material_count;\n"
"uniform int   u_sbvh_count;      /* scene BVH prims; 0 = linear scan */\n"
"uniform int   u_sbvh_node_base;  /* first scene BVH node in bvh_nodes[] */\n"
"uniform int   u_sbvh_ref_base;   /* first leaf ref in hf_data[] */\n"
"/* Black holes ride in a plain uniform array rather than an SSBO: the\n"
" * shader already uses 16 storage blocks (the common\n"
" * GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS), and a handful of point masses\n"
" * is tiny. xyz = center, w = geometric mass M (horizon r_s = 2M). Must\n"
" * match RT_GL_MAX_BLACKHOLES on the host. */\n"
"const int RT_MAX_BLACKHOLES = 16;\n"
"uniform int   u_blackhole_count;\n"
"uniform vec4  u_blackholes[RT_MAX_BLACKHOLES];\n"
"\n"
"struct Sphere  { vec4 center_radius; ivec4 mat; };\n"
"struct Plane    { vec4 point; vec4 normal; ivec4 mat; };\n"
"struct Disc     { vec4 center_radius; vec4 normal; ivec4 mat; };\n"
"struct Cylinder { vec4 center_hh; vec4 axis_radius; ivec4 mat; };\n"
"/* Finite cone: apex_h.xyz = apex, apex_h.w = height; axis_r.xyz = unit\n"
" * axis from apex toward base, axis_r.w = base radius. */\n"
"struct Cone     { vec4 apex_h; vec4 axis_r; ivec4 mat; };\n"
"/* Torus: center_R.xyz = center, center_R.w = major radius;\n"
" * axis_r.xyz = unit axis (normal to the swept plane), axis_r.w = minor\n"
" * radius. */\n"
"struct Torus    { vec4 center_R; vec4 axis_r; ivec4 mat; };\n"
"/* Triangle: positions in v0..v2.xyz, per-vertex u in v0..v2.w, vertex\n"
" * normals in n0..n2.xyz, per-vertex v in n0..n2.w. mat.x = material\n"
" * index, mat.y = 1 if per-vertex normals/uvs are valid (mesh tris),\n"
" * 0 to use face normal + planar UV (scene tris). */\n"
"struct Triangle {\n"
"    vec4  v0; vec4 v1; vec4 v2;\n"
"    vec4  n0; vec4 n1; vec4 n2;\n"
"    ivec4 mat;\n"
"};\n"
"/* Oriented box: center / half_extents / orthonormal basis (ux,uy,uz)\n"
" * matching scene_box. ux/uy/uz are world-space directions of the\n"
" * box's local axes; for an AABB they are (1,0,0)/(0,1,0)/(0,0,1). */\n"
"struct Box      { vec4 center; vec4 he; vec4 ux; vec4 uy; vec4 uz; ivec4 mat; };\n"
"struct Sprite   { vec4 position_w; vec4 direction_h; ivec4 frame_info; };\n"
"struct Light    { vec4 direction_intensity; ivec4 flags; };  /* flags.x = casts_shadows */\n"
"/* Per-mesh descriptor for BVH traversal. Triangles for each mesh live in\n"
" * the triangle SSBO at [tri_start, tri_start+tri_count). Leaf tri_start\n"
" * is LOCAL to the mesh; the absolute index is mesh.tri_start +\n"
" * leaf.tri_start + k.\n"
" *\n"
" * world_inv (rows wi0..wi3) is the per-mesh world-from-local inverse:\n"
" * the shader transforms ro/rd into mesh-local space before BVH\n"
" * traversal, then maps the resulting normal back to world via the\n"
" * inverse-transpose rule. wi3 is always (0,0,0,1) — affine. */\n"
"struct Mesh     {\n"
"    vec4  bounds;\n"
"    ivec4 info;\n"
"    vec4  wi0; vec4 wi1; vec4 wi2; vec4 wi3;\n"
"};\n"
"struct BvhNode  { vec4 aabb_min; vec4 aabb_max; ivec4 info; };\n"
"                                                /* info: (tri_start_local,\n"
"                                                          tri_count,\n"
"                                                          second_child_offset, _) */\n"
"struct Material {\n"
"    vec4  albedo;      /* tile A / base color; .w = bump time */\n"
"    vec4  albedo2;     /* tile B (checker); .w = bump kind */\n"
"    ivec4 kind;        /* .x = scene_tex_kind, .y = tex_index, .z = unlit, .w = no_shadow */\n"
"    vec4  scale;       /* .x = tex_scale, .y = reflectivity, .z = bump strength, .w = bump scale */\n"
"    mat4  world_to_obj; /* identity = world-space texturing */\n"
"};\n"
"struct Texture { ivec4 size; };  /* .x = real_w, .y = real_h */\n"
"struct Heightfield {\n"
"    vec4  origin_world;   /* origin_x, origin_z, world_w, world_d */\n"
"    vec4  grid;           /* rows, cols, max_h, 0 */\n"
"    ivec4 offsets;        /* heights_off, normals_off, colors_off, material_idx (-1 = raw colors) */\n"
"};\n"
"\n"
"layout(std430, binding = 1)  readonly buffer SphereBuf   { Sphere   spheres[];    };\n"
"layout(std430, binding = 2)  readonly buffer PlaneBuf    { Plane    planes[];     };\n"
"layout(std430, binding = 3)  readonly buffer DiscBuf     { Disc     discs[];      };\n"
"layout(std430, binding = 4)  readonly buffer CylBuf      { Cylinder cylinders[];  };\n"
"layout(std430, binding = 5)  readonly buffer TriBuf      { Triangle triangles[];  };\n"
"layout(std430, binding = 6)  readonly buffer BoxBuf      { Box      boxes[];      };\n"
"layout(std430, binding = 7)  readonly buffer SpriteBuf   { Sprite   sprites[];    };\n"
"layout(std430, binding = 8)  readonly buffer LightBuf    { Light    lights[];     };\n"
"layout(std430, binding = 9)  readonly buffer HfBuf       { Heightfield heightfields[]; };\n"
"/* Heights, normals, and colors are concatenated into one buffer to keep us\n"
" * under GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS (commonly 16). Heights and\n"
" * normals are floats reinterpreted via uintBitsToFloat; colors are uint\n"
" * channels (0..255). offsets.x/y/z point into this single buffer. */\n"
"layout(std430, binding = 10) readonly buffer HfDataBuf   { uint hf_data[]; };\n"
"layout(std430, binding = 13) readonly buffer MatBuf      { Material materials[];  };\n"
"layout(std430, binding = 14) readonly buffer TexBuf      { Texture  textures[];   };\n"
"layout(std430, binding = 15) readonly buffer MeshBuf     { Mesh     meshes[];     };\n"
"layout(std430, binding = 16) readonly buffer BvhBuf      { BvhNode  bvh_nodes[];  };\n"
"layout(std430, binding = 17) readonly buffer ConeBuf     { Cone     cones[];      };\n"
"layout(std430, binding = 18) readonly buffer TorusBuf    { Torus    toruses[];    };\n"
"\n"
"/* Sampler for sprite frames: all frames packed into one texture array */\n"
"uniform sampler2DArray u_sprite_atlas;\n"
"/* Sampler for image textures: one layer per material image texture */\n"
"uniform sampler2DArray u_tex_atlas;\n"
"\n"
"/* ---- Ray-primitive intersections ------------------------------------- */\n"
"\n"
"float isect_sphere(vec3 ro, vec3 rd, Sphere s) {\n"
"    vec3 oc = ro - s.center_radius.xyz;\n"
"    float r = s.center_radius.w;\n"
"    float b = 2.0 * dot(oc, rd);\n"
"    float c = dot(oc, oc) - r * r;\n"
"    float disc = b * b - 4.0 * c;\n"
"    if (disc < 0.0) return -1.0;\n"
"    float sq = sqrt(disc);\n"
"    float t0 = (-b - sq) * 0.5;\n"
"    if (t0 > 0.0) return t0;\n"
"    float t1 = (-b + sq) * 0.5;\n"
"    return (t1 > 0.0) ? t1 : -1.0;\n"
"}\n"
"\n"
"float isect_plane(vec3 ro, vec3 rd, Plane p) {\n"
"    float denom = dot(rd, p.normal.xyz);\n"
"    if (abs(denom) < 1e-6) return -1.0;\n"
"    float t = dot(p.point.xyz - ro, p.normal.xyz) / denom;\n"
"    return (t > 0.0) ? t : -1.0;\n"
"}\n"
"\n"
"float isect_disc(vec3 ro, vec3 rd, Disc d) {\n"
"    float denom = dot(rd, d.normal.xyz);\n"
"    if (abs(denom) < 1e-6) return -1.0;\n"
"    float t = dot(d.center_radius.xyz - ro, d.normal.xyz) / denom;\n"
"    if (t <= 0.0) return -1.0;\n"
"    vec3 hp = ro + rd * t;\n"
"    vec3 diff = hp - d.center_radius.xyz;\n"
"    if (dot(diff, diff) > d.center_radius.w * d.center_radius.w) return -1.0;\n"
"    return t;\n"
"}\n"
"\n"
"float isect_cylinder(vec3 ro, vec3 rd, Cylinder c, out vec3 hp_out) {\n"
"    vec3  center = c.center_hh.xyz;\n"
"    float hh     = c.center_hh.w;\n"
"    vec3  axis   = c.axis_radius.xyz;\n"
"    float radius = c.axis_radius.w;\n"
"    vec3 oc = ro - center;\n"
"    float rd_dot_a = dot(rd, axis);\n"
"    float oc_dot_a = dot(oc, axis);\n"
"    vec3 rd_perp = rd - axis * rd_dot_a;\n"
"    vec3 oc_perp = oc - axis * oc_dot_a;\n"
"    float a = dot(rd_perp, rd_perp);\n"
"    float b = 2.0 * dot(oc_perp, rd_perp);\n"
"    float cc = dot(oc_perp, oc_perp) - radius * radius;\n"
"    float disc = b * b - 4.0 * a * cc;\n"
"    if (disc < 0.0) return -1.0;\n"
"    float sq = sqrt(disc);\n"
"    float t0 = (-b - sq) / (2.0 * a);\n"
"    float t1 = (-b + sq) / (2.0 * a);\n"
"    for (int i = 0; i < 2; i++) {\n"
"        float t = (i == 0) ? t0 : t1;\n"
"        if (t < 0.0) continue;\n"
"        float h = oc_dot_a + t * rd_dot_a;\n"
"        if (h >= -hh && h <= hh) { hp_out = ro + rd * t; return t; }\n"
"    }\n"
"    return -1.0;\n"
"}\n"
"\n"
"vec3 normal_cylinder(vec3 hp, Cylinder c) {\n"
"    vec3 diff = hp - c.center_hh.xyz;\n"
"    float proj = dot(diff, c.axis_radius.xyz);\n"
"    vec3 on_axis = c.center_hh.xyz + c.axis_radius.xyz * proj;\n"
"    return normalize(hp - on_axis);\n"
"}\n"
"\n"
"/* Finite cone (lateral surface). Implicit equation\n"
" *   ((P-apex).axis)^2 = cosa2 * |P-apex|^2,\n"
" * with cosa2 = h^2 / (h^2 + r^2). Same algebra as the CPU path. */\n"
"float isect_cone(vec3 ro, vec3 rd, Cone c, out vec3 hp_out) {\n"
"    vec3  apex   = c.apex_h.xyz;\n"
"    float height = c.apex_h.w;\n"
"    vec3  axis   = c.axis_r.xyz;\n"
"    float radius = c.axis_r.w;\n"
"    float h2     = height * height;\n"
"    float r2     = radius * radius;\n"
"    float cosa2  = h2 / (h2 + r2);\n"
"    vec3  oa     = ro - apex;\n"
"    float k1     = dot(oa, axis);\n"
"    float k2     = dot(rd, axis);\n"
"    float a = k2*k2 - cosa2 * dot(rd, rd);\n"
"    float b = 2.0 * (k1*k2 - cosa2 * dot(rd, oa));\n"
"    float cc = k1*k1 - cosa2 * dot(oa, oa);\n"
"    if (abs(a) < 1e-8) return -1.0;\n"
"    float disc = b*b - 4.0*a*cc;\n"
"    if (disc < 0.0) return -1.0;\n"
"    float sq = sqrt(disc);\n"
"    float t0 = (-b - sq) / (2.0 * a);\n"
"    float t1 = (-b + sq) / (2.0 * a);\n"
"    if (t0 > t1) { float tmp = t0; t0 = t1; t1 = tmp; }\n"
"    for (int i = 0; i < 2; i++) {\n"
"        float t = (i == 0) ? t0 : t1;\n"
"        if (t < 0.0) continue;\n"
"        float proj = k1 + t * k2;\n"
"        if (proj >= 0.0 && proj <= height) { hp_out = ro + rd * t; return t; }\n"
"    }\n"
"    return -1.0;\n"
"}\n"
"\n"
"vec3 normal_cone(vec3 hp, Cone c) {\n"
"    vec3  apex   = c.apex_h.xyz;\n"
"    float height = c.apex_h.w;\n"
"    vec3  axis   = c.axis_r.xyz;\n"
"    float radius = c.axis_r.w;\n"
"    float cosa2  = (height*height) / (height*height + radius*radius);\n"
"    vec3  cp     = hp - apex;\n"
"    return normalize(cp * cosa2 - axis * dot(cp, axis));\n"
"}\n"
"\n"
"/* Signed-distance function for a torus given by center, axis, R, r. */\n"
"float torus_sdf(vec3 P, vec3 center, vec3 A, float R, float r) {\n"
"    vec3 cp = P - center;\n"
"    float ay = dot(cp, A);\n"
"    vec3  perp = cp - A * ay;\n"
"    float ax = length(perp);\n"
"    return length(vec2(ax - R, ay)) - r;\n"
"}\n"
"\n"
"/* Sphere-traced torus intersection. Replaces the closed-form quartic\n"
"   because the polynomial coefficients span ~7 orders of magnitude when\n"
"   the camera is tens of units from a small torus, and float-only Ferrari\n"
"   on consumer GPU drivers cannot resolve the roots reliably (visible as\n"
"   a noisy speckle on the surface). The CPU torus uses the closed-form in\n"
"   double precision and stays clean. */\n"
"float isect_torus(vec3 ro, vec3 rd, Torus tor) {\n"
"    float R = tor.center_R.w;\n"
"    float r = tor.axis_r.w;\n"
"    vec3  C = tor.center_R.xyz;\n"
"    vec3  A = tor.axis_r.xyz;\n"
"    /* Bound the search by the torus' bounding sphere so we skip empty\n"
"       space cheaply. The torus fits inside a sphere of radius R+r. */\n"
"    vec3  oc = ro - C;\n"
"    float bd = dot(oc, rd);\n"
"    float disc = bd*bd - dot(oc, oc) + (R + r)*(R + r);\n"
"    if (disc < 0.0) return -1.0;\n"
"    float sq = sqrt(disc);\n"
"    float t_in  = max(-bd - sq, 1e-4);\n"
"    float t_out = -bd + sq;\n"
"    if (t_out <= 1e-4) return -1.0;\n"
"\n"
"    float ts = t_in;\n"
"    for (int i = 0; i < 96; i++) {\n"
"        vec3  P  = ro + rd * ts;\n"
"        float d  = torus_sdf(P, C, A, R, r);\n"
"        float eps = 1e-4 * max(1.0, ts);\n"
"        if (d < eps) return ts;\n"
"        ts += max(d, eps);\n"
"        if (ts > t_out) return -1.0;\n"
"    }\n"
"    return -1.0;\n"
"}\n"
"\n"
"vec3 normal_torus(vec3 hp, Torus t) {\n"
"    vec3 cp = hp - t.center_R.xyz;\n"
"    vec3 A  = t.axis_r.xyz;\n"
"    float ax = dot(cp, A);\n"
"    vec3 perp = cp - A * ax;\n"
"    float plen = length(perp);\n"
"    if (plen < 1e-8) return normalize(A);\n"
"    vec3 closest = t.center_R.xyz + perp * (t.center_R.w / plen);\n"
"    return normalize(hp - closest);\n"
"}\n"
"\n"
"float isect_triangle_bary(vec3 ro, vec3 rd, Triangle tri,\n"
"                           out float bu, out float bv) {\n"
"    vec3 e1 = tri.v1.xyz - tri.v0.xyz;\n"
"    vec3 e2 = tri.v2.xyz - tri.v0.xyz;\n"
"    vec3 pvec = cross(rd, e2);\n"
"    float det = dot(e1, pvec);\n"
"    if (abs(det) < 1e-6) return -1.0;\n"
"    float inv_det = 1.0 / det;\n"
"    vec3 tvec = ro - tri.v0.xyz;\n"
"    float u = dot(tvec, pvec) * inv_det;\n"
"    if (u < 0.0 || u > 1.0) return -1.0;\n"
"    vec3 qvec = cross(tvec, e1);\n"
"    float v = dot(rd, qvec) * inv_det;\n"
"    if (v < 0.0 || u + v > 1.0) return -1.0;\n"
"    float t = dot(e2, qvec) * inv_det;\n"
"    if (t <= 0.0) return -1.0;\n"
"    bu = u; bv = v;\n"
"    return t;\n"
"}\n"
"\n"
"float isect_triangle(vec3 ro, vec3 rd, Triangle tri) {\n"
"    float bu, bv;\n"
"    return isect_triangle_bary(ro, rd, tri, bu, bv);\n"
"}\n"
"\n"
"vec3 normal_triangle(Triangle tri) {\n"
"    return normalize(cross(tri.v1.xyz - tri.v0.xyz, tri.v2.xyz - tri.v0.xyz));\n"
"}\n"
"\n"
"/* Per-mesh affine transforms (row-major mat4 stored as 4 vec4 rows). */\n"
"vec3 mesh_xform_point(Mesh m, vec3 p) {\n"
"    return vec3(dot(m.wi0.xyz, p) + m.wi0.w,\n"
"                dot(m.wi1.xyz, p) + m.wi1.w,\n"
"                dot(m.wi2.xyz, p) + m.wi2.w);\n"
"}\n"
"vec3 mesh_xform_dir(Mesh m, vec3 d) {\n"
"    return vec3(dot(m.wi0.xyz, d), dot(m.wi1.xyz, d), dot(m.wi2.xyz, d));\n"
"}\n"
"/* Local-space normal back to world: transpose(world_inv_3x3) * n. */\n"
"vec3 mesh_xform_normal(Mesh m, vec3 n) {\n"
"    return vec3(m.wi0.x*n.x + m.wi1.x*n.y + m.wi2.x*n.z,\n"
"                m.wi0.y*n.x + m.wi1.y*n.y + m.wi2.y*n.z,\n"
"                m.wi0.z*n.x + m.wi1.z*n.y + m.wi2.z*n.z);\n"
"}\n"
"\n"
"/* Project the ray into the box's local frame and run a slab test\n"
" * against (-he, +he). Writes the world hit point and the local-space\n"
" * hit point (used by normal_box / uv_box_face). t is preserved across\n"
" * the rigid basis change, so it can be returned directly. */\n"
"float isect_box(vec3 ro, vec3 rd, Box b, out vec3 hp_out, out vec3 lhp_out) {\n"
"    vec3 od = ro - b.center.xyz;\n"
"    vec3 lo = vec3(dot(od, b.ux.xyz), dot(od, b.uy.xyz), dot(od, b.uz.xyz));\n"
"    vec3 ld = vec3(dot(rd, b.ux.xyz), dot(rd, b.uy.xyz), dot(rd, b.uz.xyz));\n"
"    vec3 h  = b.he.xyz;\n"
"    float tmin = -1e30;\n"
"    float tmax =  1e30;\n"
"    for (int i = 0; i < 3; i++) {\n"
"        if (abs(ld[i]) > 1e-6) {\n"
"            float t0 = (-h[i] - lo[i]) / ld[i];\n"
"            float t1 = ( h[i] - lo[i]) / ld[i];\n"
"            if (t0 > t1) { float tmp = t0; t0 = t1; t1 = tmp; }\n"
"            if (t0 > tmin) tmin = t0;\n"
"            if (t1 < tmax) tmax = t1;\n"
"        } else if (lo[i] < -h[i] || lo[i] > h[i]) return -1.0;\n"
"    }\n"
"    if (tmin > tmax) return -1.0;\n"
"    float t = (tmin > 0.0) ? tmin : tmax;\n"
"    if (t <= 0.0) return -1.0;\n"
"    hp_out  = ro + rd * t;\n"
"    lhp_out = lo + ld * t;\n"
"    return t;\n"
"}\n"
"\n"
"vec3 normal_box(vec3 lhp, Box b) {\n"
"    vec3 h = b.he.xyz;\n"
"    float dx = h.x - abs(lhp.x);\n"
"    float dy = h.y - abs(lhp.y);\n"
"    float dz = h.z - abs(lhp.z);\n"
"    if (dx <= dy && dx <= dz) return b.ux.xyz * (lhp.x >= 0.0 ? 1.0 : -1.0);\n"
"    if (dy <= dz)             return b.uy.xyz * (lhp.y >= 0.0 ? 1.0 : -1.0);\n"
"    return b.uz.xyz * (lhp.z >= 0.0 ? 1.0 : -1.0);\n"
"}\n"
"\n"
"/* Sprite: billboard facing camera, axis-aligned-up. */\n"
"float isect_sprite(vec3 ro, vec3 rd, Sprite s,\n"
"                   out vec3 hp_out, out vec3 right_out,\n"
"                   out vec3 up_out, out vec3 normal_out) {\n"
"    vec3 to_cam = u_cam_origin - s.position_w.xyz;\n"
"    vec3 n = normalize(to_cam);\n"
"    float denom = dot(rd, n);\n"
"    if (abs(denom) < 1e-6) return -1.0;\n"
"    float t = dot(s.position_w.xyz - ro, n) / denom;\n"
"    if (t < 0.0) return -1.0;\n"
"    vec3 world_up = vec3(0.0, 1.0, 0.0);\n"
"    vec3 r = cross(n, world_up);\n"
"    if (length(r) < 1e-3) r = cross(n, vec3(0.0, 0.0, 1.0));\n"
"    r = normalize(r);\n"
"    vec3 u = cross(r, n);\n"
"    vec3 hp = ro + rd * t;\n"
"    vec3 diff = hp - s.position_w.xyz;\n"
"    float lx = dot(diff, r);\n"
"    float ly = dot(diff, u);\n"
"    float hw = s.position_w.w * 0.5;\n"
"    float hh = s.direction_h.w * 0.5;\n"
"    if (lx < -hw || lx > hw || ly < -hh || ly > hh) return -1.0;\n"
"    hp_out = hp;\n"
"    right_out = r;\n"
"    up_out = u;\n"
"    normal_out = n;\n"
"    return t;\n"
"}\n"
"\n"
"int sprite_select_frame(Sprite s) {\n"
"    int fc = s.frame_info.x;\n"
"    if (fc <= 1) return 0;\n"
"    vec3 to_cam = u_cam_origin - s.position_w.xyz;\n"
"    if (length(to_cam.xz) < 1e-4) return 0;\n"
"    float a = atan(to_cam.x, to_cam.z) - atan(s.direction_h.x, s.direction_h.z);\n"
"    const float TAU = 6.28318530718;\n"
"    a = mod(a + TAU, TAU);\n"
"    float sector = TAU / float(fc);\n"
"    int idx = int(floor(a / sector + 0.5)) % fc;\n"
"    return idx;\n"
"}\n"
"\n"
"vec4 sprite_sample(Sprite s, vec3 hp, vec3 r, vec3 u, int frame) {\n"
"    vec3 diff = hp - s.position_w.xyz;\n"
"    float lx = dot(diff, r);\n"
"    float ly = dot(diff, u);\n"
"    float tu = (lx / s.position_w.w) + 0.5;\n"
"    float tv = 0.5 - (ly / s.direction_h.w);\n"
"    int layer = s.frame_info.y + frame;\n"
"    /* texture() with sampler2DArray does bilinear; we want nearest to\n"
"     * match CPU sampling. Use textureLod with integer coords. */\n"
"    ivec2 sz = ivec2(s.frame_info.z, s.frame_info.w);\n"
"    int px = clamp(int(tu * float(sz.x)), 0, sz.x - 1);\n"
"    int py = clamp(int(tv * float(sz.y)), 0, sz.y - 1);\n"
"    return texelFetch(u_sprite_atlas, ivec3(px, py, layer), 0);\n"
"}\n"
"\n"
"/* Heightfield: AABB + DDA grid traversal with triangulated cells */\n"
"int hf_aabb_test(Heightfield hf, vec3 ro, vec3 rd, out float t_enter, out float t_exit) {\n"
"    float xmin = hf.origin_world.x;\n"
"    float xmax = hf.origin_world.x + hf.origin_world.z;\n"
"    float ymin = 0.0;\n"
"    float ymax = hf.grid.z;\n"
"    float zmin = hf.origin_world.y;\n"
"    float zmax = hf.origin_world.y + hf.origin_world.w;\n"
"    float tmin = -1e30;\n"
"    float tmax =  1e30;\n"
"    float mn[3] = float[3](xmin, ymin, zmin);\n"
"    float mx[3] = float[3](xmax, ymax, zmax);\n"
"    for (int i = 0; i < 3; i++) {\n"
"        float rdi = rd[i];\n"
"        float roi = ro[i];\n"
"        if (abs(rdi) > 1e-6) {\n"
"            float t0 = (mn[i] - roi) / rdi;\n"
"            float t1 = (mx[i] - roi) / rdi;\n"
"            if (t0 > t1) { float tmp = t0; t0 = t1; t1 = tmp; }\n"
"            if (t0 > tmin) tmin = t0;\n"
"            if (t1 < tmax) tmax = t1;\n"
"        } else if (roi < mn[i] || roi > mx[i]) return 0;\n"
"    }\n"
"    if (tmin > tmax) return 0;\n"
"    if (tmax < 0.0) return 0;\n"
"    t_enter = max(tmin, 0.0);\n"
"    t_exit  = tmax;\n"
"    return 1;\n"
"}\n"
"\n"
"vec3 hf_vertex_pos(Heightfield hf, int r, int c) {\n"
"    int rows = int(hf.grid.x);\n"
"    int cols = int(hf.grid.y);\n"
"    float cw = hf.origin_world.z / float(cols - 1);\n"
"    float cd = hf.origin_world.w / float(rows - 1);\n"
"    float h = uintBitsToFloat(hf_data[hf.offsets.x + r * cols + c]);\n"
"    return vec3(hf.origin_world.x + float(c) * cw, h, hf.origin_world.y + float(r) * cd);\n"
"}\n"
"\n"
"vec3 hf_vertex_normal(Heightfield hf, int r, int c) {\n"
"    int cols = int(hf.grid.y);\n"
"    int base = hf.offsets.y + (r * cols + c) * 3;\n"
"    return vec3(uintBitsToFloat(hf_data[base]),\n"
"                uintBitsToFloat(hf_data[base + 1]),\n"
"                uintBitsToFloat(hf_data[base + 2]));\n"
"}\n"
"\n"
"float hf_tri(vec3 ro, vec3 rd, vec3 v0, vec3 v1, vec3 v2, out float uu, out float vv) {\n"
"    vec3 e1 = v1 - v0;\n"
"    vec3 e2 = v2 - v0;\n"
"    vec3 pvec = cross(rd, e2);\n"
"    float det = dot(e1, pvec);\n"
"    if (abs(det) < 1e-6) return -1.0;\n"
"    float inv_det = 1.0 / det;\n"
"    vec3 tvec = ro - v0;\n"
"    float u = dot(tvec, pvec) * inv_det;\n"
"    if (u < 0.0 || u > 1.0) return -1.0;\n"
"    vec3 qvec = cross(tvec, e1);\n"
"    float v = dot(rd, qvec) * inv_det;\n"
"    if (v < 0.0 || u + v > 1.0) return -1.0;\n"
"    float t = dot(e2, qvec) * inv_det;\n"
"    if (t < 0.0) return -1.0;\n"
"    uu = u; vv = v;\n"
"    return t;\n"
"}\n"
"\n"
"int isect_heightfield(Heightfield hf, vec3 ro, vec3 rd,\n"
"                      out float best_t, out vec3 best_n,\n"
"                      out int best_cr, out int best_cc) {\n"
"    float te, tx;\n"
"    if (hf_aabb_test(hf, ro, rd, te, tx) == 0) return 0;\n"
"    int rows = int(hf.grid.x);\n"
"    int cols = int(hf.grid.y);\n"
"    int cells_x = cols - 1;\n"
"    int cells_z = rows - 1;\n"
"    float cw = hf.origin_world.z / float(cells_x);\n"
"    float cd = hf.origin_world.w / float(cells_z);\n"
"    float eps = 1e-4;\n"
"    vec3 entry = ro + rd * (te + eps);\n"
"    float gx = (entry.x - hf.origin_world.x) / cw;\n"
"    float gz = (entry.z - hf.origin_world.y) / cd;\n"
"    int cx = int(floor(gx));\n"
"    int cz = int(floor(gz));\n"
"    cx = clamp(cx, 0, cells_x - 1);\n"
"    cz = clamp(cz, 0, cells_z - 1);\n"
"    int step_x = (rd.x >= 0.0) ? 1 : -1;\n"
"    int step_z = (rd.z >= 0.0) ? 1 : -1;\n"
"    float t_delta_x = (abs(rd.x) > 1e-6) ? abs(cw / rd.x) : 1e30;\n"
"    float t_delta_z = (abs(rd.z) > 1e-6) ? abs(cd / rd.z) : 1e30;\n"
"    float next_xb = hf.origin_world.x + float((rd.x >= 0.0) ? (cx + 1) : cx) * cw;\n"
"    float next_zb = hf.origin_world.y + float((rd.z >= 0.0) ? (cz + 1) : cz) * cd;\n"
"    float t_max_x = (abs(rd.x) > 1e-6) ? (next_xb - ro.x) / rd.x : 1e30;\n"
"    float t_max_z = (abs(rd.z) > 1e-6) ? (next_zb - ro.z) / rd.z : 1e30;\n"
"    best_t = 1e30;\n"
"    best_n = vec3(0.0, 1.0, 0.0);\n"
"    best_cr = -1; best_cc = -1;\n"
"    int max_steps = cells_x + cells_z + 2;\n"
"    for (int step = 0; step < max_steps; step++) {\n"
"        if (cx < 0 || cx >= cells_x || cz < 0 || cz >= cells_z) break;\n"
"        vec3 v00 = hf_vertex_pos(hf, cz,     cx);\n"
"        vec3 v10 = hf_vertex_pos(hf, cz + 1, cx);\n"
"        vec3 v01 = hf_vertex_pos(hf, cz,     cx + 1);\n"
"        vec3 v11 = hf_vertex_pos(hf, cz + 1, cx + 1);\n"
"        vec3 n00 = hf_vertex_normal(hf, cz,     cx);\n"
"        vec3 n10 = hf_vertex_normal(hf, cz + 1, cx);\n"
"        vec3 n01 = hf_vertex_normal(hf, cz,     cx + 1);\n"
"        vec3 n11 = hf_vertex_normal(hf, cz + 1, cx + 1);\n"
"        float u, v;\n"
"        float t = hf_tri(ro, rd, v00, v10, v01, u, v);\n"
"        if (t > 0.0 && t < best_t) {\n"
"            float w = 1.0 - u - v;\n"
"            best_t = t;\n"
"            best_n = normalize(w * n00 + u * n10 + v * n01);\n"
"            best_cr = cz; best_cc = cx;\n"
"        }\n"
"        t = hf_tri(ro, rd, v10, v11, v01, u, v);\n"
"        if (t > 0.0 && t < best_t) {\n"
"            float w = 1.0 - u - v;\n"
"            best_t = t;\n"
"            best_n = normalize(w * n10 + u * n11 + v * n01);\n"
"            best_cr = cz; best_cc = cx;\n"
"        }\n"
"        if (best_t < 1e30 && best_t <= min(t_max_x, t_max_z) + eps) break;\n"
"        if (t_max_x < t_max_z) { cx += step_x; t_max_x += t_delta_x; }\n"
"        else                   { cz += step_z; t_max_z += t_delta_z; }\n"
"    }\n"
"    return (best_t < 1e30) ? 1 : 0;\n"
"}\n"
"\n"
"/* ---- UV computation per primitive type ------------------------------ */\n"
"\n"
"const float RT_PI = 3.14159265358979323846;\n"
"\n"
"void rt_tangent_basis(vec3 n, out vec3 t, out vec3 b) {\n"
"    vec3 up = (abs(n.y) < 0.999) ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);\n"
"    t = normalize(cross(up, n));\n"
"    b = cross(n, t);\n"
"}\n"
"\n"
"vec2 uv_sphere(vec3 hp, vec3 center) {\n"
"    vec3 n = normalize(hp - center);\n"
"    return vec2(atan(n.z, n.x) / (2.0 * RT_PI) + 0.5,\n"
"                acos(clamp(n.y, -1.0, 1.0)) / RT_PI);\n"
"}\n"
"\n"
"vec2 uv_planar(vec3 hp, vec3 anchor, vec3 normal) {\n"
"    vec3 t, b;\n"
"    rt_tangent_basis(normal, t, b);\n"
"    vec3 d = hp - anchor;\n"
"    return vec2(dot(d, t), dot(d, b));\n"
"}\n"
"\n"
"vec2 uv_cyl(vec3 hp, Cylinder c) {\n"
"    vec3 axis = normalize(c.axis_radius.xyz);\n"
"    vec3 ohp = hp - c.center_hh.xyz;\n"
"    float h = dot(ohp, axis);\n"
"    vec3 radial = ohp - axis * h;\n"
"    vec3 ta, tb;\n"
"    rt_tangent_basis(axis, ta, tb);\n"
"    return vec2(atan(dot(radial, tb), dot(radial, ta)) / (2.0 * RT_PI) + 0.5,\n"
"                (h + c.center_hh.w) / (2.0 * c.center_hh.w));\n"
"}\n"
"\n"
"vec2 uv_cone(vec3 hp, Cone c) {\n"
"    vec3  apex   = c.apex_h.xyz;\n"
"    float height = c.apex_h.w;\n"
"    vec3  axis   = c.axis_r.xyz;\n"
"    vec3 cp = hp - apex;\n"
"    float h = dot(cp, axis);\n"
"    vec3 radial = cp - axis * h;\n"
"    vec3 ta, tb;\n"
"    rt_tangent_basis(axis, ta, tb);\n"
"    return vec2(atan(dot(radial, tb), dot(radial, ta)) / (2.0 * RT_PI) + 0.5,\n"
"                (height > 0.0) ? (h / height) : 0.0);\n"
"}\n"
"\n"
"vec2 uv_torus(vec3 hp, Torus t) {\n"
"    vec3 cp = hp - t.center_R.xyz;\n"
"    vec3 A  = t.axis_r.xyz;\n"
"    float ax = dot(cp, A);\n"
"    vec3 radial = cp - A * ax;\n"
"    vec3 ta, tb;\n"
"    rt_tangent_basis(A, ta, tb);\n"
"    float x = dot(radial, ta);\n"
"    float z = dot(radial, tb);\n"
"    float radial_len = sqrt(x*x + z*z);\n"
"    return vec2(atan(z, x) / (2.0 * RT_PI) + 0.5,\n"
"                atan(ax, radial_len - t.center_R.w) / (2.0 * RT_PI) + 0.5);\n"
"}\n"
"\n"
"vec2 uv_box_face(vec3 lhp, Box b) {\n"
"    vec3 h = b.he.xyz;\n"
"    float dx = h.x - abs(lhp.x);\n"
"    float dy = h.y - abs(lhp.y);\n"
"    float dz = h.z - abs(lhp.z);\n"
"    if (dx <= dy && dx <= dz)      return vec2(lhp.z, lhp.y);\n"
"    else if (dy <= dz)             return vec2(lhp.x, lhp.z);\n"
"    else                           return vec2(lhp.x, lhp.y);\n"
"}\n"
"\n"
"/* ---- Procedural noise (matches libs/raytrace/cpu/render_chunk.c) ---- */\n"
"\n"
"uint noise_hash(int x, int y, int z) {\n"
"    uint n = (uint(x) * 73856093u)\n"
"           ^ (uint(y) * 19349663u)\n"
"           ^ (uint(z) * 83492791u);\n"
"    n = n * 2654435761u;\n"
"    n = n ^ (n >> 13);\n"
"    n = n * 2654435761u;\n"
"    return n;\n"
"}\n"
"\n"
"float noise_rand(int x, int y, int z) {\n"
"    return float(noise_hash(x, y, z) & 0xFFFFFFu) / 16777216.0;\n"
"}\n"
"\n"
"float noise_smooth(float t) { return t * t * (3.0 - 2.0 * t); }\n"
"float noise_lerp(float a, float b, float t) { return a + (b - a) * t; }\n"
"float noise_smoothstep(float e0, float e1, float x) {\n"
"    float t = clamp((x - e0) / (e1 - e0), 0.0, 1.0);\n"
"    return t * t * (3.0 - 2.0 * t);\n"
"}\n"
"\n"
"float noise3d(vec3 p) {\n"
"    int ix = int(floor(p.x));\n"
"    int iy = int(floor(p.y));\n"
"    int iz = int(floor(p.z));\n"
"    float fx = p.x - float(ix);\n"
"    float fy = p.y - float(iy);\n"
"    float fz = p.z - float(iz);\n"
"    float u = noise_smooth(fx);\n"
"    float v = noise_smooth(fy);\n"
"    float w = noise_smooth(fz);\n"
"    float n000 = noise_rand(ix,     iy,     iz);\n"
"    float n100 = noise_rand(ix + 1, iy,     iz);\n"
"    float n010 = noise_rand(ix,     iy + 1, iz);\n"
"    float n110 = noise_rand(ix + 1, iy + 1, iz);\n"
"    float n001 = noise_rand(ix,     iy,     iz + 1);\n"
"    float n101 = noise_rand(ix + 1, iy,     iz + 1);\n"
"    float n011 = noise_rand(ix,     iy + 1, iz + 1);\n"
"    float n111 = noise_rand(ix + 1, iy + 1, iz + 1);\n"
"    float nx00 = noise_lerp(n000, n100, u);\n"
"    float nx10 = noise_lerp(n010, n110, u);\n"
"    float nx01 = noise_lerp(n001, n101, u);\n"
"    float nx11 = noise_lerp(n011, n111, u);\n"
"    float nxy0 = noise_lerp(nx00, nx10, v);\n"
"    float nxy1 = noise_lerp(nx01, nx11, v);\n"
"    return noise_lerp(nxy0, nxy1, w);\n"
"}\n"
"\n"
"void voronoi3d(vec3 p, out float f1_out, out float f2_out) {\n"
"    ivec3 base = ivec3(int(floor(p.x)), int(floor(p.y)), int(floor(p.z)));\n"
"    float f1 = 1e20;\n"
"    float f2 = 1e20;\n"
"    for (int dz = -1; dz <= 1; dz++) {\n"
"    for (int dy = -1; dy <= 1; dy++) {\n"
"    for (int dx = -1; dx <= 1; dx++) {\n"
"        int cx = base.x + dx;\n"
"        int cy = base.y + dy;\n"
"        int cz = base.z + dz;\n"
"        float ox = float(cx) + noise_rand(cx,        cy,        cz);\n"
"        float oy = float(cy) + noise_rand(cx + 1013, cy + 1013, cz + 1013);\n"
"        float oz = float(cz) + noise_rand(cx + 2027, cy + 2027, cz + 2027);\n"
"        float rx = ox - p.x;\n"
"        float ry = oy - p.y;\n"
"        float rz = oz - p.z;\n"
"        float d  = sqrt(rx*rx + ry*ry + rz*rz);\n"
"        if (d < f1)      { f2 = f1; f1 = d; }\n"
"        else if (d < f2) { f2 = d; }\n"
"    }}}\n"
"    f1_out = f1;\n"
"    f2_out = f2;\n"
"}\n"
"\n"
"float turbulence(vec3 p, int octaves) {\n"
"    float total = 0.0;\n"
"    float amp = 1.0;\n"
"    float sum = 0.0;\n"
"    for (int i = 0; i < octaves; i++) {\n"
"        float f = float(1 << i);\n"
"        total += amp * noise3d(p * f);\n"
"        sum += amp;\n"
"        amp *= 0.5;\n"
"    }\n"
"    return total / sum;\n"
"}\n"
"\n"
"vec3 color_lerp(vec3 a, vec3 b, float t) {\n"
"    t = clamp(t, 0.0, 1.0);\n"
"    return a + (b - a) * t;\n"
"}\n"
"\n"
"/* ---- Material sampling ---------------------------------------------- */\n"
"\n"
"vec3 material_sample(int midx, vec3 p, vec2 uv) {\n"
"    Material m = materials[midx];\n"
"    p = (m.world_to_obj * vec4(p, 1.0)).xyz;\n"
"    if (m.kind.x == 1) {\n"
"        float s = (m.scale.x > 0.0) ? m.scale.x : 1.0;\n"
"        const float eps = 1e-4;\n"
"        int ix = int(floor(p.x / s + eps));\n"
"        int iy = int(floor(p.y / s + eps));\n"
"        int iz = int(floor(p.z / s + eps));\n"
"        return ((ix + iy + iz) & 1) != 0 ? m.albedo2.rgb : m.albedo.rgb;\n"
"    }\n"
"    if (m.kind.x == 2 && m.kind.y >= 0) {\n"
"        int tidx = m.kind.y;\n"
"        Texture tx = textures[tidx];\n"
"        float s = (m.scale.x > 0.0) ? m.scale.x : 1.0;\n"
"        float uu = uv.x / s; uu = uu - floor(uu);\n"
"        float vv = uv.y / s; vv = vv - floor(vv);\n"
"        int sx = tx.size.x, sy = tx.size.y;\n"
"        int px = clamp(int(uu * float(sx)), 0, sx - 1);\n"
"        int py = clamp(int(vv * float(sy)), 0, sy - 1);\n"
"        return texelFetch(u_tex_atlas, ivec3(px, py, tidx), 0).rgb;\n"
"    }\n"
"    if (m.kind.x == 3) {\n"
"        float s = (m.scale.x > 0.0) ? m.scale.x : 1.0;\n"
"        return color_lerp(m.albedo.rgb, m.albedo2.rgb, p.y / s);\n"
"    }\n"
"    if (m.kind.x == 4) {\n"
"        float s = (m.scale.x > 0.0) ? m.scale.x : 1.0;\n"
"        float t = noise3d(p / s);\n"
"        return color_lerp(m.albedo.rgb, m.albedo2.rgb, t);\n"
"    }\n"
"    if (m.kind.x == 5) {\n"
"        float s = (m.scale.x > 0.0) ? m.scale.x : 1.0;\n"
"        float turb = turbulence(p * 0.5, 4) * 0.8;\n"
"        float r = length(vec2(p.x, p.z)) / s;\n"
"        float rings = 0.5 + 0.5 * sin((r + turb) * 6.2831853);\n"
"        float t = rings * rings;\n"
"        return color_lerp(m.albedo.rgb, m.albedo2.rgb, t);\n"
"    }\n"
"    if (m.kind.x == 6) {\n"
"        float s = (m.scale.x > 0.0) ? m.scale.x : 1.0;\n"
"        float turb = turbulence(p, 5) * 5.0;\n"
"        float t = 0.5 + 0.5 * sin(p.x / s + turb);\n"
"        t = t * t * t * t;\n"
"        return color_lerp(m.albedo.rgb, m.albedo2.rgb, t);\n"
"    }\n"
"    if (m.kind.x == 7) {\n"
"        float s = (m.scale.x > 0.0) ? m.scale.x : 1.0;\n"
"        float f1; float f2; voronoi3d(p / s, f1, f2);\n"
"        return color_lerp(m.albedo.rgb, m.albedo2.rgb, f1);\n"
"    }\n"
"    if (m.kind.x == 8) {\n"
"        float s = (m.scale.x > 0.0) ? m.scale.x : 1.0;\n"
"        float f1; float f2; voronoi3d(p / s, f1, f2);\n"
"        float edge = f2 - f1;\n"
"        float e = clamp(edge / 0.12, 0.0, 1.0);\n"
"        float t = 1.0 - e * e * (3.0 - 2.0 * e);\n"
"        return color_lerp(m.albedo.rgb, m.albedo2.rgb, t);\n"
"    }\n"
"    if (m.kind.x == 9) {\n"
"        float s = (m.scale.x > 0.0) ? m.scale.x : 1.0;\n"
"        int ix = int(floor(p.x / s + 1e-4));\n"
"        float t = ((ix & 1) != 0) ? 1.0 : 0.0;\n"
"        return color_lerp(m.albedo.rgb, m.albedo2.rgb, t);\n"
"    }\n"
"    if (m.kind.x == 10) {\n"
"        float s = (m.scale.x > 0.0) ? m.scale.x : 1.0;\n"
"        float ux = p.x / s; float uz = p.z / s;\n"
"        float lx = ux - floor(ux) - 0.5;\n"
"        float lz = uz - floor(uz) - 0.5;\n"
"        float d = sqrt(lx * lx + lz * lz);\n"
"        float t = 1.0 - noise_smoothstep(0.26, 0.30, d);\n"
"        return color_lerp(m.albedo.rgb, m.albedo2.rgb, t);\n"
"    }\n"
"    if (m.kind.x == 11) {\n"
"        float s = (m.scale.x > 0.0) ? m.scale.x : 1.0;\n"
"        float bz = p.z / s;\n"
"        int row = int(floor(bz));\n"
"        float offset = ((row & 1) != 0) ? 0.5 : 0.0;\n"
"        float bx = p.x / (2.0 * s) + offset;\n"
"        float lx = bx - floor(bx);\n"
"        float lz = bz - floor(bz);\n"
"        float mortar = 0.04;\n"
"        bool in_mortar = (lx < mortar) || (lx > 1.0 - mortar)\n"
"                      || (lz < mortar) || (lz > 1.0 - mortar);\n"
"        float t = in_mortar ? 1.0 : 0.0;\n"
"        return color_lerp(m.albedo.rgb, m.albedo2.rgb, t);\n"
"    }\n"
"    if (m.kind.x == 12) {\n"
"        float s = (m.scale.x > 0.0) ? m.scale.x : 1.0;\n"
"        float t = turbulence(p / s, 4);\n"
"        t = noise_smoothstep(0.40, 0.70, t);\n"
"        return color_lerp(m.albedo.rgb, m.albedo2.rgb, t);\n"
"    }\n"
"    if (m.kind.x == 13) {\n"
"        float s = (m.scale.x > 0.0) ? m.scale.x : 1.0;\n"
"        float n = noise3d(p / s);\n"
"        float t = noise_smoothstep(0.55, 0.60, n);\n"
"        return color_lerp(m.albedo.rgb, m.albedo2.rgb, t);\n"
"    }\n"
"    return m.albedo.rgb;\n"
"}\n"
"\n"
"/* ---- Closest-hit + bounce loop -------------------------------------- */\n"
"\n"
"/* G-buffer object-id kinds (must match cpu/render_chunk.c). */\n"
"const uint RT_OBJ_KIND_SPHERE      = 1u;\n"
"const uint RT_OBJ_KIND_PLANE       = 2u;\n"
"const uint RT_OBJ_KIND_DISC        = 3u;\n"
"const uint RT_OBJ_KIND_CYLINDER    = 4u;\n"
"const uint RT_OBJ_KIND_TRIANGLE    = 5u;\n"
"const uint RT_OBJ_KIND_MESH        = 6u;\n"
"const uint RT_OBJ_KIND_BOX         = 7u;\n"
"const uint RT_OBJ_KIND_SPRITE      = 8u;\n"
"const uint RT_OBJ_KIND_HEIGHTFIELD = 9u;\n"
"const uint RT_OBJ_KIND_CONE        = 10u;\n"
"const uint RT_OBJ_KIND_TORUS       = 11u;\n"
"\n"
"struct HitInfo {\n"
"    bool  hit;\n"
"    bool  unlit;\n"
"    bool  no_shadow;   /* material.no_shadow: doesn't block shadow rays */\n"
"    int   material;    /* materials[] index, -1 = none (bumps need it) */\n"
"    vec3  point;\n"
"    vec3  normal;\n"
"    vec3  albedo;\n"
"    float reflectivity;\n"
"    float distance;\n"
"    uint  object_id;\n"
"};\n"
"\n"
"HitInfo hit_none() {\n"
"    HitInfo h;\n"
"    h.hit = false;\n"
"    h.unlit = false;\n"
"    h.no_shadow = false;\n"
"    h.material = -1;\n"
"    h.no_shadow = false;\n"
"    h.material = -1;\n"
"    h.point = vec3(0.0);\n"
"    h.normal = vec3(0.0);\n"
"    h.albedo = vec3(0.0);\n"
"    h.reflectivity = 0.0;\n"
"    h.distance = 0.0;\n"
"    h.object_id = 0u;\n"
"    return h;\n"
"}\n"
"\n"
"/* Exact-t ties go to the primitive the old one-loop-per-kind scan visited\n"
" * first: kind rank (sphere, plane, disc, cylinder, cone, torus, triangle,\n"
" * mesh, box, sprite, heightfield), then index. (t, key) is a strict total\n"
" * order, so the result is the same whatever order primitives are tested\n"
" * in — which lets the scene BVH below visit them spatially and still\n"
" * match the linear scan pixel for pixel (same rule as cpu/render_chunk.c). */\n"
"const uint RT_NO_KEY = 0xFFFFFFFFu;\n"
"uint hit_key(uint rank, int i) { return (rank << 24) | (uint(i) & 0x00FFFFFFu); }\n"
"bool hit_better(float t, uint key, float ct, uint ck) {\n"
"    return t > 0.0 && (t < ct || (t == ct && key < ck));\n"
"}\n"
"\n"
"void try_sphere(int i, vec3 ro, vec3 rd, inout float ct, inout uint ck, inout HitInfo h) {\n"
"    float t = isect_sphere(ro, rd, spheres[i]);\n"
"    uint key = hit_key(0u, i);\n"
"    if (!hit_better(t, key, ct, ck)) return;\n"
"    ct = t; ck = key;\n"
"    vec3 hp = ro + rd * t;\n"
"    h.point  = hp;\n"
"    h.normal = normalize(hp - spheres[i].center_radius.xyz);\n"
"    vec2 uv  = uv_sphere(hp, spheres[i].center_radius.xyz);\n"
"    int midx = spheres[i].mat.x;\n"
"    h.albedo = material_sample(midx, hp, uv);\n"
"    h.reflectivity = materials[midx].scale.y;\n"
"    h.unlit = (materials[midx].kind.z != 0);\n"
"    h.no_shadow = (materials[midx].kind.w != 0);\n"
"    h.material = midx;\n"
"    h.hit = true;\n"
"    h.distance = t;\n"
"    h.object_id = (RT_OBJ_KIND_SPHERE << 24) | (uint(i) & 0x00FFFFFFu);\n"
"}\n"
"void try_plane(int i, vec3 ro, vec3 rd, inout float ct, inout uint ck, inout HitInfo h) {\n"
"    float t = isect_plane(ro, rd, planes[i]);\n"
"    uint key = hit_key(1u, i);\n"
"    if (!hit_better(t, key, ct, ck)) return;\n"
"    ct = t; ck = key;\n"
"    vec3 hp = ro + rd * t;\n"
"    h.point  = hp;\n"
"    h.normal = planes[i].normal.xyz;\n"
"    vec2 uv  = uv_planar(hp, planes[i].point.xyz, h.normal);\n"
"    int midx = planes[i].mat.x;\n"
"    h.albedo = material_sample(midx, hp, uv);\n"
"    h.reflectivity = materials[midx].scale.y;\n"
"    h.unlit = (materials[midx].kind.z != 0);\n"
"    h.no_shadow = (materials[midx].kind.w != 0);\n"
"    h.material = midx;\n"
"    h.hit = true;\n"
"    h.distance = t;\n"
"    h.object_id = (RT_OBJ_KIND_PLANE << 24) | (uint(i) & 0x00FFFFFFu);\n"
"}\n"
"void try_disc(int i, vec3 ro, vec3 rd, inout float ct, inout uint ck, inout HitInfo h) {\n"
"    float t = isect_disc(ro, rd, discs[i]);\n"
"    uint key = hit_key(2u, i);\n"
"    if (!hit_better(t, key, ct, ck)) return;\n"
"    ct = t; ck = key;\n"
"    vec3 hp = ro + rd * t;\n"
"    h.point  = hp;\n"
"    h.normal = discs[i].normal.xyz;\n"
"    /* Discs are double-sided: flip to face the camera. */\n"
"    if (dot(h.normal, rd) > 0.0) h.normal = -h.normal;\n"
"    vec2 uv  = uv_planar(hp, discs[i].center_radius.xyz, h.normal);\n"
"    int midx = discs[i].mat.x;\n"
"    h.albedo = material_sample(midx, hp, uv);\n"
"    h.reflectivity = materials[midx].scale.y;\n"
"    h.unlit = (materials[midx].kind.z != 0);\n"
"    h.no_shadow = (materials[midx].kind.w != 0);\n"
"    h.material = midx;\n"
"    h.hit = true;\n"
"    h.distance = t;\n"
"    h.object_id = (RT_OBJ_KIND_DISC << 24) | (uint(i) & 0x00FFFFFFu);\n"
"}\n"
"void try_cylinder(int i, vec3 ro, vec3 rd, inout float ct, inout uint ck, inout HitInfo h) {\n"
"    vec3 hp;\n"
"    float t = isect_cylinder(ro, rd, cylinders[i], hp);\n"
"    uint key = hit_key(3u, i);\n"
"    if (!hit_better(t, key, ct, ck)) return;\n"
"    ct = t; ck = key;\n"
"    h.point  = hp;\n"
"    h.normal = normal_cylinder(hp, cylinders[i]);\n"
"    vec2 uv  = uv_cyl(hp, cylinders[i]);\n"
"    int midx = cylinders[i].mat.x;\n"
"    h.albedo = material_sample(midx, hp, uv);\n"
"    h.reflectivity = materials[midx].scale.y;\n"
"    h.unlit = (materials[midx].kind.z != 0);\n"
"    h.no_shadow = (materials[midx].kind.w != 0);\n"
"    h.material = midx;\n"
"    h.hit = true;\n"
"    h.distance = t;\n"
"    h.object_id = (RT_OBJ_KIND_CYLINDER << 24) | (uint(i) & 0x00FFFFFFu);\n"
"}\n"
"void try_cone(int i, vec3 ro, vec3 rd, inout float ct, inout uint ck, inout HitInfo h) {\n"
"    vec3 hp;\n"
"    float t = isect_cone(ro, rd, cones[i], hp);\n"
"    uint key = hit_key(4u, i);\n"
"    if (!hit_better(t, key, ct, ck)) return;\n"
"    ct = t; ck = key;\n"
"    h.point  = hp;\n"
"    h.normal = normal_cone(hp, cones[i]);\n"
"    vec2 uv  = uv_cone(hp, cones[i]);\n"
"    int midx = cones[i].mat.x;\n"
"    h.albedo = material_sample(midx, hp, uv);\n"
"    h.reflectivity = materials[midx].scale.y;\n"
"    h.unlit = (materials[midx].kind.z != 0);\n"
"    h.no_shadow = (materials[midx].kind.w != 0);\n"
"    h.material = midx;\n"
"    h.hit = true;\n"
"    h.distance = t;\n"
"    h.object_id = (RT_OBJ_KIND_CONE << 24) | (uint(i) & 0x00FFFFFFu);\n"
"}\n"
"void try_torus(int i, vec3 ro, vec3 rd, inout float ct, inout uint ck, inout HitInfo h) {\n"
"    float t = isect_torus(ro, rd, toruses[i]);\n"
"    uint key = hit_key(5u, i);\n"
"    if (!hit_better(t, key, ct, ck)) return;\n"
"    ct = t; ck = key;\n"
"    vec3 hp = ro + rd * t;\n"
"    h.point  = hp;\n"
"    h.normal = normal_torus(hp, toruses[i]);\n"
"    vec2 uv  = uv_torus(hp, toruses[i]);\n"
"    int midx = toruses[i].mat.x;\n"
"    h.albedo = material_sample(midx, hp, uv);\n"
"    h.reflectivity = materials[midx].scale.y;\n"
"    h.unlit = (materials[midx].kind.z != 0);\n"
"    h.no_shadow = (materials[midx].kind.w != 0);\n"
"    h.material = midx;\n"
"    h.hit = true;\n"
"    h.distance = t;\n"
"    h.object_id = (RT_OBJ_KIND_TORUS << 24) | (uint(i) & 0x00FFFFFFu);\n"
"}\n"
"void try_triangle(int i, vec3 ro, vec3 rd, inout float ct, inout uint ck, inout HitInfo h) {\n"
"    float t = isect_triangle(ro, rd, triangles[i]);\n"
"    uint key = hit_key(6u, i);\n"
"    if (!hit_better(t, key, ct, ck)) return;\n"
"    ct = t; ck = key;\n"
"    vec3 hp = ro + rd * t;\n"
"    h.point  = hp;\n"
"    h.normal = normal_triangle(triangles[i]);\n"
"    /* Scene triangles are double-sided: flip to face the camera. */\n"
"    if (dot(h.normal, rd) > 0.0) h.normal = -h.normal;\n"
"    vec2 uv  = uv_planar(hp, triangles[i].v0.xyz, h.normal);\n"
"    int midx = triangles[i].mat.x;\n"
"    h.albedo = material_sample(midx, hp, uv);\n"
"    h.reflectivity = materials[midx].scale.y;\n"
"    h.unlit = (materials[midx].kind.z != 0);\n"
"    h.no_shadow = (materials[midx].kind.w != 0);\n"
"    h.material = midx;\n"
"    h.hit = true;\n"
"    h.distance = t;\n"
"    h.object_id = (RT_OBJ_KIND_TRIANGLE << 24) | (uint(i) & 0x00FFFFFFu);\n"
"}\n"
"void try_box(int i, vec3 ro, vec3 rd, inout float ct, inout uint ck, inout HitInfo h) {\n"
"    vec3 hp, lhp;\n"
"    float t = isect_box(ro, rd, boxes[i], hp, lhp);\n"
"    uint key = hit_key(8u, i);\n"
"    if (!hit_better(t, key, ct, ck)) return;\n"
"    ct = t; ck = key;\n"
"    h.point  = hp;\n"
"    h.normal = normal_box(lhp, boxes[i]);\n"
"    vec2 uv  = uv_box_face(lhp, boxes[i]);\n"
"    int midx = boxes[i].mat.x;\n"
"    h.albedo = material_sample(midx, hp, uv);\n"
"    h.reflectivity = materials[midx].scale.y;\n"
"    h.unlit = (materials[midx].kind.z != 0);\n"
"    h.no_shadow = (materials[midx].kind.w != 0);\n"
"    h.material = midx;\n"
"    h.hit = true;\n"
"    h.distance = t;\n"
"    h.object_id = (RT_OBJ_KIND_BOX << 24) | (uint(i) & 0x00FFFFFFu);\n"
"}\n"
"\n"
"/* ---- Scene BVH ------------------------------------------------------- */\n"
"/* The host builds the CPU backend's top-level BVH (cpu/scene_bvh.c) each\n"
" * frame and appends it to the shared buffers: nodes after the mesh BVH\n"
" * nodes in bvh_nodes[] (from u_sbvh_node_base, same layout: left child =\n"
" * idx + 1, right = idx + info.z, leaf = info.y prims from info.x), and the\n"
" * leaf primitive refs ((kind << 24) | index) after the heightfield data in\n"
" * hf_data[] (from u_sbvh_ref_base). Sharing those two blocks keeps the\n"
" * shader within 16 storage blocks. u_sbvh_count == 0 means no BVH this\n"
" * frame: fall back to testing every primitive. */\n"
"\n"
"/* Ray-AABB entry distance (clamped to 0 when starting inside), or -1. */\n"
"float sbvh_enter(int node, vec3 ro, vec3 inv_rd) {\n"
"    BvhNode n = bvh_nodes[u_sbvh_node_base + node];\n"
"    vec3 t0 = (n.aabb_min.xyz - ro) * inv_rd;\n"
"    vec3 t1 = (n.aabb_max.xyz - ro) * inv_rd;\n"
"    vec3 tmin3 = min(t0, t1);\n"
"    vec3 tmax3 = max(t0, t1);\n"
"    float tmn = max(max(tmin3.x, tmin3.y), tmin3.z);\n"
"    float tmx = min(min(tmax3.x, tmax3.y), tmax3.z);\n"
"    if (tmx < 0.0 || tmn > tmx) return -1.0;\n"
"    return max(tmn, 0.0);\n"
"}\n"
"\n"
"void sbvh_closest(vec3 ro, vec3 rd, inout float ct, inout uint ck, inout HitInfo h) {\n"
"    vec3 inv_rd;\n"
"    inv_rd.x = (abs(rd.x) > 1e-20) ? 1.0 / rd.x : (rd.x >= 0.0 ? 1e30 : -1e30);\n"
"    inv_rd.y = (abs(rd.y) > 1e-20) ? 1.0 / rd.y : (rd.y >= 0.0 ? 1e30 : -1e30);\n"
"    inv_rd.z = (abs(rd.z) > 1e-20) ? 1.0 / rd.z : (rd.z >= 0.0 ? 1e30 : -1e30);\n"
"\n"
"    const int STACK = 64;\n"
"    int   stack_node[STACK];\n"
"    float stack_t[STACK];\n"
"    int sp = 0;\n"
"    float t_root = sbvh_enter(0, ro, inv_rd);\n"
"    if (t_root < 0.0) return;\n"
"    stack_node[sp] = 0; stack_t[sp] = t_root; sp++;\n"
"\n"
"    while (sp > 0) {\n"
"        sp--;\n"
"        int node = stack_node[sp];\n"
"        /* `>` not `>=`: a box entered exactly at ct may still hold an\n"
"         * exact-t tie with a lower key. */\n"
"        if (stack_t[sp] > ct) continue;\n"
"        BvhNode n = bvh_nodes[u_sbvh_node_base + node];\n"
"        int count = n.info.y;\n"
"        if (count > 0) {\n"
"            int base = u_sbvh_ref_base + n.info.x;\n"
"            for (int k = 0; k < count; k++) {\n"
"                uint ref = hf_data[base + k];\n"
"                uint kind = ref >> 24;\n"
"                int  idx  = int(ref & 0x00FFFFFFu);\n"
"                if      (kind == RT_OBJ_KIND_SPHERE)   try_sphere  (idx, ro, rd, ct, ck, h);\n"
"                else if (kind == RT_OBJ_KIND_BOX)      try_box     (idx, ro, rd, ct, ck, h);\n"
"                else if (kind == RT_OBJ_KIND_DISC)     try_disc    (idx, ro, rd, ct, ck, h);\n"
"                else if (kind == RT_OBJ_KIND_CYLINDER) try_cylinder(idx, ro, rd, ct, ck, h);\n"
"                else if (kind == RT_OBJ_KIND_TRIANGLE) try_triangle(idx, ro, rd, ct, ck, h);\n"
"                else if (kind == RT_OBJ_KIND_CONE)     try_cone    (idx, ro, rd, ct, ck, h);\n"
"                else if (kind == RT_OBJ_KIND_TORUS)    try_torus   (idx, ro, rd, ct, ck, h);\n"
"            }\n"
"            continue;\n"
"        }\n"
"        int l = node + 1;\n"
"        int r = node + n.info.z;\n"
"        float tl = sbvh_enter(l, ro, inv_rd);\n"
"        float tr = sbvh_enter(r, ro, inv_rd);\n"
"        bool hl = tl >= 0.0 && tl <= ct;\n"
"        bool hr = tr >= 0.0 && tr <= ct;\n"
"        /* Push the far child first so the near one pops next: an early\n"
"         * close hit then prunes the far subtree. */\n"
"        if (hl && hr) {\n"
"            if (sp + 2 > STACK) continue;   /* unreachable for sane trees */\n"
"            bool l_first = tl <= tr;\n"
"            stack_node[sp] = l_first ? r : l; stack_t[sp] = l_first ? tr : tl; sp++;\n"
"            stack_node[sp] = l_first ? l : r; stack_t[sp] = l_first ? tl : tr; sp++;\n"
"        } else if (hl || hr) {\n"
"            stack_node[sp] = hl ? l : r; stack_t[sp] = hl ? tl : tr; sp++;\n"
"        }\n"
"    }\n"
"}\n"
"\n"
"HitInfo closest_hit(vec3 ro, vec3 rd) {\n"
"    HitInfo h = hit_none();\n"
"    float closest_t = 1e30;\n"
"    uint  closest_key = RT_NO_KEY;\n"
"\n"
"    if (u_sbvh_count > 0) {\n"
"        sbvh_closest(ro, rd, closest_t, closest_key, h);\n"
"    } else {\n"
"        for (int i = 0; i < u_sphere_count;   i++) try_sphere  (i, ro, rd, closest_t, closest_key, h);\n"
"        for (int i = 0; i < u_disc_count;     i++) try_disc    (i, ro, rd, closest_t, closest_key, h);\n"
"        for (int i = 0; i < u_cylinder_count; i++) try_cylinder(i, ro, rd, closest_t, closest_key, h);\n"
"        for (int i = 0; i < u_cone_count;     i++) try_cone    (i, ro, rd, closest_t, closest_key, h);\n"
"        for (int i = 0; i < u_torus_count;    i++) try_torus   (i, ro, rd, closest_t, closest_key, h);\n"
"        for (int i = 0; i < u_triangle_count; i++) try_triangle(i, ro, rd, closest_t, closest_key, h);\n"
"        for (int i = 0; i < u_box_count;      i++) try_box     (i, ro, rd, closest_t, closest_key, h);\n"
"    }\n"
"    /* Planes are unbounded: always linear. */\n"
"    for (int i = 0; i < u_plane_count; i++) try_plane(i, ro, rd, closest_t, closest_key, h);\n"
"    /* --- Mesh triangles via per-mesh BVH (mesh-local space) ----------- */\n"
"    for (int mi = 0; mi < u_mesh_count; mi++) {\n"
"        Mesh mesh = meshes[mi];\n"
"\n"
"        /* Push the ray into mesh-local space; bounds and BVH live there. */\n"
"        vec3 ro_l = mesh_xform_point(mesh, ro);\n"
"        vec3 rd_l = mesh_xform_dir(mesh, rd);\n"
"\n"
"        /* Bounding-sphere outer reject. With non-uniform local rd we need\n"
"         * to compare against |rd_l|^2 * r^2, not r^2. */\n"
"        if (mesh.bounds.w > 0.0) {\n"
"            vec3 oc = ro_l - mesh.bounds.xyz;\n"
"            float b = dot(oc, rd_l);\n"
"            float rd2 = dot(rd_l, rd_l);\n"
"            float r2 = mesh.bounds.w * mesh.bounds.w;\n"
"            float cs = dot(oc, oc) - r2;\n"
"            if (cs > 0.0 && b > 0.0) continue;\n"
"            if (b * b - rd2 * cs < 0.0) continue;\n"
"        }\n"
"\n"
"        vec3 inv_rd_l;\n"
"        inv_rd_l.x = (abs(rd_l.x) > 1e-20) ? 1.0 / rd_l.x : (rd_l.x >= 0.0 ? 1e30 : -1e30);\n"
"        inv_rd_l.y = (abs(rd_l.y) > 1e-20) ? 1.0 / rd_l.y : (rd_l.y >= 0.0 ? 1e30 : -1e30);\n"
"        inv_rd_l.z = (abs(rd_l.z) > 1e-20) ? 1.0 / rd_l.z : (rd_l.z >= 0.0 ? 1e30 : -1e30);\n"
"\n"
"        int bvh_base  = mesh.info.x;\n"
"        int bvh_count = mesh.info.y;\n"
"        int tri_base  = mesh.info.z;\n"
"        int tri_count = mesh.info.w;\n"
"\n"
"        /* Local-space best, applied back to world after the per-mesh loop. */\n"
"        float best_t = closest_t;\n"
"        vec3  best_n_l = vec3(0.0);\n"
"        vec2  best_uv  = vec2(0.0);\n"
"        int   best_mat = -1;\n"
"        uint  mesh_key = hit_key(7u, mi);\n"
"        bool  tie_ok   = mesh_key < closest_key;\n"
"        bool  hit_this_mesh = false;\n"
"\n"
"        if (bvh_count <= 0) {\n"
"            int end = tri_base + tri_count;\n"
"            for (int ti = tri_base; ti < end; ti++) {\n"
"                float bu, bv;\n"
"                float t = isect_triangle_bary(ro_l, rd_l, triangles[ti], bu, bv);\n"
"                if (t > 0.0 && (t < best_t || (t == best_t && !hit_this_mesh && tie_ok))) {\n"
"                    best_t = t;\n"
"                    float bw = 1.0 - bu - bv;\n"
"                    Triangle tr = triangles[ti];\n"
"                    vec3 n = bw * tr.n0.xyz + bu * tr.n1.xyz + bv * tr.n2.xyz;\n"
"                    if (dot(n, n) < 1e-12) n = cross(tr.v1.xyz - tr.v0.xyz, tr.v2.xyz - tr.v0.xyz);\n"
"                    best_n_l = normalize(n);\n"
"                    best_uv  = vec2(bw * tr.v0.w + bu * tr.v1.w + bv * tr.v2.w,\n"
"                                    bw * tr.n0.w + bu * tr.n1.w + bv * tr.n2.w);\n"
"                    best_mat = tr.mat.x;\n"
"                    hit_this_mesh = true;\n"
"                }\n"
"            }\n"
"        } else {\n"
"            int stack[32];\n"
"            int sp = 0;\n"
"            stack[sp++] = 0;\n"
"            while (sp > 0) {\n"
"                int idx = stack[--sp];\n"
"                BvhNode node = bvh_nodes[bvh_base + idx];\n"
"                vec3 t0 = (node.aabb_min.xyz - ro_l) * inv_rd_l;\n"
"                vec3 t1 = (node.aabb_max.xyz - ro_l) * inv_rd_l;\n"
"                vec3 tmin3 = min(t0, t1);\n"
"                vec3 tmax3 = max(t0, t1);\n"
"                float tmn = max(max(tmin3.x, tmin3.y), tmin3.z);\n"
"                float tmx = min(min(tmax3.x, tmax3.y), tmax3.z);\n"
"                if (tmx < 0.0 || tmn > tmx) continue;\n"
"                float t_enter = max(tmn, 0.0);\n"
"                if (t_enter > best_t) continue;\n"
"                int ncount = node.info.y;\n"
"                if (ncount > 0) {\n"
"                    int start = tri_base + node.info.x;\n"
"                    int end   = start + ncount;\n"
"                    for (int ti = start; ti < end; ti++) {\n"
"                        float bu, bv;\n"
"                        float t = isect_triangle_bary(ro_l, rd_l, triangles[ti], bu, bv);\n"
"                        if (t > 0.0 && (t < best_t || (t == best_t && !hit_this_mesh && tie_ok))) {\n"
"                            best_t = t;\n"
"                            float bw = 1.0 - bu - bv;\n"
"                            Triangle tr = triangles[ti];\n"
"                            vec3 n = bw * tr.n0.xyz + bu * tr.n1.xyz + bv * tr.n2.xyz;\n"
"                            if (dot(n, n) < 1e-12) n = cross(tr.v1.xyz - tr.v0.xyz, tr.v2.xyz - tr.v0.xyz);\n"
"                            best_n_l = normalize(n);\n"
"                            best_uv  = vec2(bw * tr.v0.w + bu * tr.v1.w + bv * tr.v2.w,\n"
"                                            bw * tr.n0.w + bu * tr.n1.w + bv * tr.n2.w);\n"
"                            best_mat = tr.mat.x;\n"
"                            hit_this_mesh = true;\n"
"                        }\n"
"                    }\n"
"                } else {\n"
"                    if (sp + 2 <= 32) {\n"
"                        stack[sp++] = idx + 1;\n"
"                        stack[sp++] = idx + node.info.z;\n"
"                    }\n"
"                }\n"
"            }\n"
"        }\n"
"\n"
"        if (hit_this_mesh) {\n"
"            closest_t = best_t;\n"
"            closest_key = mesh_key;\n"
"            /* t is preserved across the linear ray transform, so the\n"
"             * world-space hit point is just ro + rd * t. */\n"
"            h.point  = ro + rd * best_t;\n"
"            h.normal = normalize(mesh_xform_normal(mesh, best_n_l));\n"
"            int midx = best_mat;\n"
"            if (midx < 0 || midx >= u_material_count) {\n"
"                h.albedo = vec3(200.0/255.0);\n"
"                h.reflectivity = 0.0;\n"
"                h.unlit = false;\n"
"                h.no_shadow = false;\n"
"                h.material = -1;\n"
"            } else {\n"
"                h.albedo = material_sample(midx, h.point, best_uv);\n"
"                h.reflectivity = materials[midx].scale.y;\n"
"                h.unlit = (materials[midx].kind.z != 0);\n"
"                h.no_shadow = (materials[midx].kind.w != 0);\n"
"                h.material = midx;\n"
"            }\n"
"            h.hit = true;\n"
"            h.distance = best_t;\n"
"            h.object_id = (RT_OBJ_KIND_MESH << 24) | (uint(mi) & 0x00FFFFFFu);\n"
"        }\n"
"    }\n"
"    for (int i = 0; i < u_sprite_count; i++) {\n"
"        vec3 hp, sright, sup, snormal;\n"
"        float t = isect_sprite(ro, rd, sprites[i], hp, sright, sup, snormal);\n"
"        if (t > 0.0 && t < closest_t) {\n"
"            int frame = sprite_select_frame(sprites[i]);\n"
"            vec4 px = sprite_sample(sprites[i], hp, sright, sup, frame);\n"
"            if (px.a > 0.0) {\n"
"                closest_t = t;\n"
"                h.point  = hp;\n"
"                h.normal = snormal;\n"
"                h.albedo = px.rgb;\n"
"                h.reflectivity = 0.0;\n"
"                h.unlit = false;\n"
"                h.no_shadow = false;\n"
"                h.material = -1;\n"
"                h.hit = true;\n"
"                h.distance = t;\n"
"                h.object_id = (RT_OBJ_KIND_SPRITE << 24) | (uint(i) & 0x00FFFFFFu);\n"
"            }\n"
"        }\n"
"    }\n"
"    for (int i = 0; i < u_heightfield_count; i++) {\n"
"        float t; vec3 hn; int cr, cc;\n"
"        if (isect_heightfield(heightfields[i], ro, rd, t, hn, cr, cc) == 1) {\n"
"            if (t > 0.0 && t < closest_t) {\n"
"                closest_t = t;\n"
"                vec3 hp = ro + rd * t;\n"
"                h.point  = hp;\n"
"                h.normal = hn;\n"
"                int cells_per_row = int(heightfields[i].grid.y) - 1;\n"
"                int ci = heightfields[i].offsets.z + (cr * cells_per_row + cc) * 3;\n"
"                vec3 cell = vec3(\n"
"                    float(hf_data[ci])     / 255.0,\n"
"                    float(hf_data[ci + 1]) / 255.0,\n"
"                    float(hf_data[ci + 2]) / 255.0\n"
"                );\n"
"                int hf_mat = heightfields[i].offsets.w;\n"
"                if (hf_mat >= 0 && hf_mat < u_material_count) {\n"
"                    /* Match CPU: sample material at hit point with UV =\n"
"                     * (hp.x, hp.z), modulate per-cell biome color, take\n"
"                     * material reflectivity + unlit. */\n"
"                    vec3 tex = material_sample(hf_mat, hp, vec2(hp.x, hp.z));\n"
"                    h.albedo = cell * tex;\n"
"                    h.reflectivity = materials[hf_mat].scale.y;\n"
"                    h.unlit = (materials[hf_mat].kind.z != 0);\n"
"                    h.no_shadow = (materials[hf_mat].kind.w != 0);\n"
"                    h.material = hf_mat;\n"
"                } else {\n"
"                    h.albedo = cell;\n"
"                    h.reflectivity = 0.0;\n"
"                    h.unlit = false;\n"
"                    h.no_shadow = false;\n"
"                    h.material = -1;\n"
"                }\n"
"                h.hit = true;\n"
"                h.distance = t;\n"
"                h.object_id = (RT_OBJ_KIND_HEIGHTFIELD << 24) | (uint(i) & 0x00FFFFFFu);\n"
"            }\n"
"        }\n"
"    }\n"
"    return h;\n"
"}\n"
"\n"
"/* ---- Shadow rays (mirrors light_blocked in cpu/render_chunk.c) ------- */\n"
"/* A light with casts_shadows drops its n.l term where anything sits on the\n"
" * straight path towards it: an any-hit walk of the scene BVH (stops at the\n"
" * first blocker), the linear primitives, and for meshes / sprites /\n"
" * heightfields the full closest_hit, stepping past no_shadow surfaces. */\n"
"const float RT_SHADOW_EPSILON = 1e-3;\n"
"const int   RT_SHADOW_PASSES  = 4;\n"
"\n"
"bool mat_casts(int midx) {\n"
"    return midx < 0 || midx >= u_material_count || materials[midx].kind.w == 0;\n"
"}\n"
"\n"
"bool prim_blocks(uint kind, int idx, vec3 ro, vec3 rd) {\n"
"    vec3 hp, lhp;\n"
"    float t = -1.0;\n"
"    int midx = -1;\n"
"    if      (kind == RT_OBJ_KIND_SPHERE)   { t = isect_sphere(ro, rd, spheres[idx]);           midx = spheres[idx].mat.x; }\n"
"    else if (kind == RT_OBJ_KIND_BOX)      { t = isect_box(ro, rd, boxes[idx], hp, lhp);       midx = boxes[idx].mat.x; }\n"
"    else if (kind == RT_OBJ_KIND_DISC)     { t = isect_disc(ro, rd, discs[idx]);               midx = discs[idx].mat.x; }\n"
"    else if (kind == RT_OBJ_KIND_CYLINDER) { t = isect_cylinder(ro, rd, cylinders[idx], hp);   midx = cylinders[idx].mat.x; }\n"
"    else if (kind == RT_OBJ_KIND_TRIANGLE) { t = isect_triangle(ro, rd, triangles[idx]);       midx = triangles[idx].mat.x; }\n"
"    else if (kind == RT_OBJ_KIND_CONE)     { t = isect_cone(ro, rd, cones[idx], hp);           midx = cones[idx].mat.x; }\n"
"    else if (kind == RT_OBJ_KIND_TORUS)    { t = isect_torus(ro, rd, toruses[idx]);            midx = toruses[idx].mat.x; }\n"
"    return t > 0.0 && mat_casts(midx);\n"
"}\n"
"\n"
"bool sbvh_any(vec3 ro, vec3 rd) {\n"
"    vec3 inv_rd;\n"
"    inv_rd.x = (abs(rd.x) > 1e-20) ? 1.0 / rd.x : (rd.x >= 0.0 ? 1e30 : -1e30);\n"
"    inv_rd.y = (abs(rd.y) > 1e-20) ? 1.0 / rd.y : (rd.y >= 0.0 ? 1e30 : -1e30);\n"
"    inv_rd.z = (abs(rd.z) > 1e-20) ? 1.0 / rd.z : (rd.z >= 0.0 ? 1e30 : -1e30);\n"
"    const int STACK = 64;\n"
"    int stack_node[STACK];\n"
"    int sp = 0;\n"
"    if (sbvh_enter(0, ro, inv_rd) < 0.0) return false;\n"
"    stack_node[sp++] = 0;\n"
"    while (sp > 0) {\n"
"        int node = stack_node[--sp];\n"
"        BvhNode n = bvh_nodes[u_sbvh_node_base + node];\n"
"        int count = n.info.y;\n"
"        if (count > 0) {\n"
"            int base = u_sbvh_ref_base + n.info.x;\n"
"            for (int k = 0; k < count; k++) {\n"
"                uint ref = hf_data[base + k];\n"
"                if (prim_blocks(ref >> 24, int(ref & 0x00FFFFFFu), ro, rd)) return true;\n"
"            }\n"
"            continue;\n"
"        }\n"
"        int l = node + 1;\n"
"        int r = node + n.info.z;\n"
"        if (sp + 2 > STACK) continue;   /* unreachable for sane trees */\n"
"        if (sbvh_enter(l, ro, inv_rd) >= 0.0) stack_node[sp++] = l;\n"
"        if (sbvh_enter(r, ro, inv_rd) >= 0.0) stack_node[sp++] = r;\n"
"    }\n"
"    return false;\n"
"}\n"
"\n"
"/* Bump (material albedo2.w = kind, scale.z = strength, scale.w =\n"
" * scale, albedo.w = time). RIPPLES: four directional sine waves tilt the shading normal. Rows:\n"
" * direction xyz, wavelength fraction, slope weight. KEEP IN SYNC with\n"
" * RIPPLE_WAVES in cpu/render_chunk.c. */\n"
"const float RIPPLE_WAVES[20] = float[20](\n"
"     0.943858,  0.000000,  0.330350, 1.00, 0.40,\n"
"    -0.408669,  0.090815,  0.908153, 0.63, 0.28,\n"
"     0.749269, -0.093659, -0.655610, 0.41, 0.20,\n"
"    -0.947368,  0.052632, -0.315789, 0.27, 0.12);\n"
"\n"
"vec3 ripple_normal(int midx, vec3 p, vec3 n) {\n"
"    float scale = materials[midx].scale.w > 1e-3 ? materials[midx].scale.w : 1.0;\n"
"    float t = materials[midx].albedo.w;\n"
"    vec3 g = vec3(0.0);\n"
"    for (int i = 0; i < 4; i++) {\n"
"        vec3 d = vec3(RIPPLE_WAVES[i * 5], RIPPLE_WAVES[i * 5 + 1], RIPPLE_WAVES[i * 5 + 2]);\n"
"        float k = 2.0 * 3.141592653589793 / (RIPPLE_WAVES[i * 5 + 3] * scale);\n"
"        float omega = sqrt(9.81 * k);\n"
"        float phase = k * dot(d, p) - omega * t;\n"
"        g += d * (RIPPLE_WAVES[i * 5 + 4] * cos(phase));\n"
"    }\n"
"    g *= materials[midx].scale.z;\n"
"    vec3 along = g - n * dot(g, n);\n"
"    return normalize(n - along);\n"
"}\n"
"\n"
"/* SCENE_BUMP_* kinds; keep in sync with scene.h. */\n"
"const int BUMP_RIPPLES = 1;\n"
"\n"
"bool has_bump(int midx) {\n"
"    return midx >= 0 && midx < u_material_count &&\n"
"           int(materials[midx].albedo2.w + 0.5) != 0 && materials[midx].scale.z > 0.0;\n"
"}\n"
"\n"
"vec3 bump_normal(int midx, vec3 p, vec3 n) {\n"
"    int kind = int(materials[midx].albedo2.w + 0.5);\n"
"    if (kind == BUMP_RIPPLES) return ripple_normal(midx, p, n);\n"
"    return n;\n"
"}\n"
"\n"
"bool shadow_blocked(vec3 p, vec3 n, vec3 dir) {\n"
"    vec3 ro = p + n * RT_SHADOW_EPSILON;\n"
"    if (u_sbvh_count > 0) {\n"
"        if (sbvh_any(ro, dir)) return true;\n"
"    } else {\n"
"        for (int i = 0; i < u_sphere_count;   i++) if (prim_blocks(RT_OBJ_KIND_SPHERE,   i, ro, dir)) return true;\n"
"        for (int i = 0; i < u_disc_count;     i++) if (prim_blocks(RT_OBJ_KIND_DISC,     i, ro, dir)) return true;\n"
"        for (int i = 0; i < u_cylinder_count; i++) if (prim_blocks(RT_OBJ_KIND_CYLINDER, i, ro, dir)) return true;\n"
"        for (int i = 0; i < u_cone_count;     i++) if (prim_blocks(RT_OBJ_KIND_CONE,     i, ro, dir)) return true;\n"
"        for (int i = 0; i < u_torus_count;    i++) if (prim_blocks(RT_OBJ_KIND_TORUS,    i, ro, dir)) return true;\n"
"        for (int i = 0; i < u_triangle_count; i++) if (prim_blocks(RT_OBJ_KIND_TRIANGLE, i, ro, dir)) return true;\n"
"        for (int i = 0; i < u_box_count;      i++) if (prim_blocks(RT_OBJ_KIND_BOX,      i, ro, dir)) return true;\n"
"    }\n"
"    for (int i = 0; i < u_plane_count; i++)\n"
"        if (isect_plane(ro, dir, planes[i]) > 0.0 && mat_casts(planes[i].mat.x)) return true;\n"
"    if (u_mesh_count == 0 && u_sprite_count == 0 && u_heightfield_count == 0) return false;\n"
"    for (int k = 0; k <= RT_SHADOW_PASSES; k++) {\n"
"        HitInfo b = closest_hit(ro, dir);\n"
"        if (!b.hit) return false;\n"
"        if (!b.no_shadow) return true;\n"
"        ro = b.point + dir * RT_SHADOW_EPSILON;\n"
"    }\n"
"    return false;\n"
"}\n"
"\n"
"/* ---- Gravitational lensing (mirrors libs/raytrace/geodesic.h and\n"
" *      geodesic_march in cpu/render_chunk.c) ------------------------- */\n"
"\n"
"/* Photon acceleration at (x, v), summed over every black hole:\n"
" *   a = Σ −3 M h² (x − c) / r⁵,  h = |(x − c) × v|. */\n"
"vec3 bh_accel(vec3 x, vec3 v) {\n"
"    vec3 a = vec3(0.0);\n"
"    for (int i = 0; i < u_blackhole_count; i++) {\n"
"        vec3  d  = x - u_blackholes[i].xyz;\n"
"        float r2 = dot(d, d);\n"
"        if (r2 < 1e-12) continue;\n"
"        vec3  L  = cross(d, v);\n"
"        float h2 = dot(L, L);\n"
"        float r  = sqrt(r2);\n"
"        float inv_r5 = 1.0 / (r2 * r2 * r);\n"
"        a += d * (-3.0 * u_blackholes[i].w * h2 * inv_r5);\n"
"    }\n"
"    return a;\n"
"}\n"
"\n"
"/* One classic RK4 step of dx/dλ = v, dv/dλ = a(x, v). */\n"
"void bh_rk4_step(inout vec3 x, inout vec3 v, float h) {\n"
"    vec3 k1x = v;\n"
"    vec3 k1v = bh_accel(x, v);\n"
"    vec3 x2  = x + k1x * (0.5 * h);\n"
"    vec3 v2  = v + k1v * (0.5 * h);\n"
"    vec3 k2x = v2;\n"
"    vec3 k2v = bh_accel(x2, v2);\n"
"    vec3 x3  = x + k2x * (0.5 * h);\n"
"    vec3 v3  = v + k2v * (0.5 * h);\n"
"    vec3 k3x = v3;\n"
"    vec3 k3v = bh_accel(x3, v3);\n"
"    vec3 x4  = x + k3x * h;\n"
"    vec3 v4  = v + k3v * h;\n"
"    vec3 k4x = v4;\n"
"    vec3 k4v = bh_accel(x4, v4);\n"
"    x += (k1x + 2.0 * k2x + 2.0 * k3x + k4x) * (h / 6.0);\n"
"    v += (k1v + 2.0 * k2v + 2.0 * k3v + k4v) * (h / 6.0);\n"
"}\n"
"\n"
"bool bh_captured(vec3 x) {\n"
"    for (int i = 0; i < u_blackhole_count; i++) {\n"
"        vec3  d  = x - u_blackholes[i].xyz;\n"
"        float rs = 2.0 * u_blackholes[i].w;\n"
"        if (dot(d, d) <= rs * rs) return true;\n"
"    }\n"
"    return false;\n"
"}\n"
"\n"
"/* March a photon along its geodesic, testing closest_hit on each locally\n"
" * straight segment. Returns 1 = hit (h_out / rd_out = direction at the\n"
" * hit / leg_depth = curved path length to it), 0 = captured by a\n"
" * horizon, -1 = miss (rd_out = escaped direction, for the background\n"
" * lookup). With no black holes this is a single straight\n"
" * closest_hit, so flat scenes render exactly as before. */\n"
"const int BH_MAX_STEPS = 2000;\n"
"\n"
"int geodesic_march(vec3 ro, vec3 rd, out HitInfo h_out, out vec3 rd_out,\n"
"                   out float leg_depth) {\n"
"    rd_out = rd;\n"
"    leg_depth = 0.0;\n"
"    if (u_blackhole_count == 0) {\n"
"        h_out = closest_hit(ro, rd);\n"
"        if (h_out.hit) { leg_depth = h_out.distance; return 1; }\n"
"        return -1;\n"
"    }\n"
"\n"
"    float rs_max = 0.0;\n"
"    for (int i = 0; i < u_blackhole_count; i++)\n"
"        rs_max = max(rs_max, 2.0 * u_blackholes[i].w);\n"
"    if (rs_max <= 0.0) rs_max = 1.0;\n"
"    float min_step      = 0.05 * rs_max;\n"
"    float escape_radius = 40.0 * rs_max;\n"
"\n"
"    vec3  x = ro;\n"
"    vec3  v = rd;\n"
"    float depth = 0.0;\n"
"\n"
"    for (int i = 0; i < BH_MAX_STEPS; i++) {\n"
"        if (bh_captured(x)) { h_out.hit = false; return 0; }\n"
"\n"
"        float nearest = 1e30;\n"
"        vec3  to_near = vec3(0.0);\n"
"        for (int k = 0; k < u_blackhole_count; k++) {\n"
"            vec3  d  = x - u_blackholes[k].xyz;\n"
"            float dl = length(d);\n"
"            if (dl < nearest) { nearest = dl; to_near = d; }\n"
"        }\n"
"        bool receding = dot(v, to_near) > 0.0;\n"
"        if (nearest > escape_radius && receding) break;\n"
"\n"
"        float step = max(0.15 * nearest, min_step);\n"
"        vec3 x_prev = x;\n"
"        bh_rk4_step(x, v, step);\n"
"\n"
"        vec3  seg     = x - x_prev;\n"
"        float seg_len = length(seg);\n"
"        if (seg_len < 1e-8) continue;\n"
"        vec3 sdir = seg / seg_len;\n"
"\n"
"        HitInfo h = closest_hit(x_prev, sdir);\n"
"        if (h.hit && h.distance <= seg_len) {\n"
"            h_out = h;\n"
"            rd_out = sdir;\n"
"            leg_depth = depth + h.distance;\n"
"            return 1;\n"
"        }\n"
"        depth += seg_len;\n"
"    }\n"
"\n"
"    /* Escaped or out of budget: one straight shot for the background. */\n"
"    vec3 sdir = normalize(v);\n"
"    h_out = closest_hit(x, sdir);\n"
"    rd_out = sdir;\n"
"    if (h_out.hit) {\n"
"        leg_depth = depth + h_out.distance;\n"
"        return 1;\n"
"    }\n"
"    return -1;\n"
"}\n"
"\n"
"const int RT_MAX_BOUNCES = 4;\n"
"\n"
"/* ---- Main ------------------------------------------------------------ */\n"
"\n"
"const float RT_GBUF_MIRROR_THRESHOLD = 0.5;\n"
"\n"
"void main() {\n"
"    ivec2 pixel = ivec2(gl_GlobalInvocationID.xy) + ivec2(0, u_row_begin);\n"
"    ivec2 size  = imageSize(outputImage);\n"
"    if (pixel.x >= size.x || pixel.y >= size.y || pixel.y >= u_row_end) return;\n"
"\n"
"    float half_w = float(size.x) * 0.5;\n"
"    float half_h = float(size.y) * 0.5;\n"
"    float fov_factor = float(size.y) / (2.0 * tan(u_fov * 0.5));\n"
"    float sx = (float(pixel.x) - half_w) / fov_factor;\n"
"    float sy = -(float(pixel.y) - half_h) / fov_factor;\n"
"    vec3 ro = u_cam_origin;\n"
"    vec3 rd = normalize(u_cam_forward + u_cam_right * sx + u_cam_up * sy);\n"
"\n"
"    vec3 result     = vec3(0.0);\n"
"    vec3 throughput = vec3(1.0);\n"
"    bool  gbuf_done = false;\n"
"    float gbuf_depth_acc = 0.0;\n"
"\n"
"    for (int bounce = 0; bounce < RT_MAX_BOUNCES; bounce++) {\n"
"        /* Every leg (primary and reflections) marches through the\n"
"         * gravity field, like the CPU tracer; rd_hit is the photon's\n"
"         * direction at the hit, which reflection bounces off. */\n"
"        HitInfo h;\n"
"        vec3  rd_hit;\n"
"        float leg_depth;\n"
"        int status = geodesic_march(ro, rd, h, rd_hit, leg_depth);\n"
"\n"
"        /* Captured by an event horizon: the leg contributes black, and\n"
"         * the G-buffer falls through to the sky write after the loop. */\n"
"        if (status == 0) break;\n"
"\n"
"        /* Match CPU: capture G-buffer at first non-mirror surface.\n"
"         * Accumulate path length so the depth channel reflects how far\n"
"         * the eye actually 'looked' through any mirror chain. */\n"
"        if (u_have_gbuf != 0 && !gbuf_done) {\n"
"            if (h.hit) gbuf_depth_acc += leg_depth;\n"
"            bool capture = (!h.hit) ||\n"
"                           (h.reflectivity <= RT_GBUF_MIRROR_THRESHOLD);\n"
"            if (capture) {\n"
"                if (h.hit) {\n"
"                    imageStore(gObjectId, pixel, uvec4(h.object_id, 0u, 0u, 0u));\n"
"                    imageStore(gDepth,    pixel, vec4(gbuf_depth_acc, 0.0, 0.0, 0.0));\n"
"                    imageStore(gNormal,   pixel, vec4(h.normal, 0.0));\n"
"                } else {\n"
"                    imageStore(gObjectId, pixel, uvec4(0u, 0u, 0u, 0u));\n"
"                    /* 1e30 is the same 'sky' sentinel CPU uses (FLT_MAX). */\n"
"                    imageStore(gDepth,    pixel, vec4(1e30, 0.0, 0.0, 0.0));\n"
"                    imageStore(gNormal,   pixel, vec4(0.0, 0.0, 0.0, 0.0));\n"
"                }\n"
"                gbuf_done = true;\n"
"            }\n"
"        }\n"
"\n"
"        if (!h.hit) {\n"
"            /* rd_hit is the escaped photon's (bent) direction, so the\n"
"             * background itself is lensed — matches CPU. */\n"
"            if (u_bg_tex_index >= 0) {\n"
"                float theta = atan(rd_hit.z, rd_hit.x);\n"
"                float phi   = acos(rd_hit.y);\n"
"                float bg_u  = theta / (2.0 * 3.141592653589793) + 0.5;\n"
"                float bg_v  = phi   / 3.141592653589793;\n"
"                int sx = textures[u_bg_tex_index].size.x;\n"
"                int sy = textures[u_bg_tex_index].size.y;\n"
"                int px = clamp(int(bg_u * float(sx)), 0, sx - 1);\n"
"                int py = clamp(int(bg_v * float(sy)), 0, sy - 1);\n"
"                result += throughput * texelFetch(u_tex_atlas, ivec3(px, py, u_bg_tex_index), 0).rgb;\n"
"            } else {\n"
"                result += throughput * u_bg_color;\n"
"            }\n"
"            break;\n"
"        }\n"
"\n"
"        /* A bump tilts the normal used for light and reflection; the\n"
"         * true one still lifts the next ray off the surface. */\n"
"        vec3 geo_normal = h.normal;\n"
"        bool bumped = has_bump(h.material);\n"
"        if (bumped) h.normal = bump_normal(h.material, h.point, geo_normal);\n"
"\n"
"        float shade;\n"
"        if (h.unlit) {\n"
"            shade = 1.0;\n"
"        } else {\n"
"            shade = u_ambient;\n"
"            for (int i = 0; i < u_light_count; i++) {\n"
"                float d = dot(h.normal, lights[i].direction_intensity.xyz);\n"
"                if (d <= 0.0) continue;\n"
"                if (lights[i].flags.x != 0 &&\n"
"                    shadow_blocked(h.point, h.normal, lights[i].direction_intensity.xyz)) continue;\n"
"                shade += d * lights[i].direction_intensity.w;\n"
"            }\n"
"            shade = min(shade, 1.0);\n"
"        }\n"
"\n"
"        vec3 direct = h.albedo * shade;\n"
"        result += throughput * (1.0 - h.reflectivity) * direct;\n"
"\n"
"        if (h.reflectivity <= 0.0) break;\n"
"\n"
"        throughput *= h.reflectivity;\n"
"        rd = reflect(rd_hit, h.normal);\n"
"        if (bumped) {\n"
"            /* Keep a grazing bounce on the side it came from. */\n"
"            vec3 outn = dot(geo_normal, rd_hit) < 0.0 ? geo_normal : -geo_normal;\n"
"            float dd = dot(rd, outn);\n"
"            if (dd < 0.02) rd = normalize(rd + outn * (0.02 - dd));\n"
"        }\n"
"        ro = h.point + geo_normal * 1e-4;\n"
"    }\n"
"\n"
"    /* Bounce budget exhausted while still inside mirrors — treat as sky\n"
"     * for the G-buffer so the edge filter has consistent miss values. */\n"
"    if (u_have_gbuf != 0 && !gbuf_done) {\n"
"        imageStore(gObjectId, pixel, uvec4(0u, 0u, 0u, 0u));\n"
"        imageStore(gDepth,    pixel, vec4(1e30, 0.0, 0.0, 0.0));\n"
"        imageStore(gNormal,   pixel, vec4(0.0, 0.0, 0.0, 0.0));\n"
"    }\n"
"\n"
"    imageStore(outputImage, pixel, vec4(min(result, vec3(1.0)), 1.0));\n"
"}\n";

/* Must match RT_MAX_BLACKHOLES in the shader (uniform array length). */
#define RT_GL_MAX_BLACKHOLES 16

/* -- GPU struct layouts (std430) -------------------------------------- */

typedef struct { float cr[4]; int32_t mat[4]; } gpu_sphere;
typedef struct { float point[4]; float normal[4]; int32_t mat[4]; } gpu_plane;
typedef struct { float cr[4]; float normal[4]; int32_t mat[4]; } gpu_disc;
typedef struct { float center_hh[4]; float axis_r[4]; int32_t mat[4]; } gpu_cylinder;
typedef struct { float apex_h[4];    float axis_r[4]; int32_t mat[4]; } gpu_cone;
typedef struct { float center_R[4];  float axis_r[4]; int32_t mat[4]; } gpu_torus;
/* Triangle layout: positions in v0/v1/v2.xyz, per-vertex u in v0/v1/v2.w;
 * vertex normals in n0/n1/n2.xyz, per-vertex v in n0/n1/n2.w. mat = (mat,
 * has_vertex_data, _, _). Mesh tris carry per-vertex data; explicit scene
 * tris fill normals with the face normal and zero UVs. */
typedef struct {
    float v0[4]; float v1[4]; float v2[4];
    float n0[4]; float n1[4]; float n2[4];
    int32_t mat[4];
} gpu_triangle;
typedef struct {
    float center[4]; float he[4];
    float ux[4]; float uy[4]; float uz[4];
    int32_t mat[4];
} gpu_box;
typedef struct { float position_w[4]; float direction_h[4]; int32_t frame_info[4]; } gpu_sprite;
typedef struct { float dir_int[4]; int32_t flags[4]; } gpu_light;
typedef struct {
    float   albedo[4];
    float   albedo2[4];
    int32_t kind[4];
    float   scale[4];
    float   world_to_obj[16];
} gpu_material;
typedef struct { int32_t size[4]; } gpu_texture;
typedef struct {
    float   origin_world[4];  /* origin_x, origin_z, world_w, world_d */
    float   grid[4];          /* rows, cols, max_h, 0 */
    int32_t offsets[4];       /* heights_off, normals_off, colors_off, 0 */
} gpu_heightfield;

typedef struct {
    float   bounds[4];        /* bounds_center.xyz, bounds_radius (mesh-local) */
    int32_t info[4];          /* bvh_start, bvh_count, tri_start (absolute), tri_count */
    float   wi0[4];           /* world_inv row 0 */
    float   wi1[4];           /* world_inv row 1 */
    float   wi2[4];           /* world_inv row 2 */
    float   wi3[4];           /* world_inv row 3 (always 0,0,0,1 — affine) */
} gpu_mesh;

typedef struct {
    float   aabb_min[4];
    float   aabb_max[4];
    int32_t info[4];          /* tri_start (local), tri_count, second_child_offset, 0 */
} gpu_bvh_node;

/* -- Backend state ---------------------------------------------------- */

typedef struct {
    GLuint program;
    GLuint output_tex;
    /* Readback for bands (see read_texture_rows): a read framebuffer
     * the texture is attached to, and scratch for rows that need
     * converting (normals) or for the whole-texture fallback. */
    GLuint read_fbo;
    void  *scratch;
    size_t scratch_size;
    int tex_w, tex_h;

    /* G-buffer textures, lazily allocated to match output_tex. NULL when
     * no caller has asked for a G-buffer this frame; otherwise sized to
     * (tex_w, tex_h) with the formats below. */
    GLuint g_id_tex;     /* r32ui */
    GLuint g_depth_tex;  /* r32f */
    GLuint g_normal_tex; /* rgba32f, .w unused */
    int g_tex_w, g_tex_h;

    /* SSBOs */
    GLuint ssbo[19];
    /* bindings:
     * [0] unused  [1] spheres  [2] planes  [3] discs  [4] cylinders
     * [5] triangles [6] boxes  [7] sprites [8] lights [9] heightfields
     * [10] hf data (heights+normals+colors packed) [11] unused
     * [12] unused [13] materials [14] textures (metadata) [15] meshes
     * [16] bvh nodes [17] cones [18] toruses
     *
     * Slots 11 and 12 were freed by collapsing the three heightfield
     * arrays into one block at slot 10 — keeps us under
     * GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS (commonly 16). */

    /* Sprite texture atlas: one 2D texture array, all sprite frames */
    GLuint sprite_atlas;
    int atlas_w, atlas_h, atlas_layers;

    /* Image texture atlas: one 2D texture array, one layer per scene_texture */
    GLuint tex_atlas;
    int tex_atlas_w, tex_atlas_h, tex_atlas_layers;

    /* Cached uniform locations */
    GLint u_cam_origin, u_cam_forward, u_cam_right, u_cam_up;
    GLint u_fov, u_ambient;
    GLint u_bg_color, u_bg_tex_index;
    GLint u_sphere_count, u_plane_count, u_disc_count, u_cylinder_count, u_cone_count;
    GLint u_torus_count;
    GLint u_triangle_count, u_box_count, u_sprite_count;
    GLint u_heightfield_count, u_light_count, u_mesh_count, u_material_count;
    GLint u_sprite_atlas, u_tex_atlas;
    GLint u_have_gbuf;
    GLint u_row_begin, u_row_end;
    GLint u_sbvh_count, u_sbvh_node_base, u_sbvh_ref_base;

    /* Per-frame top-level BVH over analytic primitives, built on the CPU
     * (same builder as the CPU backend) and appended to the mesh BVH node
     * and heightfield data buffers. RT_GPU_BVH=0 disables it. */
    rt_scene_bvh sbvh;
    int use_bvh;
    GLint u_blackhole_count, u_blackholes;
    int   warned_blackhole_overflow;

    /* Per-frame node/mesh transform scratch (shared with CPU path). */
    rt_scene_accel accel;
} opengl_backend_data;

/* -- GL helpers ------------------------------------------------------- */

static int check_gl_context(void) {
    const GLubyte *version = glGetString(GL_VERSION);
    if (!version) {
        fprintf(stderr, "rt_opengl: no current GL context\n");
        return 0;
    }
    int major = 0, minor = 0;
    sscanf((const char *)version, "%d.%d", &major, &minor);
    if (major < 4 || (major == 4 && minor < 3)) {
        fprintf(stderr, "rt_opengl: needs GL 4.3+, got %d.%d (%s)\n",
                major, minor, (const char *)version);
        return 0;
    }
    return 1;
}

static GLuint compile_shader(GLenum type, const char *source) {
    GLuint sh = glCreateShader(type);
    glShaderSource(sh, 1, &source, NULL);
    glCompileShader(sh);
    GLint ok;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(sh, sizeof(log), NULL, log);
        fprintf(stderr, "rt_opengl: shader compile error:\n%s\n", log);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

static GLuint create_compute_program(const char *source) {
    GLuint sh = compile_shader(GL_COMPUTE_SHADER, source);
    if (!sh) return 0;
    GLuint prog = glCreateProgram();
    glAttachShader(prog, sh);
    glLinkProgram(prog);
    glDeleteShader(sh);
    GLint ok;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(prog, sizeof(log), NULL, log);
        fprintf(stderr, "rt_opengl: program link error:\n%s\n", log);
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

static void cache_uniform_locs(opengl_backend_data *d) {
    d->u_cam_origin         = glGetUniformLocation(d->program, "u_cam_origin");
    d->u_cam_forward        = glGetUniformLocation(d->program, "u_cam_forward");
    d->u_cam_right          = glGetUniformLocation(d->program, "u_cam_right");
    d->u_cam_up             = glGetUniformLocation(d->program, "u_cam_up");
    d->u_fov                = glGetUniformLocation(d->program, "u_fov");
    d->u_ambient            = glGetUniformLocation(d->program, "u_ambient");
    d->u_bg_color           = glGetUniformLocation(d->program, "u_bg_color");
    d->u_bg_tex_index       = glGetUniformLocation(d->program, "u_bg_tex_index");
    d->u_sphere_count       = glGetUniformLocation(d->program, "u_sphere_count");
    d->u_plane_count        = glGetUniformLocation(d->program, "u_plane_count");
    d->u_disc_count         = glGetUniformLocation(d->program, "u_disc_count");
    d->u_cylinder_count     = glGetUniformLocation(d->program, "u_cylinder_count");
    d->u_cone_count         = glGetUniformLocation(d->program, "u_cone_count");
    d->u_torus_count        = glGetUniformLocation(d->program, "u_torus_count");
    d->u_triangle_count     = glGetUniformLocation(d->program, "u_triangle_count");
    d->u_box_count          = glGetUniformLocation(d->program, "u_box_count");
    d->u_sprite_count       = glGetUniformLocation(d->program, "u_sprite_count");
    d->u_heightfield_count  = glGetUniformLocation(d->program, "u_heightfield_count");
    d->u_light_count        = glGetUniformLocation(d->program, "u_light_count");
    d->u_mesh_count         = glGetUniformLocation(d->program, "u_mesh_count");
    d->u_material_count     = glGetUniformLocation(d->program, "u_material_count");
    d->u_sprite_atlas       = glGetUniformLocation(d->program, "u_sprite_atlas");
    d->u_tex_atlas          = glGetUniformLocation(d->program, "u_tex_atlas");
    d->u_have_gbuf          = glGetUniformLocation(d->program, "u_have_gbuf");
    d->u_row_begin          = glGetUniformLocation(d->program, "u_row_begin");
    d->u_row_end            = glGetUniformLocation(d->program, "u_row_end");
    d->u_sbvh_count         = glGetUniformLocation(d->program, "u_sbvh_count");
    d->u_sbvh_node_base     = glGetUniformLocation(d->program, "u_sbvh_node_base");
    d->u_sbvh_ref_base      = glGetUniformLocation(d->program, "u_sbvh_ref_base");
    d->u_blackhole_count    = glGetUniformLocation(d->program, "u_blackhole_count");
    d->u_blackholes         = glGetUniformLocation(d->program, "u_blackholes");
}

static void ensure_output_tex(opengl_backend_data *d, int w, int h) {
    if (d->output_tex && d->tex_w == w && d->tex_h == h) return;
    if (d->output_tex) glDeleteTextures(1, &d->output_tex);
    glGenTextures(1, &d->output_tex);
    glBindTexture(GL_TEXTURE_2D, d->output_tex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
    d->tex_w = w; d->tex_h = h;
}

/* Lazily allocate the three G-buffer textures sized to (w, h). The
 * shader binds these at image units 1/2/3; the host reads them back
 * with glGetTexImage after the dispatch. Resize in place when the
 * render dimensions change. */
static void ensure_gbuf_textures(opengl_backend_data *d, int w, int h) {
    if (d->g_id_tex && d->g_tex_w == w && d->g_tex_h == h) return;
    if (d->g_id_tex)     glDeleteTextures(1, &d->g_id_tex);
    if (d->g_depth_tex)  glDeleteTextures(1, &d->g_depth_tex);
    if (d->g_normal_tex) glDeleteTextures(1, &d->g_normal_tex);

    glGenTextures(1, &d->g_id_tex);
    glBindTexture(GL_TEXTURE_2D, d->g_id_tex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32UI, w, h);

    glGenTextures(1, &d->g_depth_tex);
    glBindTexture(GL_TEXTURE_2D, d->g_depth_tex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32F, w, h);

    glGenTextures(1, &d->g_normal_tex);
    glBindTexture(GL_TEXTURE_2D, d->g_normal_tex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32F, w, h);

    d->g_tex_w = w; d->g_tex_h = h;
}

/* Upload a vector+scalar or vector+0 into a vec4 slot. */
static void set_vec4(float *out, float x, float y, float z, float w) {
    out[0] = x; out[1] = y; out[2] = z; out[3] = w;
}

static void set_mat_ivec4(int32_t *out, int mat) {
    out[0] = (int32_t)mat;
    out[1] = 0;
    out[2] = 0;
    out[3] = 0;
}

/* Upload SSBO and bind it. If count==0, uploads a 1-element zero buffer
 * so the binding is still valid (shader guarded by count uniform). */
static void upload_ssbo(GLuint buf, int binding, const void *data,
                        size_t elem_size, int count) {
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, buf);
    if (count > 0) {
        glBufferData(GL_SHADER_STORAGE_BUFFER,
                     (GLsizeiptr)(elem_size * (size_t)count),
                     data, GL_DYNAMIC_DRAW);
    } else {
        /* 1-byte placeholder so binding is valid */
        static const char zero[16] = {0};
        glBufferData(GL_SHADER_STORAGE_BUFFER, 16, zero, GL_DYNAMIC_DRAW);
    }
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, binding, buf);
}

/* -- Scene upload ----------------------------------------------------- */

static void upload_spheres(opengl_backend_data *d, const scene *s) {
    int n = s->sphere_count;
    gpu_sphere *buf = NULL;
    if (n > 0) {
        buf = malloc(sizeof(gpu_sphere) * (size_t)n);
        for (int i = 0; i < n; i++) {
            set_vec4(buf[i].cr, s->spheres[i].center.x, s->spheres[i].center.y,
                     s->spheres[i].center.z, s->spheres[i].radius);
            set_mat_ivec4(buf[i].mat, s->spheres[i].material);
        }
    }
    upload_ssbo(d->ssbo[1], 1, buf, sizeof(gpu_sphere), n);
    free(buf);
}

static void upload_planes(opengl_backend_data *d, const scene *s) {
    int n = s->plane_count;
    gpu_plane *buf = NULL;
    if (n > 0) {
        buf = malloc(sizeof(gpu_plane) * (size_t)n);
        for (int i = 0; i < n; i++) {
            set_vec4(buf[i].point, s->planes[i].point.x, s->planes[i].point.y,
                     s->planes[i].point.z, 0.0f);
            set_vec4(buf[i].normal, s->planes[i].normal.x, s->planes[i].normal.y,
                     s->planes[i].normal.z, 0.0f);
            set_mat_ivec4(buf[i].mat, s->planes[i].material);
        }
    }
    upload_ssbo(d->ssbo[2], 2, buf, sizeof(gpu_plane), n);
    free(buf);
}

static void upload_discs(opengl_backend_data *d, const scene *s) {
    int n = s->disc_count;
    gpu_disc *buf = NULL;
    if (n > 0) {
        buf = malloc(sizeof(gpu_disc) * (size_t)n);
        for (int i = 0; i < n; i++) {
            set_vec4(buf[i].cr, s->discs[i].center.x, s->discs[i].center.y,
                     s->discs[i].center.z, s->discs[i].radius);
            set_vec4(buf[i].normal, s->discs[i].normal.x, s->discs[i].normal.y,
                     s->discs[i].normal.z, 0.0f);
            set_mat_ivec4(buf[i].mat, s->discs[i].material);
        }
    }
    upload_ssbo(d->ssbo[3], 3, buf, sizeof(gpu_disc), n);
    free(buf);
}

static void upload_cylinders(opengl_backend_data *d, const scene *s) {
    int n = s->cylinder_count;
    gpu_cylinder *buf = NULL;
    if (n > 0) {
        buf = malloc(sizeof(gpu_cylinder) * (size_t)n);
        for (int i = 0; i < n; i++) {
            set_vec4(buf[i].center_hh, s->cylinders[i].center.x,
                     s->cylinders[i].center.y, s->cylinders[i].center.z,
                     s->cylinders[i].half_height);
            set_vec4(buf[i].axis_r, s->cylinders[i].axis.x,
                     s->cylinders[i].axis.y, s->cylinders[i].axis.z,
                     s->cylinders[i].radius);
            set_mat_ivec4(buf[i].mat, s->cylinders[i].material);
        }
    }
    upload_ssbo(d->ssbo[4], 4, buf, sizeof(gpu_cylinder), n);
    free(buf);
}

static void upload_cones(opengl_backend_data *d, const scene *s) {
    int n = s->cone_count;
    gpu_cone *buf = NULL;
    if (n > 0) {
        buf = malloc(sizeof(gpu_cone) * (size_t)n);
        for (int i = 0; i < n; i++) {
            const scene_cone *c = &s->cones[i];
            set_vec4(buf[i].apex_h, c->apex.x, c->apex.y, c->apex.z, c->height);
            set_vec4(buf[i].axis_r, c->axis.x, c->axis.y, c->axis.z, c->radius);
            set_mat_ivec4(buf[i].mat, c->material);
        }
    }
    upload_ssbo(d->ssbo[17], 17, buf, sizeof(gpu_cone), n);
    free(buf);
}

static void upload_toruses(opengl_backend_data *d, const scene *s) {
    int n = s->torus_count;
    gpu_torus *buf = NULL;
    if (n > 0) {
        buf = malloc(sizeof(gpu_torus) * (size_t)n);
        for (int i = 0; i < n; i++) {
            const scene_torus *t = &s->toruses[i];
            set_vec4(buf[i].center_R, t->center.x, t->center.y, t->center.z,
                     t->major_radius);
            set_vec4(buf[i].axis_r,   t->axis.x,   t->axis.y,   t->axis.z,
                     t->minor_radius);
            set_mat_ivec4(buf[i].mat, t->material);
        }
    }
    upload_ssbo(d->ssbo[18], 18, buf, sizeof(gpu_torus), n);
    free(buf);
}

static void upload_triangles(opengl_backend_data *d, const scene *s) {
    /* Explicit triangles + mesh triangles share the same SSBO. Mesh tris
     * carry per-vertex normals + UVs (mat.y = 1) so the shader can do
     * smooth shading and proper UV lookup. Scene tris fill normals with
     * the face normal and zero UVs (mat.y = 0); they always go through
     * the explicit-triangle loop, which uses face shading + planar UV. */
    int mesh_tri_total = 0;
    for (int i = 0; i < s->mesh_count; i++) {
        if (s->meshes[i].index_count >= 3) {
            mesh_tri_total += s->meshes[i].index_count / 3;
        }
    }
    int n = s->triangle_count + mesh_tri_total;

    gpu_triangle *buf = NULL;
    if (n > 0) {
        buf = malloc(sizeof(gpu_triangle) * (size_t)n);
        int w = 0;
        for (int i = 0; i < s->triangle_count; i++, w++) {
            vector p0 = s->triangles[i].v0;
            vector p1 = s->triangles[i].v1;
            vector p2 = s->triangles[i].v2;
            vector e1 = vector_sub(p1, p0);
            vector e2 = vector_sub(p2, p0);
            vector fn = vector_normalize(vector_cross(e1, e2));
            set_vec4(buf[w].v0, p0.x, p0.y, p0.z, 0.0f);
            set_vec4(buf[w].v1, p1.x, p1.y, p1.z, 0.0f);
            set_vec4(buf[w].v2, p2.x, p2.y, p2.z, 0.0f);
            set_vec4(buf[w].n0, fn.x, fn.y, fn.z, 0.0f);
            set_vec4(buf[w].n1, fn.x, fn.y, fn.z, 0.0f);
            set_vec4(buf[w].n2, fn.x, fn.y, fn.z, 0.0f);
            buf[w].mat[0] = (int32_t)s->triangles[i].material;
            buf[w].mat[1] = 0;  /* face-shaded scene tri */
            buf[w].mat[2] = 0;
            buf[w].mat[3] = 0;
        }
        for (int i = 0; i < s->mesh_count; i++) {
            const scene_mesh *m = &s->meshes[i];
            if (m->index_count < 3 || !m->indices || !m->vertices) continue;
            int tri_count = m->index_count / 3;
            for (int t = 0; t < tri_count; t++, w++) {
                uint32_t i0 = m->indices[t * 3 + 0];
                uint32_t i1 = m->indices[t * 3 + 1];
                uint32_t i2 = m->indices[t * 3 + 2];
                if ((int)i0 >= m->vertex_count ||
                    (int)i1 >= m->vertex_count ||
                    (int)i2 >= m->vertex_count) {
                    /* Malformed: zero everything so degenerate-det rejects. */
                    set_vec4(buf[w].v0, 0, 0, 0, 0);
                    set_vec4(buf[w].v1, 0, 0, 0, 0);
                    set_vec4(buf[w].v2, 0, 0, 0, 0);
                    set_vec4(buf[w].n0, 0, 0, 0, 0);
                    set_vec4(buf[w].n1, 0, 0, 0, 0);
                    set_vec4(buf[w].n2, 0, 0, 0, 0);
                    buf[w].mat[0] = 0; buf[w].mat[1] = 0;
                    buf[w].mat[2] = 0; buf[w].mat[3] = 0;
                    continue;
                }
                const scene_vertex *sv0 = &m->vertices[i0];
                const scene_vertex *sv1 = &m->vertices[i1];
                const scene_vertex *sv2 = &m->vertices[i2];
                set_vec4(buf[w].v0, sv0->position.x, sv0->position.y, sv0->position.z, sv0->u);
                set_vec4(buf[w].v1, sv1->position.x, sv1->position.y, sv1->position.z, sv1->u);
                set_vec4(buf[w].v2, sv2->position.x, sv2->position.y, sv2->position.z, sv2->u);
                set_vec4(buf[w].n0, sv0->normal.x, sv0->normal.y, sv0->normal.z, sv0->v);
                set_vec4(buf[w].n1, sv1->normal.x, sv1->normal.y, sv1->normal.z, sv1->v);
                set_vec4(buf[w].n2, sv2->normal.x, sv2->normal.y, sv2->normal.z, sv2->v);
                buf[w].mat[0] = (int32_t)m->material_index;
                buf[w].mat[1] = 1;  /* mesh tri: per-vertex normals + UVs valid */
                buf[w].mat[2] = 0;
                buf[w].mat[3] = 0;
            }
        }
    }
    upload_ssbo(d->ssbo[5], 5, buf, sizeof(gpu_triangle), n);
    free(buf);
}

/* Per-mesh BVH + descriptor upload. Assumes upload_triangles has the same
 * per-mesh layout: explicit triangles [0..triangle_count), then each mesh's
 * triangles concatenated in mesh iteration order. Mesh BVHs are built by
 * the CPU (rt_scene_build_accel) and stored in mesh->accel — we just
 * concatenate them into a single SSBO and record per-mesh offsets.
 *
 * world_inv comes from the shared rt_scene_accel and is used by the
 * shader to push rays into mesh-local space (matches the CPU path). */
static void copy_bvh_nodes(gpu_bvh_node *dst, const rt_bvh_node *src, int count) {
    for (int k = 0; k < count; k++) {
        set_vec4(dst[k].aabb_min, src[k].aabb_min[0], src[k].aabb_min[1], src[k].aabb_min[2], 0.0f);
        set_vec4(dst[k].aabb_max, src[k].aabb_max[0], src[k].aabb_max[1], src[k].aabb_max[2], 0.0f);
        dst[k].info[0] = src[k].tri_start;
        dst[k].info[1] = src[k].tri_count;
        dst[k].info[2] = src[k].second_child_offset;
        dst[k].info[3] = 0;
    }
}

/* Mesh BVH nodes first, then `sbvh`'s nodes (if any) from *sbvh_base. */
static void upload_meshes(opengl_backend_data *d, const scene *s,
                          const mat4 *mesh_world_inv,
                          const rt_scene_bvh *sbvh, int *sbvh_base) {
    int n = s->mesh_count;

    int bvh_total = 0;
    for (int i = 0; i < n; i++) {
        bvh_total += s->meshes[i].accel_count;
    }
    *sbvh_base = bvh_total;
    int sbvh_nodes = sbvh ? sbvh->node_count : 0;
    int node_total = bvh_total + sbvh_nodes;
    gpu_bvh_node *nodes = NULL;
    if (node_total > 0) {
        nodes = malloc(sizeof(gpu_bvh_node) * (size_t)node_total);
        if (!nodes) { node_total = 0; *sbvh_base = -1; }
    }

    gpu_mesh     *meta  = NULL;
    mat4 ident = mat4_identity();
    if (n > 0) {
        meta = malloc(sizeof(gpu_mesh) * (size_t)n);
        int tri_cursor = s->triangle_count;   /* mesh tris follow explicit tris */
        int node_cursor = 0;
        for (int i = 0; i < n; i++) {
            const scene_mesh *m = &s->meshes[i];
            int tri_count = (m->index_count >= 3) ? (m->index_count / 3) : 0;

            meta[i].bounds[0] = m->bounds_center.x;
            meta[i].bounds[1] = m->bounds_center.y;
            meta[i].bounds[2] = m->bounds_center.z;
            meta[i].bounds[3] = m->bounds_radius;
            meta[i].info[0]   = node_cursor;
            meta[i].info[1]   = nodes ? m->accel_count : 0;  /* 0 = linear tris */
            meta[i].info[2]   = tri_cursor;
            meta[i].info[3]   = tri_count;

            const mat4 *wi = mesh_world_inv ? &mesh_world_inv[i] : &ident;
            for (int r = 0; r < 4; r++) {
                meta[i].wi0[r] = wi->m[ 0 + r];
                meta[i].wi1[r] = wi->m[ 4 + r];
                meta[i].wi2[r] = wi->m[ 8 + r];
                meta[i].wi3[r] = wi->m[12 + r];
            }

            if (nodes && m->accel && m->accel_count > 0) {
                copy_bvh_nodes(&nodes[node_cursor], (const rt_bvh_node *)m->accel,
                               m->accel_count);
                node_cursor += m->accel_count;
            }
            tri_cursor += tri_count;
        }
    }

    if (nodes && sbvh_nodes > 0)
        copy_bvh_nodes(&nodes[bvh_total], sbvh->nodes, sbvh_nodes);

    upload_ssbo(d->ssbo[15], 15, meta,  sizeof(gpu_mesh),     n);
    upload_ssbo(d->ssbo[16], 16, nodes, sizeof(gpu_bvh_node), node_total);
    free(meta); free(nodes);
}

static void upload_boxes(opengl_backend_data *d, const scene *s) {
    int n = s->box_count;
    gpu_box *buf = NULL;
    if (n > 0) {
        buf = malloc(sizeof(gpu_box) * (size_t)n);
        for (int i = 0; i < n; i++) {
            const scene_box *b = &s->boxes[i];
            set_vec4(buf[i].center, b->center.x,       b->center.y,       b->center.z,       0.0f);
            set_vec4(buf[i].he,     b->half_extents.x, b->half_extents.y, b->half_extents.z, 0.0f);
            set_vec4(buf[i].ux,     b->ux.x,           b->ux.y,           b->ux.z,           0.0f);
            set_vec4(buf[i].uy,     b->uy.x,           b->uy.y,           b->uy.z,           0.0f);
            set_vec4(buf[i].uz,     b->uz.x,           b->uz.y,           b->uz.z,           0.0f);
            set_mat_ivec4(buf[i].mat, b->material);
        }
    }
    upload_ssbo(d->ssbo[6], 6, buf, sizeof(gpu_box), n);
    free(buf);
}

static void upload_lights(opengl_backend_data *d, const scene *s) {
    int n = s->light_count;
    gpu_light *buf = NULL;
    if (n > 0) {
        buf = malloc(sizeof(gpu_light) * (size_t)n);
        for (int i = 0; i < n; i++) {
            set_vec4(buf[i].dir_int, s->lights[i].direction.x,
                     s->lights[i].direction.y, s->lights[i].direction.z,
                     s->lights[i].intensity);
            buf[i].flags[0] = s->lights[i].casts_shadows ? 1 : 0;
            buf[i].flags[1] = buf[i].flags[2] = buf[i].flags[3] = 0;
        }
    }
    upload_ssbo(d->ssbo[8], 8, buf, sizeof(gpu_light), n);
    free(buf);
}

/* Black holes go in a fixed-size uniform array (see the shader). Extras
 * past RT_GL_MAX_BLACKHOLES are dropped with a one-time warning. */
static void upload_blackholes(opengl_backend_data *d, const scene *s) {
    int n = s->blackhole_count;
    if (n > RT_GL_MAX_BLACKHOLES) {
        if (!d->warned_blackhole_overflow) {
            fprintf(stderr, "rt_opengl: scene has %d black holes, only the "
                            "first %d are rendered\n",
                    n, RT_GL_MAX_BLACKHOLES);
            d->warned_blackhole_overflow = 1;
        }
        n = RT_GL_MAX_BLACKHOLES;
    }
    float buf[RT_GL_MAX_BLACKHOLES * 4];
    for (int i = 0; i < n; i++) {
        set_vec4(&buf[i * 4], s->blackholes[i].center.x,
                 s->blackholes[i].center.y, s->blackholes[i].center.z,
                 s->blackholes[i].mass);
    }
    glUniform1i(d->u_blackhole_count, n);
    if (n > 0) glUniform4fv(d->u_blackholes, n, buf);
}

static void upload_materials(opengl_backend_data *d, const scene *s) {
    int n = s->material_count;
    gpu_material *buf = NULL;
    if (n > 0) {
        buf = malloc(sizeof(gpu_material) * (size_t)n);
        for (int i = 0; i < n; i++) {
            const scene_material *m = &s->materials[i];
            buf[i].albedo[0]  = (float)m->albedo.r  / 255.0f;
            buf[i].albedo[1]  = (float)m->albedo.g  / 255.0f;
            buf[i].albedo[2]  = (float)m->albedo.b  / 255.0f;
            buf[i].albedo[3]  = m->bump.time;
            buf[i].albedo2[0] = (float)m->tex.color2.r / 255.0f;
            buf[i].albedo2[1] = (float)m->tex.color2.g / 255.0f;
            buf[i].albedo2[2] = (float)m->tex.color2.b / 255.0f;
            buf[i].albedo2[3] = (float)m->bump.kind;
            buf[i].kind[0] = (int32_t)m->tex.kind;
            buf[i].kind[1] = (int32_t)m->tex.index;
            buf[i].kind[2] = m->unlit ? 1 : 0;
            buf[i].kind[3] = m->no_shadow ? 1 : 0;
            buf[i].scale[0] = m->tex.scale;
            buf[i].scale[1] = m->reflectivity;
            buf[i].scale[2] = m->bump.strength;
            buf[i].scale[3] = m->bump.scale;
            memcpy(buf[i].world_to_obj, m->world_to_obj.m, sizeof(m->world_to_obj.m));
        }
    }
    upload_ssbo(d->ssbo[13], 13, buf, sizeof(gpu_material), n);
    free(buf);
}

/* Textures: metadata SSBO + 2D texture array atlas (one layer per texture).
 * Smaller textures are padded within their layer; shader uses ivec size
 * from SSBO to clamp integer sampling. */
static void upload_textures(opengl_backend_data *d, const scene *s) {
    int n = s->texture_count;

    int max_w = 1, max_h = 1;
    for (int i = 0; i < n; i++) {
        if (s->textures[i].width  > max_w) max_w = s->textures[i].width;
        if (s->textures[i].height > max_h) max_h = s->textures[i].height;
    }
    int total = (n > 0) ? n : 1;

    gpu_texture *buf = NULL;
    if (n > 0) {
        buf = malloc(sizeof(gpu_texture) * (size_t)n);
        for (int i = 0; i < n; i++) {
            buf[i].size[0] = s->textures[i].width;
            buf[i].size[1] = s->textures[i].height;
            buf[i].size[2] = 0;
            buf[i].size[3] = 0;
        }
    }
    upload_ssbo(d->ssbo[14], 14, buf, sizeof(gpu_texture), n);
    free(buf);

    /* All atlas binds happen on unit 1 so we don't clobber the sprite
     * atlas that upload_sprites just bound to unit 0. */
    glActiveTexture(GL_TEXTURE1);

    if (!d->tex_atlas || d->tex_atlas_w != max_w || d->tex_atlas_h != max_h
        || d->tex_atlas_layers != total) {
        if (d->tex_atlas) glDeleteTextures(1, &d->tex_atlas);
        glGenTextures(1, &d->tex_atlas);
        glBindTexture(GL_TEXTURE_2D_ARRAY, d->tex_atlas);
        glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_RGBA8, max_w, max_h, total);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        d->tex_atlas_w = max_w;
        d->tex_atlas_h = max_h;
        d->tex_atlas_layers = total;
    } else {
        glBindTexture(GL_TEXTURE_2D_ARRAY, d->tex_atlas);
    }

    for (int i = 0; i < n; i++) {
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, i,
                        s->textures[i].width, s->textures[i].height, 1,
                        GL_BGRA, GL_UNSIGNED_BYTE, s->textures[i].pixels);
    }

    glUniform1i(d->u_tex_atlas, 1);
}

/* Sprites: (re)build a texture array containing all frames, and an SSBO
 * describing which frames belong to each sprite. All frames are stored
 * at a common size (the max width/height across all frames); smaller
 * frames are padded with transparent. */
static void upload_sprites(opengl_backend_data *d, const scene *s) {
    int n = s->sprite_count;

    /* Build SSBO + atlas */
    int max_w = 1, max_h = 1, total_frames = 0;
    for (int i = 0; i < n; i++) {
        for (int f = 0; f < s->sprites[i].frame_count; f++) {
            const scene_frame *fr = &s->sprites[i].frames[f];
            if (fr->width  > max_w) max_w = fr->width;
            if (fr->height > max_h) max_h = fr->height;
        }
        total_frames += s->sprites[i].frame_count;
    }
    if (total_frames < 1) total_frames = 1;

    gpu_sprite *buf = NULL;
    if (n > 0) {
        buf = malloc(sizeof(gpu_sprite) * (size_t)n);
        int layer = 0;
        for (int i = 0; i < n; i++) {
            set_vec4(buf[i].position_w,
                     s->sprites[i].position.x, s->sprites[i].position.y,
                     s->sprites[i].position.z, s->sprites[i].width);
            set_vec4(buf[i].direction_h,
                     s->sprites[i].direction.x, s->sprites[i].direction.y,
                     s->sprites[i].direction.z, s->sprites[i].height);
            buf[i].frame_info[0] = s->sprites[i].frame_count;
            buf[i].frame_info[1] = layer;
            buf[i].frame_info[2] = (s->sprites[i].frame_count > 0)
                ? s->sprites[i].frames[0].width  : 1;
            buf[i].frame_info[3] = (s->sprites[i].frame_count > 0)
                ? s->sprites[i].frames[0].height : 1;
            layer += s->sprites[i].frame_count;
        }
    }
    upload_ssbo(d->ssbo[7], 7, buf, sizeof(gpu_sprite), n);
    free(buf);

    /* Atlas: reallocate if size grew */
    if (!d->sprite_atlas || d->atlas_w != max_w || d->atlas_h != max_h
        || d->atlas_layers != total_frames) {
        if (d->sprite_atlas) glDeleteTextures(1, &d->sprite_atlas);
        glGenTextures(1, &d->sprite_atlas);
        glBindTexture(GL_TEXTURE_2D_ARRAY, d->sprite_atlas);
        glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_RGBA8, max_w, max_h, total_frames);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        d->atlas_w = max_w;
        d->atlas_h = max_h;
        d->atlas_layers = total_frames;
    } else {
        glBindTexture(GL_TEXTURE_2D_ARRAY, d->sprite_atlas);
    }

    /* Upload frames. ARGB8888 (uint32) matches GL_BGRA on little-endian. */
    int layer = 0;
    for (int i = 0; i < n; i++) {
        for (int f = 0; f < s->sprites[i].frame_count; f++) {
            const scene_frame *fr = &s->sprites[i].frames[f];
            glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, layer,
                            fr->width, fr->height, 1,
                            GL_BGRA, GL_UNSIGNED_BYTE, fr->pixels);
            layer++;
        }
    }
    /* Bind atlas to texture unit 0 */
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, d->sprite_atlas);
    glUniform1i(d->u_sprite_atlas, 0);
}

/* Heightfields: pack metadata into one SSBO and concatenate
 * heights / normals / colors into a single uint SSBO (heights and
 * normals are stored as raw float bits; colors are uint channels).
 * Keeping the data in one block lets us stay under
 * GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS (commonly 16). */
/* hf_data also carries the scene BVH's leaf refs, appended after the
 * heightfield data from *sbvh_ref_base (-1 if they couldn't be stored). */
static void upload_heightfields(opengl_backend_data *d, const scene *s,
                                const rt_scene_bvh *sbvh, int *sbvh_ref_base) {
    int n = s->heightfield_count;

    int total_verts = 0;   /* sum of rows*cols */
    int total_cells = 0;   /* sum of (rows-1)*(cols-1) */
    for (int i = 0; i < n; i++) {
        total_verts += s->heightfields[i].rows * s->heightfields[i].cols;
        total_cells += (s->heightfields[i].rows - 1) * (s->heightfields[i].cols - 1);
    }

    /* Layout in hf_data (uint indices):
     *   [0, total_verts)                               heights (float bits)
     *   [total_verts, total_verts + total_verts*3)     normals (float bits)
     *   [total_verts + total_verts*3, total_uints)     colors  (0..255) */
    int normals_base = total_verts;
    int colors_base  = total_verts + total_verts * 3;
    int hf_uints     = colors_base + total_cells * 3;
    int sbvh_refs    = sbvh ? sbvh->prim_count : 0;
    int total_uints  = hf_uints + sbvh_refs;

    gpu_heightfield *meta = NULL;
    uint32_t *data = NULL;
    if (total_uints > 0) {
        data = malloc(sizeof(uint32_t) * (size_t)total_uints);
        if (!data) total_uints = 0;
    }
    *sbvh_ref_base = (data && sbvh_refs > 0) ? hf_uints : -1;
    if (data && sbvh_refs > 0)
        memcpy(&data[hf_uints], sbvh->prims, sizeof(uint32_t) * (size_t)sbvh_refs);

    if (n > 0 && data) {
        meta = malloc(sizeof(gpu_heightfield) * (size_t)n);
        int h_off = 0, n_off = 0, c_off = 0;
        for (int i = 0; i < n; i++) {
            const scene_heightfield *hf = &s->heightfields[i];
            int verts = hf->rows * hf->cols;
            int cells = (hf->rows - 1) * (hf->cols - 1);

            set_vec4(meta[i].origin_world, hf->origin_x, hf->origin_z,
                     hf->world_width, hf->world_depth);
            set_vec4(meta[i].grid, (float)hf->rows, (float)hf->cols,
                     hf->max_height, 0.0f);
            /* Offsets are absolute indices into hf_data. */
            meta[i].offsets[0] = h_off;
            meta[i].offsets[1] = normals_base + n_off;
            meta[i].offsets[2] = colors_base  + c_off;
            meta[i].offsets[3] = (int32_t)hf->material;  /* -1 = raw cell colors */

            /* float bits → uint slots; std430 makes float and uint share
             * the same 4-byte layout, so memcpy is a valid reinterpretation. */
            memcpy(&data[h_off],
                   hf->heights, sizeof(float) * (size_t)verts);
            memcpy(&data[normals_base + n_off],
                   hf->normals, sizeof(float) * (size_t)verts * 3);
            /* Expand uint8 color bytes to uint32 for std430 alignment. */
            for (int k = 0; k < cells * 3; k++) {
                data[colors_base + c_off + k] = (uint32_t)hf->colors[k];
            }

            h_off += verts;
            n_off += verts * 3;
            c_off += cells * 3;
        }
    }

    upload_ssbo(d->ssbo[9],  9,  meta, sizeof(gpu_heightfield), meta ? n : 0);
    upload_ssbo(d->ssbo[10], 10, data, sizeof(uint32_t),        total_uints);

    free(meta); free(data);
}

/* -- Vtable ----------------------------------------------------------- */

static void opengl_destroy(rt_renderer *r) {
    opengl_backend_data *d = r->backend_data;
    if (d) {
        if (d->program)      glDeleteProgram(d->program);
        if (d->read_fbo)     glDeleteFramebuffers(1, &d->read_fbo);
        if (d->output_tex)   glDeleteTextures(1, &d->output_tex);
        if (d->g_id_tex)     glDeleteTextures(1, &d->g_id_tex);
        if (d->g_depth_tex)  glDeleteTextures(1, &d->g_depth_tex);
        if (d->g_normal_tex) glDeleteTextures(1, &d->g_normal_tex);
        if (d->sprite_atlas) glDeleteTextures(1, &d->sprite_atlas);
        if (d->tex_atlas)    glDeleteTextures(1, &d->tex_atlas);
        for (int i = 0; i < 19; i++) {
            if (d->ssbo[i]) glDeleteBuffers(1, &d->ssbo[i]);
        }
        rt_scene_accel_dispose(&d->accel);
        rt_scene_bvh_free(&d->sbvh);
        free(d->scratch);
        free(d);
    }
    free(r);
}

static int grow_scratch(opengl_backend_data *d, size_t need) {
    if (d->scratch_size >= need) return 1;
    void *grown = realloc(d->scratch, need);
    if (!grown) return 0;
    d->scratch = grown;
    d->scratch_size = need;
    return 1;
}

/* Read rows [y0, y1) of a texture back (all of them for a full frame).
 * The texture is attached to a read framebuffer and the rows taken with
 * glReadPixels (row 0 of the texture is row 0 of the frame): glGetTexImage
 * has no sub-rectangle form before GL 4.5, and on NVIDIA it measured
 * slower even for whole frames. If the framebuffer read fails it falls
 * back to glGetTexImage of the whole texture. dst is the full-frame
 * buffer; texel_size is bytes per texel as returned; dst_texel_size is
 * bytes per pixel in dst (they differ only for normals, rgba32f on the
 * GPU and xyz floats on the host). */
static void read_texture_rows(opengl_backend_data *d, GLuint tex, GLenum format,
                              GLenum type, size_t texel_size, int w, int h,
                              int y0, int y1, void *dst, size_t dst_texel_size) {
    glBindTexture(GL_TEXTURE_2D, tex);
    uint8_t *out = dst;
    size_t rows = (size_t)(y1 - y0), first = (size_t)y0 * (size_t)w;
    int direct = texel_size == dst_texel_size;

    if (direct || grow_scratch(d, rows * (size_t)w * texel_size)) {
        void *target = direct ? out + first * texel_size : d->scratch;
        while (glGetError() != GL_NO_ERROR) {}
        GLint prev = 0;
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prev);
        if (!d->read_fbo) glGenFramebuffers(1, &d->read_fbo);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, d->read_fbo);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_2D, tex, 0);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        glReadPixels(0, y0, w, y1 - y0, format, type, target);
        int ok = glGetError() == GL_NO_ERROR;
        glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)prev);
        if (ok) {
            if (!direct) {
                const uint8_t *src = d->scratch;
                for (size_t i = 0; i < rows * (size_t)w; i++)
                    memcpy(out + (first + i) * dst_texel_size, src + i * texel_size,
                           dst_texel_size);
            }
            return;
        }
    }

    if (direct && y0 == 0 && y1 == h) {
        glGetTexImage(GL_TEXTURE_2D, 0, format, type, dst);
        return;
    }
    if (!grow_scratch(d, (size_t)w * (size_t)h * texel_size)) return;
    glGetTexImage(GL_TEXTURE_2D, 0, format, type, d->scratch);
    const uint8_t *src = d->scratch;
    if (direct) {
        size_t row = (size_t)w * texel_size;
        memcpy(out + (size_t)y0 * row, src + (size_t)y0 * row, (size_t)(y1 - y0) * row);
    } else {
        for (size_t i = (size_t)y0 * (size_t)w; i < (size_t)y1 * (size_t)w; i++)
            memcpy(out + i * dst_texel_size, src + i * texel_size, dst_texel_size);
    }
}

static int opengl_render_band(rt_renderer *r,
                              const scene *scene_in,
                              const scene_camera *camera,
                              const rt_viewport *viewport,
                              uint32_t *pixels,
                              rt_gbuffer *gbuf,
                              int y0, int y1, unsigned flags) {
    opengl_backend_data *d = r->backend_data;
    int w = viewport->width;
    int h = viewport->height;

    /* Skinning rewrites mesh vertex buffers and BVHs; rest of the path
     * treats the scene as read-only (matches the CPU contract). With
     * RT_RENDER_PREPARED the caller already skinned this frame. */
    scene *scn = (scene *)(uintptr_t)scene_in;
    const mat4 *mesh_world_inv = NULL;
    int skin = !(flags & RT_RENDER_PREPARED);
    if (rt_scene_accel_resolve_ex(&d->accel, scn, skin) && scn->mesh_count > 0) {
        mesh_world_inv = d->accel.mesh_world_inv;
    }

    ensure_output_tex(d, w, h);
    if (gbuf) ensure_gbuf_textures(d, w, h);

    glUseProgram(d->program);
    glBindImageTexture(0, d->output_tex, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
    glUniform1i(d->u_have_gbuf, gbuf ? 1 : 0);
    if (gbuf) {
        glBindImageTexture(1, d->g_id_tex,     0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R32UI);
        glBindImageTexture(2, d->g_depth_tex,  0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R32F);
        glBindImageTexture(3, d->g_normal_tex, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);
    }

    upload_spheres(d, scn);
    upload_planes(d, scn);
    upload_discs(d, scn);
    upload_cylinders(d, scn);
    upload_cones(d, scn);
    upload_toruses(d, scn);
    upload_triangles(d, scn);
    /* Scene BVH. The GPU path has no portal support, so it treats portal
     * spheres as plain spheres — but the builder leaves those out (the
     * CPU tests them linearly), so a frame with any falls back to the
     * linear scan rather than lose them. */
    const rt_scene_bvh *sbvh = NULL;
    if (d->use_bvh) {
        int portal = 0;
        for (int i = 0; i < scn->sphere_count && !portal; i++)
            portal = rt_sbvh_sphere_is_linear(&scn->spheres[i]);
        if (!portal && rt_scene_bvh_build(&d->sbvh, scn) && d->sbvh.prim_count > 0)
            sbvh = &d->sbvh;
    }
    int sbvh_node_base = -1, sbvh_ref_base = -1;
    upload_meshes(d, scn, mesh_world_inv, sbvh, &sbvh_node_base);
    upload_boxes(d, scn);
    upload_sprites(d, scn);         /* must run before sprite atlas bind */
    upload_lights(d, scn);
    upload_blackholes(d, scn);
    upload_heightfields(d, scn, sbvh, &sbvh_ref_base);
    int sbvh_count = (sbvh && sbvh_node_base >= 0 && sbvh_ref_base >= 0)
                   ? sbvh->prim_count : 0;
    upload_materials(d, scn);
    upload_textures(d, scn);

    vector origin, forward, right, up;
    scene_camera_get_basis(camera, &origin, &forward, &right, &up);

    glUniform3f(d->u_cam_origin,  origin.x,  origin.y,  origin.z);
    glUniform3f(d->u_cam_forward, forward.x, forward.y, forward.z);
    glUniform3f(d->u_cam_right,   right.x,   right.y,   right.z);
    glUniform3f(d->u_cam_up,      up.x,      up.y,      up.z);
    glUniform1f(d->u_fov,         viewport->fov);
    glUniform1f(d->u_ambient,     scn->ambient);
    glUniform3f(d->u_bg_color,
                (float)scn->background.r / 255.0f,
                (float)scn->background.g / 255.0f,
                (float)scn->background.b / 255.0f);
    glUniform1i(d->u_bg_tex_index,      scn->background_tex_index);
    glUniform1i(d->u_sphere_count,      scn->sphere_count);
    glUniform1i(d->u_plane_count,       scn->plane_count);
    glUniform1i(d->u_disc_count,        scn->disc_count);
    glUniform1i(d->u_cylinder_count,    scn->cylinder_count);
    glUniform1i(d->u_cone_count,        scn->cone_count);
    glUniform1i(d->u_torus_count,       scn->torus_count);
    /* The triangle SSBO still holds explicit + mesh triangles, but only
     * explicit ones are scanned linearly here; mesh triangles are reached
     * through the per-mesh BVH traversal below. */
    glUniform1i(d->u_triangle_count,    scn->triangle_count);
    glUniform1i(d->u_mesh_count,        scn->mesh_count);
    glUniform1i(d->u_box_count,         scn->box_count);
    glUniform1i(d->u_sprite_count,      scn->sprite_count);
    glUniform1i(d->u_heightfield_count, scn->heightfield_count);
    glUniform1i(d->u_light_count,       scn->light_count);
    glUniform1i(d->u_material_count,    scn->material_count);
    glUniform1i(d->u_sbvh_count,        sbvh_count);
    glUniform1i(d->u_sbvh_node_base,    sbvh_count ? sbvh_node_base : 0);
    glUniform1i(d->u_sbvh_ref_base,     sbvh_count ? sbvh_ref_base : 0);
    glUniform1i(d->u_row_begin,         y0);
    glUniform1i(d->u_row_end,           y1);

    glDispatchCompute((GLuint)((w + 15) / 16), (GLuint)((y1 - y0 + 15) / 16), 1);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT |
                    GL_TEXTURE_UPDATE_BARRIER_BIT);

    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    read_texture_rows(d, d->output_tex, GL_BGRA, GL_UNSIGNED_BYTE, 4, w, h,
                      y0, y1, pixels, 4);

    if (gbuf) {
        /* Read each G-buffer channel back to the host arrays the caller
         * passed in. The normal texture is rgba32f because rgb32f isn't
         * a legal image-binding format, so its unused .w is dropped. */
        if (gbuf->object_id)
            read_texture_rows(d, d->g_id_tex, GL_RED_INTEGER, GL_UNSIGNED_INT, 4,
                              w, h, y0, y1, gbuf->object_id, 4);
        if (gbuf->depth)
            read_texture_rows(d, d->g_depth_tex, GL_RED, GL_FLOAT, 4,
                              w, h, y0, y1, gbuf->depth, 4);
        if (gbuf->normal)
            read_texture_rows(d, d->g_normal_tex, GL_RGBA, GL_FLOAT, 16,
                              w, h, y0, y1, gbuf->normal, 12);
    }
    return 0;
}

static void opengl_render(rt_renderer *r,
                          const scene *scene_in,
                          const scene_camera *camera,
                          const rt_viewport *viewport,
                          uint32_t *pixels,
                          rt_gbuffer *gbuf) {
    (void)opengl_render_band(r, scene_in, camera, viewport, pixels, gbuf,
                             0, viewport->height, 0);
}

static const char *opengl_name(const rt_renderer *r) {
    (void)r;
    return "OpenGL";
}

rt_renderer *rt_opengl_renderer_create(void) {
    if (!check_gl_context()) return NULL;
    if (!gl_compat_has_compute()) {
        /* Windows: gl_compat_init() wasn't called before creating this
         * renderer, or the driver lacks a GL 4.3 entry point. Decline so
         * callers fall back to the CPU backend instead of calling NULL. */
        fprintf(stderr, "rt_opengl: GL 4.3 entry points not loaded "
                        "(call gl_compat_init first)\n");
        return NULL;
    }

    rt_renderer *r = calloc(1, sizeof(*r));
    if (!r) return NULL;

    opengl_backend_data *d = calloc(1, sizeof(*d));
    if (!d) { free(r); return NULL; }

    d->program = create_compute_program(RAYTRACE_SHADER_SOURCE);
    if (!d->program) { free(d); free(r); return NULL; }

    cache_uniform_locs(d);
    glGenBuffers(19, d->ssbo);
    const char *bvh_env = getenv("RT_GPU_BVH");
    d->use_bvh = !(bvh_env && bvh_env[0] == '0');

    r->destroy_fn   = opengl_destroy;
    r->render_fn    = opengl_render;
    r->render_band_fn = opengl_render_band;
    r->needs_creator_thread = 1;   /* the GL context is bound to it */
    r->name_fn      = opengl_name;
    r->backend_data = d;
    return r;
}

#endif /* RT_HAVE_OPENGL_BACKEND */
