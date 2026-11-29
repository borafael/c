# planetoid — resume context

**Status:** seeded game concept, not started. No hard dependency: it builds on the existing `libs/raytrace` and `libs/physics`, plus patterns from `apps/ricochet`.

**Brainstormed:** 2026-11-28. Came out of liking how Ricochet was going and asking: what if the arena were little planets you jump between, each holding you with its own gravity?

## What's been decided

- **Genre**: a first-person shooter on small planetoids. Same family as Ricochet: a gun that fires physical spheres, sphere enemies that shoot spheres, everything rendered as spheres.
- **Gravity conflict rule: sticky ownership** (see README). The player belongs to one planet. A handoff needs entry into the other planet's capture shell *and* a pull margin (hysteresis). The camera's up vector slerps over about 0.3–0.5 s. Balls and enemies use plain summed gravity, with no ownership.
- **Readability aids**: capture-shell halo, predicted jump arc while charging, one air-control burst per jump.
- **Ammo**: keep Ricochet's collect-your-shots loop. Small planets keep misses close.
- **Separate app**, not a Ricochet mode. Copy or adapt `hud.c`, `sfx.c` and the menu the way `apps/soccer` did.
- **Paced feature rollout**: v1 is 2–3 planets, rollers and a turret, one level. Ground stages, mother planet, moons, debris rings and special planets come later.

## What's still open

- **Name.** "planetoid" is a working placeholder. Other candidates: "perigee", "small-worlds", "orbit-fps", "hop".
- **Flight realism.** Strict sticky ownership everywhere (easy to read) or real summed gravity in deep space for the player too (allows orbits and slingshots, harder to control)? Leaning strict for v1, with summed gravity as an experiment.
- **Lock assistance.** None, a gentle aim bend toward the planet under the crosshair, or a gadget or pickup?
- **Ground vs void.** Is falling into the void allowed in late levels (death, tether, respawn on home planet), or is there always a mother planet below? The staged plan is in the README, but the final shape is undecided.
- **Lost balls.** Debris rings, drift back home, or just lost? Depends on how the ammo economy feels in play.
- **Planet rotation.** Do planets spin (another source of motion for balls and the player) or stay still? Probably still in v1.
- **Enemy line of sight** around tight horizons: raycast against the planet spheres (cheap) or something softer?

## Technical notes to remember

- `libs/physics` today: uniform `fall_gravity` along -y, an optional ground plane, mutual N-body gravity, kinematic bodies, sphere-sphere impulses, substeps, a contact callback. The missing piece is **gravity sources** (point masses with radius, strength and capture radius) acting on dynamic bodies, plus making grip, roll and sleep work against an arbitrary surface normal instead of only the +y ground.
- The player is presumably a kinematic body, as in Ricochet. Its movement code needs a local tangent frame with parallel transport of the forward vector, so heading doesn't drift.
- The camera has to support an arbitrary up vector. Ricochet's camera is built around world-y yaw and pitch.
- Ricochet's nav grid (`nav.c`) doesn't carry over. On a sphere, steering along the great circle toward the target is enough until obstacles exist.
- The level format extends Ricochet's `.lvl` command style (`planet`, `moon`, `spawn planet lat lon`, `ground`). Keep it CHECK-tested like `level.c`.

## When resuming

1. Re-read this file and `README.md`.
2. Re-read `apps/ricochet/game.h`, `game.c` (player movement, shooting, pickup) and `libs/physics/physics.h`.
3. **Milestone 1**: walk and jump on **one** planet. Local frame, arbitrary-up camera, collision with the planet sphere. Question: does walking a sphere in first person feel good, without drift or nausea?
4. **Milestone 2**: two planets with the handoff rule, capture halo, arc preview and an air burst. Question: are transfers readable and fun?
5. **Milestone 3**: gravity sources in `libs/physics`. The gun with balls under planet gravity, plus ammo pickup. Question: do the curved shots feel like a feature or like noise?
6. **Milestone 4**: rollers on planets, then a turret. Waves like Ricochet's.
7. **Milestone 5**: planets in the `.lvl` file; ground or mother-planet stage; void.
8. **Milestone 6**: moons in orbit, special planets, debris rings, the Moon Eater.
