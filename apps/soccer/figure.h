#ifndef SOCCER_FIGURE_H
#define SOCCER_FIGURE_H

#include "scene.h"
#include "kit.h"

/* Sphere-skeleton players ("vector man" look): 15 loose spheres per
 * player, drawn instead of the single flag sphere when figures are on
 * (--figures / F). Purely visual: physics, AI and ball control still use
 * the one collision sphere. anim.c decides the pose; this file turns a
 * pose into spheres. */

/* A pose: joint angles in degrees. Legs and arms swing from hanging
 * straight down, forward positive; a knee bends the shin back, an elbow
 * the forearm forward; splay lifts an arm out sideways. lean pitches the
 * upper body forward. pitch / roll tip the whole body (forward / to its
 * right) around the hips; lift raises it off the grass (m). Index 0 is
 * the left limb, 1 the right. */
typedef struct {
    float lean;
    float hip[2], knee[2];
    float shoulder[2], elbow[2], splay[2];
    float pitch, roll, lift;
} figure_pose;

figure_pose figure_pose_lerp(const figure_pose *a, const figure_pose *b, float t);

/* Material ids for one kit, added to the scene for this frame. Sleeves
 * are the shoulders and elbows, socks the knees. The chest wears the
 * shirt's pattern and number: its texture is per player (and turns with
 * the player), so its material is passed to figure_add separately. */
typedef struct { int head, sleeve[2], shorts, socks, hands, boots; } figure_kit;

figure_kit figure_kit_add(scene *s, const kit *k, int keeper);

/* The player's spheres, feet on the grass (or `lift` above it) at (x, z),
 * facing `heading` (yaw, radians; 0 = +x). */
void figure_add(scene *s, const figure_pose *p, const figure_kit *kit, int chest_material,
                float x, float z, float heading);

/* Fouled: the spheres burst apart along `dir` (xz, unit) from the figure
 * standing at (hx, hz) facing `hheading`, bounce off the grass and off
 * each other and roll until still (`t` s after the foul), and,
 * as `back` goes 0 -> 1, fly back together into `p` at (x, z) facing
 * `heading` (where the player is now, e.g. moved onto the free-kick
 * spot). Worked out from t and back alone (each sphere's flight is re-run
 * from the start, seeded by `seed`), so a replay scatters the same way. */
void figure_add_scattered(scene *s, const figure_pose *p, const figure_kit *kit, int chest_material,
                          float x, float z, float heading, float hx, float hz, float hheading,
                          float t, float back, vector dir, unsigned seed);

#endif
