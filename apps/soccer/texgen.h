#ifndef SOCCER_TEXGEN_H
#define SOCCER_TEXGEN_H

#include <stdint.h>
#include "vector.h"
#include "flags.h"
#include "match.h"
#include "kit.h"

/* Procedural textures. The raytracer maps an image texture on a sphere
 * with a fixed world-space equirectangular projection (it ignores the
 * material's world_to_obj for images), so a sphere that turns or rolls
 * is shown by re-baking its small texture each frame:
 *   - players roll: each texel's world direction is turned into the
 *     sphere's body frame and looked up in its body-space flag image;
 *   - the ball rolls too, but each texel is classified against the
 *     ball's 32 panels directly (no image needed).
 * 8192 texels per sphere — about a millisecond for the whole match. */

#define SPHERE_TEX_W 128
#define SPHERE_TEX_H 64

/* Body-space flag sphere: the flag is wrapped twice around so each
 * hemisphere shows it whole, centred on body +x (the facing direction). */
void tex_flag_sphere(uint32_t *out, const country *c);

/* Body-space chest sphere for the figures: the shirt's pattern, and the
 * shirt number on the back (body -x). */
void tex_kit_sphere(uint32_t *out, const kit *k, int number);

/* World-space copy of a body-space sphere texture for a sphere whose body
 * x / y / z axes are `axes` in world space. */
void tex_rotated(uint32_t *out, const uint32_t *body, const vector axes[3]);

/* Classic 12-pentagon / 20-hexagon ball, oriented by `axes` (the ball's
 * body x / y / z axes in world space). */
void tex_ball(uint32_t *out, const vector axes[3]);

/* Pitch markings + mowing stripes for the top face of the field box.
 * The box's top face is mapped u = local x, v = local z with the image
 * repeating every `span` metres; the texture is span x span with the
 * box centre at texel (0, 0). Returns the side length in texels. */
int  tex_pitch_size(void);
void tex_pitch(uint32_t *out, int size, const pitch *p, float span);

#endif
