# planetoid — resume context

**Status:** prototype in `apps/planetoid/`. Milestone 1 (walk and jump on one planet) and milestone 2 (launches and transfers between planets) done 2026-11-29; milestone 3 (planets as gravity sources in `libs/physics`, the gun, ammo pickup) and milestone 4 (enemies: agents that play by your rules) done 2026-11-30. Builds on `libs/raytrace`, `libs/scene` (`scene_camera_place_up` was added for it) and `libs/physics` (planets and `roll_resistance` were added for it).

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

## Learned in milestone 1

- **Parallel transport works.** The heading rotates by the smallest rotation taking the old up to the new one, every substep (1/240 s). A full lap comes home facing the same way, poles are ordinary, and the ground error stays 0 (tests in `apps/planetoid/tests/check_world.c`).
- **Running jumps float.** On the 14 m home planet (g 12, jump 7 m/s) a standing jump lasts ~1.2 s, but a running one ~1.8 s: at 5 m/s the ground curves away under you (v²/R ≈ 1.8 m/s²), and gravity is ~27% weaker at the 2.4 m peak. That suits little planets, but it matters for tuning planet size against walk speed.
- **The planet leaves the screen at the top of a jump.** At 4.5 m eye height over r = 14, the horizon sits ~41° below level, outside the vertical FOV. Possible fixes if it feels bad: a wider FOV, a slight automatic pitch-down while airborne, or a planet-relative HUD marker.
- **Cost (then):** 37 spheres + 35 cones + 4 tori ran at ~14 ms/frame on the CPU tracer at 384×240 (M-series Mac).

## Learned in milestone 2

- **Launch speed has to stay well under escape speed.** At 0.95x escape a full launch from home rose 45 m and stayed up ~15 s; on a 3 m planet, a minute. Capped at 0.8x (and 14 m/s), flights between the current planets take 2-3 s.
- **The view frame is two motions, not one.** Riding along with the ground (heading and pitch carried with the surface) plus closing any leftover mismatch after a handoff at a limited rate with the look fixed in the world. A mode switch between the two at a threshold gave a 3-degree jump in one frame; doing both every step removed it. Turning about the eye (moving the feet) keeps the camera from swinging 3 m.
- **Heavy home, late capture.** Home has ~5x the mass of FROST, so with the 1.25x margin FROST only takes over ~4 m above its surface, ~0.2 s before landing; the camera's turn finishes on the ground. Feel it before changing anything; options are a smaller margin, mass-weighted shells, or capturing early when the predicted landing is on that planet.
- **Robust launches.** The planner picks the hit with the most hits around it in the (charge, pitch) grid. The first hit found was usually a graze that missed under tiny float differences.
- **Spheres only, for now.** Planets, props and markers are all spheres; matte; cheap checker / stripe textures (Voronoi CELLS / CRACKS were costly); no rings, cones, tori or reflections. Capture shells moved from 3D tori to 2D HUD circles (projected exactly as the tracer does), which cost no rays. Frame time went from 24 to 12 ms at 384x240 on the CPU. Bring detail back once milestones need it.
- **The sky is fixed to the world** (equirectangular lookup by ray direction), but on a 14 m planet walking turns you ~20 degrees a second, so the stars sweep past: a strong "tiny world" cue. Stars are single texels sampled nearest, so they shimmer a little when turning.
- **Bug found:** the beacon's blocking column was infinite downward, so the spawn point (the antipode of home's beacon) got shoved 0.8 m on frame one. Fixed, with a regression test.

## Learned in milestone 3

- **Planets belong in `libs/physics`.** Static spheres with surface gravity: every dynamic body feels all of them (summed 1/d^2), and lands, rolls and sleeps on them like on the ground, along the surface normal. Grip applies on real impacts only: a ball rolling over the curve meets the surface every substep, and gripping each of those stopped it dead.
- **Tides are real and they matter.** A ball resting on HOME is pulled sideways by FROST and RUST (up to ~0.7 m/s^2). Speed-proportional rolling friction only slows that to a terminal crawl (balls rolled forever). Rolling resistance proportional to the pull pressing the ball in (`roll_resistance`, 0.15) beats a weak sideways tug, so balls settle; a strong one (FROST's home-facing side, where HOME pulls hard) still drains them away. Expect balls to collect in the "valleys" of the combined field.
- **Shot speed is a design knob.** 14 m/s is under HOME's escape speed from the eye (17.5), so shots visibly curve and nearly all come back down; a level shot flies a ~13 s ellipse up to ~14 m and returns to where it was fired (tested against Kepler's period). Faster shots would be straight lines that escape.
- **The player isn't a physics body (yet).** Balls pass through you; walking into one picks it up, including one in flight. Being hit by your own returning shots is a later decision.

## Learned in milestone 4

- **Decided: the rules are the same for everyone.** Enemies are agents like you, driven by a bot through the same input struct: walk, hop, launch, burst, shoot the same balls, pick them up. A fast ball hurts whoever it hits, its shooter too (after 0.35 s, so not at the muzzle). One shared pool of balls (100 per agent since 2026-11-30, first 20: 400 in a four-agent game; rendering 220 out costs ~7 ms more per CPU frame, physics + bots under 1 ms); dying drops what you carried; you come back empty-handed. Kills credit the last hitter, never yourself.
- **Agents in world.c, cheaply.** `w->pl` is an anonymous-union alias of `w->ag[0]`, so everything written for "the player" kept working (all milestone 1-3 tests passed unchanged). Predicting a launch simulates only that agent.
- **Speed decides hit vs pickup.** A ball faster than 5 m/s relative to a body is a hit; a ball slow in the world (or slow next to you) within reach is a pickup. Resting balls can be picked up at a sprint.
- **Bot aiming through the real gravity works and is cheap.** It flies candidate shots (yaw offsets x pitches) through `physics_world_planet_gravity` and takes the closest pass; a minute of a 4-bot fight simulates in ~1.5 s. Two fixes mattered: centring the search on the heading that cancels the shooter's own velocity (while shots still inherited it; a strafing bot never found a solution), and firing in bursts (spraying emptied every hand within seconds). Gathering needs hysteresis (keep going until 15 balls, not just the first one).
- **Balls would leave the game in orbit.** Lobbed misses loop round three planets for minutes (40% of all balls in the sky, up to 87 m). Rule: untouched for 20 s, a ball is let down onto the planet beneath it (longer than the 13 s "comes back around" trip). Some balls on RUST creep under the neighbours' tug without ever sleeping: bots gather anything slow, not only sleeping balls.
- **Balance, first pass:** bots land ~10% of shots against moving targets at range and kill a standing target 10 m away in ~2 s. A scripted player who just walks around survives a minute against three with 70-87 HP. Real play will tell.

## Learned in playtesting (2026-11-30)

- **Shots must go where you point.** "You throw what you carry" (shots inheriting the shooter's velocity) is physics, but mid-jump it bent shots ~27 degrees off the crosshair and felt broken. Shots now leave at SHOT_SPEED along the aim, converging on the crosshair 12 m out (the muzzle is below-right of the eye). Bots fire the same shot (`gun_shot`).
- **Enemies have to stand on the ground.** Their spheres hovered 0.3 m up. Body and head are now two spheres, drawn and hit alike (a level shot that comes back around now hits you in the head).
- **Bots were far too hard, and ammo was why.** With 100 balls each (raised from 20) they never ran dry, so three bots poured ~6 balls/s at you. `bot_skill` (0..1, `--skill`, default 0.35) sets aim error, turn rate, reaction time, burst size (1-3) and the rest between bursts. Measured (one bot vs you standing 10 m away / three bots vs a scripted you that keeps moving, per 2 min): 0.0 never kills you / 0 deaths; 0.35 ~20 s / 0.3 deaths; 0.5 ~14 s / 1.3; 1.0 (the first version) ~4.5 s / 3.

## Technical notes to remember

- `libs/physics` today: uniform `fall_gravity` along -y, an optional ground plane, mutual N-body gravity, kinematic bodies, sphere-sphere impulses, substeps, a contact callback. The missing piece is **gravity sources** (point masses with radius, strength and capture radius) acting on dynamic bodies, plus making grip, roll and sleep work against an arbitrary surface normal instead of only the +y ground.
- The player is presumably a kinematic body, as in Ricochet. Its movement code needs a local tangent frame with parallel transport of the forward vector, so heading doesn't drift.
- The camera has to support an arbitrary up vector. Ricochet's camera is built around world-y yaw and pitch.
- Ricochet's nav grid (`nav.c`) doesn't carry over. On a sphere, steering along the great circle toward the target is enough until obstacles exist.
- The level format extends Ricochet's `.lvl` command style (`planet`, `moon`, `spawn planet lat lon`, `ground`). Keep it CHECK-tested like `level.c`.

## When resuming

1. Re-read this file and `README.md`.
2. Re-read `apps/ricochet/game.h`, `game.c` (player movement, shooting, pickup) and `libs/physics/physics.h`.
3. ~~**Milestone 1**~~ (done): walk and jump on **one** planet. Local frame, arbitrary-up camera, collision with the planet sphere. Question: does walking a sphere in first person feel good, without drift or nausea?
4. ~~**Milestone 2**~~ (done): two planets with the handoff rule, capture halo, arc preview and an air burst. Question: are transfers readable and fun?
5. ~~**Milestone 3**~~ (done): gravity sources in `libs/physics`. The gun with balls under planet gravity, plus ammo pickup. Question: do the curved shots feel like a feature or like noise?
6. **Milestone 4**: rollers on planets, then a turret. Waves like Ricochet's.
7. **Milestone 5**: planets in the `.lvl` file; ground or mother-planet stage; void.
8. **Milestone 6**: moons in orbit, special planets, debris rings, the Moon Eater.
