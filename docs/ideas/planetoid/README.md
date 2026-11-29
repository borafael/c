# planetoid

A first-person shooter played on **little planets**. You carry a gun that fires physical spheres, the way Ricochet does. But the arena isn't a floor with walls. It's a cluster of small planetoids, each with its own gravity. Jump near one and it **captures** you: your "down" swings toward its centre and you walk around it. Jump again to leave. You hop from planet to planet to hunt enemies, which are spheres that shoot spheres back.

**This is a game-concept seed**, the sibling of `apps/ricochet` (a working prototype). It reuses the same renderer (`libs/raytrace`) and physics (`libs/physics`), and mostly the same kind of content: everything on screen is a sphere.

## The pitch

- **Walk a world you can see the whole of.** A planetoid is 5–30 m across, so the horizon is a few metres away. Enemies come over the curve at you, and you can circle a planet to flank one.
- **Jumping is travel.** A jump is either a hop on the planet you're on, or a launch to another one. While you hold jump you see the predicted arc, and each planet's capture zone shows as a faint halo.
- **Your shots bend.** Balls feel the same planet gravity you do. A shot curves around a moon, and you can slingshot one around a planet to hit an enemy behind it. A miss can go into orbit and come back around. You get this from the physics without writing it as a special case, and it's the thing that sets this game apart.
- **Ammo is physical, like Ricochet's.** Balls you fire land on planets and roll. You walk the planet to collect them. Small planets keep your misses close, so the collect loop is tighter than in Ricochet's flat arena.

## Core rule: which planet's pull wins

Plain "strongest pull wins" makes "up" flip back and forth at the boundary between two planets, and the camera with it, which is nauseating. Instead, use **sticky ownership**:

1. The player always **belongs to one planet**. While standing on it, only that planet pulls.
2. After a jump, the owner is **kept** until the player enters another planet's **capture shell** (about 2–3× its radius) *and* that planet's pull beats the owner's by a margin. The margin is hysteresis, so the handoff can't flicker.
3. On a handoff, the camera's up vector slerps to the new "up" over about 0.3–0.5 s.
4. In open space, outside every capture shell, the player keeps the last owner. (Open question: switch to real summed gravity out there instead. See CLAUDE.md.)

Supports for readability and control:
- A capture-shell halo or rim-glow on every planet.
- A predicted jump arc while charging a jump. It reuses Ricochet's charge-to-throw input feel.
- A little air control, e.g. one thruster burst per jump. Fully ballistic jumps leave the player helpless and stop being fun.
- Optional: an assisted lock that gently bends the jump toward the planet under the crosshair.

Balls and enemies don't need ownership. They take plain summed gravity from every planet, which is where the orbits and slingshots come from.

## World structure: ground or no ground

The plan is "everything is a sphere", introduced in stages:

| Stage | World | Why |
|---|---|---|
| Early levels | Flat ground with ordinary -y gravity, planetoids floating above | Reuses Ricochet's floor. A safety net while players learn transfers. |
| Middle | A huge **mother planet** (r ≈ 200 m) instead of the floor | Feels like ground but curves. No special ground code, and every fall lands somewhere. |
| Late | Pure void with a few planets and orbiting moons | Tension. Falling off means drifting away, unless there's a tether or respawn on a "home" planet. |

## Ammo economy

Keep Ricochet's "collect your shots" loop:
- Misses land on nearby planets and roll around, ready to be swept up.
- Balls that escape every planet's pull drift until one catches them. Too many lost balls end up as **orbital debris rings** around planets: a hazard when you jump through, and ammo when you fly through on purpose.
- Fallback if the economy breaks: lost balls slowly drift back to the home planet.

## Enemies (all spheres)

- **Rollers**: Ricochet's small, medium and big chasers, steering along the planet surface. On a sphere there are no walls, so steering along the great circle replaces Ricochet's nav grid.
- **Turrets**: fixed to a planet. Their shots curve, so the way you approach them matters.
- **Hoppers**: jump between planets like the player does. They're helpless mid-air, which makes them fun to catch.
- **Moon Eater**: Ricochet's Eater, rethought as an enemy that *is* a small moon. It has its own gravity, pulls your shots into orbit around itself, then fires them back.
- **Wells / repulsors**: bend shots near them, acting as moving shields for other enemies.

## Planet variety (for pacing)

Introduce one at a time across levels:

1. Normal
2. Ice (low friction), bouncy
3. Heavy (strong gravity, short jumps), tiny (easy to escape, hard to stay on)
4. Moons in orbit around a bigger planet (kinematic bodies)
5. Repulsor planets, hazard planets
6. Later ideas: hollow planets you walk inside, binary pairs where handoffs happen all the time

## Technical shape

- **Player frame**: up = normalize(p − owner.centre). Each frame, carry the forward vector over to the new tangent plane (parallel transport), so heading doesn't drift as you walk. Mouse look stays relative to that local frame. The camera needs an arbitrary up vector, not world-y yaw and pitch.
- **Gravity sources in `libs/physics`**: the main new engine feature. A list of point masses (position, radius, strength, capture radius; static or kinematic) that pull on dynamic bodies, alongside or instead of `fall_gravity`. The cost is planets × bodies, not bodies², so it's cheap even with hundreds of balls.
- **Surfaces**: planets are static or kinematic spheres. Sphere-sphere contact already exists. The ground's grip, rolling and sleep behaviour has to work against a sphere's normal rather than +y only.
- **Level format**: extend Ricochet's one-command-per-line `.lvl` style, e.g. `planet x y z r g capture`, `moon parent orbit_r period`, `spawn planet lat lon`, `ground y`.
- **Headless from day one**: keep Ricochet's `--bot`, `--shot` and `--bench`. They're how regressions in the handoff feel get caught.
- **Code reuse**: a new app (`apps/planetoid`) that copies or adapts Ricochet's `hud.c`, `sfx.c` and menu, the way `apps/soccer` did. The movement core is too different to share as a Ricochet mode.

## v1 scope

- Two or three planetoids, no ground, no moons
- Walk, hop, transfer (sticky ownership, halo, arc preview, one air burst)
- The gun with balls under planet gravity, plus ammo pickup
- Rollers only, plus one turret type
- One hand-made level, waves like Ricochet's

Everything else (ground stages, mother planet, moons, debris rings, the Moon Eater, special planets) is v2 and later.

## References

- **Ricochet** (`apps/ricochet`, this repo): the gun, the ball physics, the ammo loop, the enemy design and the tooling.
- **Spherical-planet platformers** as a genre: walking around small worlds and leaping between them is a known, readable mechanic. This takes it into a first-person shooter with physical projectiles, which is the unusual part.
- **Orbital mechanics games** (e.g. patched-conic "sphere of influence" models): the idea behind sticky ownership with capture shells.
