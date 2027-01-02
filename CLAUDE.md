# Project Overview

C monorepo using GNU Autotools for build management. Experimental project for learning C, game development patterns, and build systems.

## Structure

```
├── libs/                 # Shared libraries
│   ├── math/             # Vector + 4x4 matrix math (header-heavy) + CHECK unit tests
│   ├── thread/           # Thread pool (pthreads/Win32)
│   ├── physics/          # Sphere-body physics world, features opt-in via
│   │                     #   physics_config: thread-pooled mutual gravity
│   │                     #   (+ merging, spherical boundary; nbody) and
│   │                     #   falling + collisions (ground with grip / rolling
│   │                     #   / sleep, box walls, vertical columns, kinematic
│   │                     #   bodies, static axis-aligned boxes whose tops act
│   │                     #   like the ground, sphere-sphere impulses, adaptive
│   │                     #   substeps, contact callback; ricochet) and planets
│   │                     #   (static spheres with surface gravity, summed 1/d^2
│   │                     #   pull, ground-like landing along the normal, grip on
│   │                     #   impacts only, roll_resistance so tides can't keep
│   │                     #   balls rolling; planetoid) + CHECK tests
│   ├── scene/            # Renderer-agnostic scene description (materials,
│   │                     #   primitives, meshes, nodes, skins, animations,
│   │                     #   camera) + OBJ/MTL loader + FBX loader (vendored
│   │                     #   ufbx) + CHECK tests
│   ├── raytrace/         # Renderers consuming `scene`. Pluggable CPU /
│   │                     #   OpenGL-compute backends, BVH for meshes,
│   │                     #   recursive reflections, optional G-buffer
│   ├── postfx/           # CPU post-processing on a finished framebuffer:
│   │                     #   comic outlines (G-buffer edges), palette
│   │                     #   quantization (with Bayer dither), luminance
│   │                     #   posterize, bloom (downsampled bright-pass +
│   │                     #   separable Gaussian), halftone (MONO/CMYK
│   │                     #   dot screen), toon (G-buffer normal-driven
│   │                     #   lighting bands), CRT family (scanlines,
│   │                     #   chromatic aberration, vignette, grain)
│   ├── ini/              # INI config parser + CHECK unit tests
│   ├── slice/            # Sprite-sheet loader (wraps stb_image)
│   ├── term/             # ARGB framebuffer → ANSI escape stream for the
│   │                     #   terminal: half-block (▀) two-pixels-per-cell
│   │                     #   or ASCII ramp glyphs; truecolor / 256-colour /
│   │                     #   mono with auto-detection from $LANG /
│   │                     #   $COLORTERM / $TERM; raw-mode termios + alt
│   │                     #   screen + SIGWINCH; non-blocking key parser.
│   │                     #   Frame-diffing keeps the byte stream small
│   │                     #   enough to be playable over ssh. POSIX-only.
│   └── battleforge/      # Game framework built on raytrace + thread + slice
├── apps/                 # Applications
│   ├── nbody/            # N-Body gravitational simulation (SDL2)
│   ├── rtdemo/           # Raytracer demo with CPU/OpenGL backend toggle
│   ├── mirrors/          # Hall-of-mirrors raytrace demo (reflections stress test)
│   ├── orb/              # Textured orb inside a mirror sphere — curved-reflection demo
│   ├── mech/             # INI-driven scene loader with OBJ mesh import
│   ├── anim/             # Skeleton/animation demo; --load-fbx <path> to view FBX clips
│   ├── comic/            # G-buffer-edge comic outlines on top of raytraced scene
│   ├── pixelart/         # Low-res raytrace + palette quantization (PostFX showcase)
│   ├── bloom/            # Bright-pass bloom on neon spheres + mirror reflections
│   ├── halftone/         # Newspaper / pop-art dot screen (MONO + CMYK)
│   ├── toon/             # Cel shading: lighting bands + comic outlines
│   ├── crt/              # CRT/VHS look: scanlines + chromatic + vignette + grain
│   ├── showcase/         # One-stop tour: cycle through every postfx mode (M/N)
│   ├── rlyeh/            # Eerie first-person walk across a foggy R'lyeh
│   │                     #   plain — CPU/OpenGL raytrace backends (TAB),
│   │                     #   resolution ladder (R), interlace toggle (I),
│   │                     #   fog + bloom + chromatic + vignette + grain
│   │                     #   postfx, ambient audio + whispers. WASD + mouse
│   │                     #   look. RLYEH_BENCH=1 for a headless CPU bench.
│   │                     #   Second "waking" world (O cycles): a lighthouse
│   │                     #   on a reflective dawn sea with a sweeping beam,
│   │                     #   driven by a live wrongness knob ([ / ]) that
│   │                     #   curdles its sky/fog/beam/sun toward the dream.
│   │                     #   Each world is its own file (world_rlyeh.c /
│   │                     #   world_lighthouse.c) behind the world_api in
│   │                     #   world.h; main.c is the shared harness.
│   ├── tty3d/            # Orbit camera around the orb scene rendered into
│   │                     #   the terminal — CPU raytracer + libs/term, no
│   │                     #   SDL/X. Auto-detects best glyph/colour mode;
│   │                     #   --glyph and --color force the fallbacks; G/C
│   │                     #   cycle modes live. POSIX-only.
│   ├── lowspec/          # Headless CPU-raytrace benchmark (no SDL/GL).
│   │                     #   --res WxH, --threads N, --frames N,
│   │                     #   --interlace (render every other row),
│   │                     #   --scene simple|mirror, --out frame.ppm.
│   │                     #   Reports avg/best/worst ms, FPS, rays/sec —
│   │                     #   used to estimate the floor of host CPUs the
│   │                     #   raytracer can hit real-time on.
│   ├── barrier/          # Game prototype using battleforge (ECS + sprites + maps)
│   ├── racer/            # Anti-grav racer prototype (Hi Octane / Wipeout vibe).
│   │                     #   Reflective track, glowing torus pickups, chase cam,
│   │                     #   interlaced 320x240 + chromatic/vignette/grain postfx
│   ├── hover/            # Hovercraft racer with real gravity (world-space
│   │                     #   physics, not a spline rail). Ground everywhere;
│   │                     #   a figure-8 road with a bridge, crest, kicker
│   │                     #   and a helical vertical loop (exit shifted
│   │                     #   sideways; per-sample road up in course.up[]).
│   │                     #   Loop is a pure speed test: thrust fades on
│   │                     #   climbs over ~9-30 deg (climb_full/zero) and is
│   │                     #   traction-limited by spring load, so below
│   │                     #   ~90 km/h entry you stall near the top and fall.
│   │                     #   Ship = rigid body on 4 ray-cast springs into the
│   │                     #   same primitives the raytracer draws (course.c
│   │                     #   uses rt_intersect_box/sphere + an XZ grid), so
│   │                     #   crests / ramps / bridge edges throw you and you
│   │                     #   fall; rough ground is just slow. Centerline only
│   │                     #   for progress, laps, respawn, bot. hover.c physics,
│   │                     #   game.c rules + bot, render.c scene/cam/HUD.
│   │                     #   Sky + sun are baked once into an equirect
│   │                     #   background (rt_material_color), not world-sized
│   │                     #   spheres every ray's BVH walk would pay for (~12%).
│   │                     #   Levels (--level, O cycles in the window):
│   │                     #   field (above) and islands: road on pillars over
│   │                     #   open sea between sand-dome islands with palms;
│   │                     #   y = 0 is water (course.water: not solid, touch
│   │                     #   it = SPLASH respawn). A jump = ramp + SEG_GAP
│   │                     #   control segment (course.gap[], no road; needs
│   │                     #   ~105 km/h), the loop (rails run on 40 m past it
│   │                     #   over the sea). Respawns roll back RUN_UP samples
│   │                     #   before a loop / gap so you can get up to speed.
│   │                     #   Sea is a flat reflective plane with ripples
│   │                     #   (material bump, time advanced in render_update):
│   │                     #   a heightfield sea measured 2.7-7x the frame time.
│   │                     #   --sim S (bot laps), --shot out.ppm [--at S]
│   │                     #   [--overview], --bench N; CHECK tests.
│   ├── kmeans/           # K-means clustering animated in 3D: points as
│   │                     #   spheres colored by cluster (data: overlapping
│   │                     #   blobs + noise / uniform / clean blobs, D
│   │                     #   cycles), reflective centroids
│   │                     #   gliding to their means, link cylinders, one
│   │                     #   ASSIGN/UPDATE half-step at a time. k-means++ or
│   │                     #   random init. --shot out.ppm for a headless frame.
│   ├── ricochet/         # Sphere FPS: enemies are rolling one-eyed spheres,
│   │                     #   a machine gun sprays 40 (--ammo) physical spheres that hop off
│   │                     #   enemies / floor / walls / pillars / each other;
│   │                     #   walk over them to recollect ammo. Grenade (RMB/G):
│   │                     #   charge = throw power, payload (wheel, Q/E) = balls
│   │                     #   from the hand it bursts into on first contact
│   │                     #   (own body GRENADE_ID after the balls). Enemies:
│   │                     #   small / medium / big, then specials from set waves
│   │                     #   (game.h): Eater (wave 3, swallows floor balls, which
│   │                     #   orbit it, and shoots them back at you in bursts:
│   │                     #   red, hostile until they land (game.shot_by), then
│   │                     #   yours again; pops the rest out on death), Charger (5: wind-up, straight dash, dazed by
│   │                     #   walls), Splitter (7: bursts into 3 shards). All SFX are
│   │                     #   synthesized (sfx.c), panned + distance-faded.
│   │                     #   --bot autopilot, --shot out.ppm headless (prints
│   │                     #   sound-event counts), --dump-sfx DIR writes WAVs,
│   │                     #   --bench N times CPU renders with features off.
│   │                     #   Starts on the OpenGL backend when GL 4.3 is
│   │                     #   available (Linux/Windows), else CPU; --cpu forces CPU.
│   │                     #   Levels: text files in levels/ (arena.lvl = the
│   │                     #   original arena, also built in; warehouse, colonnade,
│   │                     #   bunker, crossroads, maze, pinball, gauntlet,
│   │                     #   atrium, downtown, stadium = commands only). One
│   │                     #   command per line (size, player, pillar, box, spawn)
│   │                     #   and/or an ASCII map; format in level.h, CHECK tests.
│   │                     #   Chosen on the title menu (LEVEL) or --level FILE;
│   │                     #   F5 reloads the file while playing.
│   │                     #   Files: main.c (flags) -> app.c (window, screens,
│   │                     #   input, loop) or headless.c (--shot / --bench);
│   │                     #   game.c (rules, ammo in a physics_world, grenade,
│   │                     #   scoring), enemy.c (one SPECS row per kind: stats,
│   │                     #   decor for render.c, optional behaviour hooks;
│   │                     #   waves, steering), bot.c, render.c (scene + HUD), ui.c (menu
│   │                     #   contents, options, score screen), menu.c (generic
│   │                     #   list widget), level.c / levels.c (format, list),
│   │                     #   nav.c (grid flow fields: enemies and the bot path
│   │                     #   around walls, one grid per body size), highscore.c.
│   │                     #   Scoring: kill = enemy value x magazine factor
│   │                     #   (bot-calibrated, mag_factor in game.c; no wave
│   │                     #   multiplier). Top-10 table per level (highscore.c,
│   │                     #   CHECK tests) in SDL_GetPrefPath: scores.txt for the
│   │                     #   arena, scores-ID.txt for the rest (--scores FILE);
│   │                     #   bot / title-screen games never record.
│   ├── soccer/           # Sphere soccer: players are spheres wearing
│   │                     #   national flags (22 countries; flag_images.c is
│   │                     #   generated from lipis/flag-icons 1x1 SVGs by
│   │                     #   tools/gen_flags.sh), the ball a truncated-icosahedron
│   │                     #   sphere. Touch a ball meeting you at up to
│   │                     #   CONTROL_SPEED (relative; one rule for everyone,
│   │                     #   whoever played it, faster ones bounce off; passes
│   │                     #   are weighted to arrive slow at their target, chips
│   │                     #   land short and roll, receivers settle there
│   │                     #   (ai_receive)) and you dribble it (at
│   │                     #   your feet, swinging round to where you run) until
│   │                     #   you pass / shoot; anyone touching the carried ball
│   │                     #   (rival or team-mate) takes it. SPACE slide tackle
│   │                     #   knocks it off a carrier / pokes a loose ball (AI
│   │                     #   slides too). Fouls (slide_touch): a slide that hits
│   │                     #   the carrier's sphere with the ball beyond them
│   │                     #   (from behind / behind-side) before touching it is
│   │                     #   a foul: victim down FOUL_DOWN, direct free kick
│   │                     #   there or a penalty from the spot in the slider's
│   │                     #   box (box cleared; AI shoots pens and close free
│   │                     #   kicks). Front / side tackles win it. The AI judges
│   │                     #   with match_slide_predict and only rarely goes in
│   │                     #   when it would foul (SLIDE_RECKLESS per second):
│   │                     #   ~6-14% of slides are fouls. With --figures the
│   │                     #   victim's spheres scatter (bouncing off the grass and
│   │                     #   each other, rolling until still) and stay through the
│   │                     #   dead ball and the restart banner, then fly back
│   │                     #   together wherever it now stands (anim_scatter,
│   │                     #   figure_add_scattered; AI takes a foul's free kick
│   │                     #   after FOUL_RESTART_AI). Keeper: same size, a bit slower;
│   │                     #   in its own box has hands (more reach, catches
│   │                     #   up to 27 m/s, harder ones are parried away) and
│   │                     #   can't be robbed there (5 s hold limit); dives
│   │                     #   (keeper_reflex: ballistic leap at a shot's path,
│   │                     #   after a reaction delay, for AI and human keepers
│   │                     #   alike), then lies down a moment. Out of play:
│   │                     #   throw-in (thrown from head height, can't score
│   │                     #   direct), corner, goal kick, with a dead-ball pause,
│   │                     #   a frozen taker on the spot and rivals kept back
│   │                     #   (match.c restarts, ai_take_restart); boards behind
│   │                     #   the lines still stop the ball. Offside: team-mates
│   │                     #   offside at a kick (not throw-in / corner / goal
│   │                     #   kick) are flagged; the first of them to touch it
│   │                     #   before an opponent gives an indirect free kick.
│   │                     #   AI attacks: shape moves past the ball, forwards hold
│   │                     #   the offside line, through balls into space
│   │                     #   (ai_pass; also J), receivers sprint onto passes.
│   │                     #   SHIFT without the ball (rival's or loose) sprints
│   │                     #   after it by itself on the AI chaser's line (ai_chase).
│   │                     #   Pitch sized by
│   │                     #   --players 3..11; ball in
│   │                     #   libs/physics, players kinematic bodies. Sphere
│   │                     #   textures are re-baked per frame (texgen.c) because
│   │                     #   image textures ignore world_to_obj: players roll
│   │                     #   (rotated flag lookup), ball = per-texel panel lookup.
│   │                     #   Replays (replay.c): every tick the match struct is
│   │                     #   copied into a 12 s ring; playback renders the copies
│   │                     #   (render.c never touches the physics world). Goals
│   │                     #   auto-replay from behind the goal, slowing near it;
│   │                     #   B = instant replay, or at a dead ball (out, foul,
│   │                     #   offside; "B REPLAY" prompt) the play that led to it
│   │                     #   (replay_start_play: from the kick that started it,
│   │                     #   kept past the restart's teleport); the follow cam in
│   │                     #   a replay tracks the carrier / nearest to a loose
│   │                     #   ball; C cycles the replay's own camera
│   │                     #   (live one untouched); never starts across a kickoff /
│   │                     #   restart teleport.
│   │                     #   Sun shadows off by default (--shadows / G: shadow
│   │                     #   rays, ~+55% CPU frame time). --night / N: no sun,
│   │                     #   dark sky, four corner floodlight towers (directional
│   │                     #   lights from each corner, floodlight_pos); with
│   │                     #   shadows that's 4 shadow rays per point (~3.8x the
│   │                     #   CPU frame time, fine on a GPU). --figures / F:
│   │                     #   players drawn as 15-sphere "vector man" skeletons
│   │                     #   (purely visual; collision stays one sphere),
│   │                     #   wearing kits (kit.c: home / away per country,
│   │                     #   pattern plain / stripes / hoops / sash / halves /
│   │                     #   checks / band; away when the shirts clash by a
│   │                     #   redmean colour distance; keepers a contrasting
│   │                     #   plain kit; chest texture baked per player with
│   │                     #   the shirt number on the back, tex_kit_sphere).
│   │                     #   Plain spheres keep the flag. Squads (roster.c):
│   │                     #   11 fictional players per country from name pools
│   │                     #   by language, seeded by the code; rosters/CODE.txt
│   │                     #   overrides (number, GK/DEF/MID/FWD, "name", spd /
│   │                     #   sta / str, unused until stats; format in
│   │                     #   rosters/README.txt), searched next to the exe,
│   │                     #   ./rosters, --rosters DIR; --dump-roster CODE.
│   │                     #   player.squad / number picked at match_create;
│   │                     #   HUD: your player and the carrier by name, the
│   │                     #   scorer under GOAL.
│   │                     #   figure.c: proportions + kit + pose -> spheres;
│   │                     #   anim.c: pose from match state only (run cycle on
│   │                     #   player.stride, swing sized by player.gait (smoothed
│   │                     #   speed), feet eased onto the grass; keyed clips for kick / throw-in on
│   │                     #   player.action / action_t, slide, dive L/R, wind-up,
│   │                     #   keeper hold, goal celebration), so replays animate
│   │                     #   too. Spheres-only mode needs neither file beyond
│   │                     #   the hooks in match.c / render.c. ~2.6x CPU frame
│   │                     #   time. Players have one explicit player_state
│   │                     #   (PS_RUN / SLIDE / AIRBORNE / LYING / DOWN / KICK,
│   │                     #   set only via set_state); move_players and anim_pose
│   │                     #   switch on it. PS_KICK: an open-play kick winds up
│   │                     #   for match_backswing(power) (power from the kick's
│   │                     #   speed: tap 0.04 s .. full shot 0.2 s), steering
│   │                     #   locked and slowing, leg drawn back; robbable until
│   │                     #   the ball leaves. Restarts kick at once. Files: main.c
│   │                     #   (flags, headless) -> app.c (window, screens, input);
│   │                     #   match.c (rules, possession, kicks), ai.c, render.c
│   │                     #   (scene, camera, HUD), ui.c (menu contents: title over
│   │                     #   an AI-vs-AI match of the chosen teams with mode /
│   │                     #   teams / players / minutes / side; pause, options,
│   │                     #   full time), menu.c + hud.c (copies of ricochet's).
│   │                     #   Flags preset the title menu; --no-menu skips it.
│   │                     #   --demo, --sim N headless stats, --shot, --bench N.
│   │                     #   --practice / M key: no opponents (their players are
│   │                     #   flagged `absent`: parked off-pitch, skipped by AI,
│   │                     #   physics, capture, render), 1..11 of yours, endless.
│   ├── outpost/          # Top-down jeep roaming an island military base.
│   │                     #   ASCII tile map (soil / shallow / deep water,
│   │                     #   walls, turrets, hangars, tents, ...) greedily
│   │                     #   merged into primitives; per-frame camera-
│   │                     #   footprint culling. --shot out.ppm renders a
│   │                     #   headless screenshot (CPU backend, no window).
│   ├── bestiary/         # Gallery of eldritch / sci-fi horror entities, each a
│   │                     #   handful of primitives on a plinth (Ophan,
│   │                     #   Yog-Sothoth, Cthulhu, Shoggoth, Elder Thing,
│   │                     #   Yithian, Haunter, Azathoth, Colour Out of Space,
│   │                     #   Mi-Go, Hound of Tindalos, Dhole, Star Vampire,
│   │                     #   Returned Probe, Last Astronaut). One pure
│   │                     #   build(scene, t, cam) per creature in
│   │                     #   creatures.c; kit.c holds capsule-chain
│   │                     #   tentacles + per-frame eye textures that track
│   │                     #   the camera. Azathoth lenses via a black hole
│   │                     #   (heavy — L toggles).
│   └── planetoid/        # FPS on little planets (docs/ideas/planetoid/), milestones 1-2:
│                         #   walk a sphere and launch between planets. Up = away
│                         #   from the owner planet's centre; heading parallel-
│                         #   transported so straight ahead is a great circle.
│                         #   Sticky ownership: only the owner pulls; in the air
│                         #   another planet takes over inside its capture shell
│                         #   (2.2 r) when it pulls 1.25x harder; landing also
│                         #   takes over. The view frame rides along with the
│                         #   ground and closes any leftover (after a handoff)
│                         #   at a limited rate, look fixed, turning about the
│                         #   eye. SPACE hop / one air burst; hold RMB or E to
│                         #   charge a launch (capped at 0.8x escape speed;
│                         #   SPACE or Q cancels), dotted arc = world_predict
│                         #   (the real sim run ahead). Scene is spheres only
│                         #   for now (matte, checker / stripe textures, no
│                         #   tori, cones, reflections: ~12 ms CPU at 384x240);
│                         #   capture shells are 2D HUD circles projected like
│                         #   the tracer projects (vertical FOV).
│                         #   world_plan_launch grid-searches a robust launch to
│                         #   a planet (tests, --script hop). gun.c: LMB fires
│                         #   slow (14 m/s) balls in a libs/physics world with
│                         #   the planets as gravity sources (they curve, a level
│                         #   shot comes back round in one Kepler period), props
│                         #   as kinematic spheres, walk into balls to pick them
│                         #   up, escapees dropped back on home. Kept out of
│                         #   world.c so world_predict's copies stay cheap.
│                         #   Milestone 4, enemies: same rules for all. The world
│                         #   holds agents (w->pl aliases ag[0], you); bots drive
│                         #   the others through the same input. Each agent is a
│                         #   kinematic body in the ball physics: a ball faster
│                         #   than 5 m/s hurts (1.2 HP per m/s) and shoves whoever
│                         #   it hits, its shooter too after 0.35 s; slower ones
│                         #   are pickups for anyone. One pool (100 balls per
│                         #   agent); death drops what you carried, respawn empty-
│                         #   handed. Balls untouched for 20 s drop onto the planet
│                         #   below. Shots don't carry the shooter's velocity and
│                         #   converge on the crosshair 12 m out (gun_shot, used
│                         #   by the bots too). bot.c aims by flying candidate
│                         #   shots through the real gravity (leading the target),
│                         #   bursts, gathers, plans coarse launches to the
│                         #   target's planet; --skill 0..1 (default 0.35) sets aim
│                         #   error, turn rate, reaction, burst size and rests. game.c: deaths, kill credit,
│                         #   respawns, kill feed. world/gun/game CHECK-tested
│                         #   (tests/check_world.c, check_gun.c, check_game.c);
│                         #   app.c window / input; render.c star sky, scene,
│                         #   agents, HUD (F3 debug); headless.c --shot [--script
│                         #   walk|hop|shoot|fight] (fight: you're a bot too;
│                         #   prints each agent's score), --bench. --enemies N,
│                         #   --bot.
├── scripts/              # build-windows.sh (MinGW cross-compile, all apps), Blender sprite tools
└── docs/                 # slice-sprite-guide.md, ideas/, plans/, superpowers/
```

## Build System

GNU Autotools (autoconf, automake, libtool):

```bash
autoreconf -i              # Generate configure script
./configure                # Auto-detect OpenGL compute backend (use
                           # --disable-opengl to skip, --enable-opengl to require);
                           # tests are auto-detected (CHECK), --disable-tests skips
make                       # Build everything
make check                 # Run unit tests (CHECK framework)
```

Top-level `SUBDIRS` enforces build order: `libs/math libs/thread libs/physics libs/scene libs/raytrace libs/postfx libs/ini libs/slice libs/battleforge` then every app. `libs/term` and `apps/tty3d` are appended conditionally on `BUILD_TERM` (POSIX hosts only — skipped on MinGW). `apps/ttycam` is further gated on `BUILD_TTYCAM`, set only when `configure` finds `linux/videodev2.h` (V4L2 webcam capture — Linux-only, skipped on macOS).

The compute backend is gated in `configure.ac` via `AM_CONDITIONAL` + `AC_DEFINE`. CPU is always built; the OpenGL compute backend requires GL 4.3+ (Linux and Windows; macOS stops at GL 4.1). Display GL (used by every app for the FBO blit) is always linked: `-lGL` on Linux, `-lopengl32` on Windows. On Windows `opengl32.dll` only exports GL 1.1, so every newer entry point — the FBO/blit set and the compute backend's GL 4.3 surface — is loaded at runtime by `gl_compat_init()` (`libs/raytrace/gl_compat.{h,c}`, one X-macro list per group). Apps must call it after creating the GL context and before creating an `RT_BACKEND_OPENGL` renderer; if the driver lacks any compute entry point, `gl_compat_has_compute()` is 0 and the backend declines so apps fall back to CPU. `build-windows.sh` passes `--enable-opengl`. Apps request their GL context through `sdl_display_request_context()` (`libs/raytrace/sdl_display.h`, header-only): 4.3 core everywhere except macOS, which caps core contexts at 4.1 — so macOS builds are CPU-backend only, and TAB reports that via `sdl_display_note_single_backend()` instead of silently doing nothing.

### Cross-compile to Windows

```bash
scripts/build-windows.sh             # produces build/win64/<app>/
scripts/build-windows.sh --clean     # wipe build/win64-build first
```

Builds every app in the `APPS` array (currently: `anim`, `barrier`, `bestiary`, `bloom`, `comic`, `crt`, `halftone`, `mech`, `mirrors`, `nbody`, `orb`, `pixelart`, `planetoid`, `ricochet`, `rlyeh`, `room`, `rtdemo`, `showcase`, `toon`). Requires `gcc-mingw-w64-x86-64-posix` (Linux) or `brew install mingw-w64 gnu-sed` (macOS — libtool's wrapper generation needs GNU sed, which the script picks up as `gsed`) and `deps/SDL2-2.30.11/x86_64-w64-mingw32/`. Each app gets its own staged dir with the `.exe`, `SDL2.dll`, `libwinpthread-1.dll`, and any per-app asset directories. `bloom`, `comic`, `crt`, `halftone`, `pixelart`, `showcase`, and `toon` are listed in `SHARED_VALKYRIE_APPS` so the script also copies `apps/mech/assets/valkyrie.{obj,mtl}` next to their EXEs. The script does an out-of-tree build under `build/win64-build/`, so an in-tree Linux build (if any) must be `make distclean`'d first.

## Running

The natural entry point is `apps/showcase` — it cycles through every postfx mode on a single scene (`M` next, `N` previous, `1..8` jump). The other apps each isolate one effect for finer-grained tuning.

```bash
./apps/showcase/showcase                 # All postfx modes on one scene (M/N cycle, 1..8 jump)

# Stylized rendering (each isolates one effect with finer knobs)
./apps/comic/comic                       # Comic outlines (I/Z/N/O toggles, [ ] thickness)
./apps/pixelart/pixelart                 # Low-res raytrace + palette quantize (P, [ ], H, O)
./apps/bloom/bloom                       # Bloom on neon spheres (B toggle, ;/' threshold, [/] radius, T iters)
./apps/halftone/halftone                 # Halftone dot screen (H toggle, M MONO/CMYK, -/= cell size, I invert)
./apps/toon/toon                         # Cel shading: bands + outlines (T/O toggles, -/= bands, R rim)
./apps/crt/crt                           # CRT stack (S/C/V/G toggles, -/= shift, [/] period, N freeze grain)

# Engine demos
./apps/rtdemo/rtdemo                     # Raytracer demo — toggle CPU/OpenGL
./apps/mirrors/mirrors                   # Hall-of-mirrors — recursive reflections
./apps/orb/orb                           # Textured orb inside a mirror sphere
./apps/mech/mech [scene.ini]             # INI-driven scene; defaults to apps/mech/assets/scene.ini
./apps/anim/anim [--load-fbx <file>]     # Skeleton/anim demo or FBX viewer (orbit camera)
./apps/tty3d/tty3d                       # Orb scene in the terminal (G/C cycle glyph/color modes live)
./apps/rlyeh/rlyeh                       # Eerie first-person R'lyeh walk — WASD + mouse look (arrows fallback); O toggles the lighthouse "waking" world, [ / ] dial its wrongness; R res ladder, TAB CPU/GL backend, I interlace, P postfx, M mouse capture, F11 fullscreen, ESC quit (RLYEH_BENCH=1 for headless CPU bench)

# Other
./apps/nbody/nbody                       # N-Body — ESC quit, R reset (-G GPU backend)
./apps/barrier/barrier                   # Game prototype
./apps/racer/racer                       # Anti-grav racer prototype (A/D strafe, W/S boost/brake)
./apps/hover/hover                       # Hovercraft racer, real gravity (--level field|islands, O next level; W/S thrust/brake, A/D steer, R respawn, B bot, K/L grip, N/M gravity, G shadows, H help; --sim S, --shot out.ppm, --bench N)
./apps/ricochet/ricochet                 # Sphere FPS: title menu (START / HIGH SCORES / OPTIONS / QUIT), ESC or P pauses (WASD + mouse, hold LMB/SPACE to fire, hold RMB/G to charge a grenade and release to throw it (bursts on first contact into N of your spheres; wheel or Q/E sets N), walk over spheres to recollect, R restart, V cycle render resolution, TAB CPU/GPU; GPU by default when available; --cpu, --bot (skips the title), --fullscreen, --no-reflections, --ammo N magazine size (default 40), --start-ammo N rounds in hand at start, rest scattered on the floor, --wave N starting wave, --level FILE, F5 reloads the level file)
./apps/soccer/soccer                     # Sphere soccer (title menu: mode, teams, players, minutes, side; WASD move, SHIFT sprint, J pass, hold K shoot, SPACE slide, L switch, C camera, B replay, F figures, G shadows, N night, M practice, ESC/P pause menu; --home/--away CODE, --players N, --practice, --demo preset the menu, --night floodlights, --shadows, --figures, --no-menu skips it, --list-teams)
./apps/outpost/outpost                   # Top-down jeep on an island base (WASD/arrows, SPACE handbrake, -/= zoom, M minimap)
./apps/kmeans/kmeans                     # K-means in 3D (SPACE pause, N step, R new data, D data mode, J/K clusters, I init, L links; --shot out.ppm headless)
./apps/bestiary/bestiary [-c N]          # Eldritch bestiary — N/P or 1..9/0 cycle creatures, arrows orbit, W/S zoom, SPACE auto-orbit, F postfx, L lensing
./apps/planetoid/planetoid               # Little planets (WASD + mouse, hold LMB fire, SPACE hop / air burst, hold RMB or E to charge a launch (SPACE or Q cancels), SHIFT sprint, F3 debug, V res, B bloom, R restart, ESC mouse/quit; --enemies N, --bot, --skill S; --shot out.ppm [--script walk|hop|shoot|fight] [--sim S] [--size WxH], --bench N)
./apps/lowspec/lowspec --threads 1       # Headless CPU-raytrace bench (no SDL); --res, --interlace, --out
```

## Dependencies

- SDL2 (pkg-config)
- CHECK >= 0.9.6 (pkg-config) — unit test framework
- OpenGL 4.3+ (optional, pkg-config `gl` on Linux; runtime-loaded on Windows) — compute-shader raytrace backend
- libm, pthreads
- ufbx — vendored under `libs/scene/vendor/ufbx/`, no external dependency

## Patterns

- **Renderer-agnostic scene**: `libs/scene` holds pure data (materials, primitives, meshes, nodes, skins, animations). Game code populates a `scene` each frame; renderers in `libs/raytrace` consume it read-only and produce pixels. Camera is a sibling type, not a field of `scene` (one world, many views).
- **Pluggable backends**: `rt_renderer` vtable (see `libs/raytrace/renderer.h`) dispatches to CPU or OpenGL implementations. `rt_renderer_available()` lets callers check which backends were compiled in. `rt_renderer_render` optionally fills an `rt_gbuffer` (object_id / depth / normal channels) — both backends produce identical G-buffer output, including through reflection bounces. The CPU backend honors three env vars read at `rt_renderer_create` time: `RT_CPU_THREADS=N` pins the thread-pool size (useful when the host CPU isn't representative of the target), `RT_CPU_INTERLACE=0|1` renders only even or odd rows (skipped rows are left untouched in the framebuffer), and `RT_CPU_BVH=0` turns off the per-frame scene BVH.
- **Shadows (opt-in, both backends)**: a `scene_light` with `casts_shadows = 1` sends one shadow ray per shaded point towards it (any-hit: BVH walk that stops at the first blocker; meshes / heightfields / sprites via the full tracer) and drops its n·l term where blocked. Default 0 = no rays, identical output to before. Materials with `no_shadow = 1` (and portals) never block. The OpenGL shader mirrors it (`shadow_blocked`; material `kind.w` = no_shadow, light `flags.x` = casts_shadows); `docker/gl-test.sh` checks it against the CPU on Mesa llvmpipe. Both flags travel over the remote wire (RT_REMOTE_VERSION 2). `libs/raytrace/tests/check_shadows` covers it; `check_scene_bvh` checks BVH on/off still agree with shadows on.
- **Bump (opt-in, CPU + OpenGL)**: `scene_material.bump` (`scene_bump`: kind, strength, scale, time) fakes surface relief: lighting and reflection use a normal tilted by the slope of a height pattern, while hits, shadow-ray origins, reflection offsets and the G-buffer keep the true normal, and a grazing bounce is clamped above the surface. Kind NONE or strength 0 = off (identical output). Kinds: `SCENE_BUMP_RIPPLES`, four moving directional sine waves (scale = longest wavelength, time advanced by the app): cheap water, a flat reflective plane whose reflections shimmer (hover's sea). New kinds plug into `bump_normal()` in `cpu/render_chunk.c` and the shader's `bump_normal` (the ripple wave table is duplicated in both: keep in sync); GL packs the fields into spare material slots (`albedo2.w` kind, `scale.zw`, `albedo.w`). On a portal (CPU only, GL has no portals) the bump bends the rays passing through instead, so the view on the other side wobbles (`apps/portal_sphere`, B). Travels over the remote wire (RT_REMOTE_VERSION 4). The Vulkan backend ignores it (as it does shadows). `tests/check_bump`; `docker/gl-test.sh` checks GL against CPU. Texture settings are grouped the same way: `material.tex` (`scene_tex`: kind, color2, scale, index).
- **Materials + textures**: `scene_material` (in `libs/scene/scene.h`) carries albedo, reflectivity, an `unlit` flag, and a `scene_tex_kind` — either an image texture (`scene_texture`) or one of the procedural kinds: `CHECKER`, `GRADIENT`, `NOISE`, `WOOD`, `MARBLE`, `CELLS`, `CRACKS`, `STRIPES`, `DOTS`, `BRICKS`, `CLOUDS`, `SPOTS`. Reflections are recursive up to a renderer-defined bounce budget.
- **Scene BVH (CPU)**: every frame `cpu_render` builds a top-level binned-SAH BVH (`libs/raytrace/cpu/scene_bvh.c`) over all bounded analytic primitives — spheres, discs, cylinders, cones, tori, triangles, boxes — so a ray tests only the primitives near its path instead of every one. Planes, meshes (own BVH), sprites, heightfields and portal-straddling spheres stay on the linear path. Output is byte-identical to linear testing (exact-t ties break in the old loop order: kind rank, then index); `RT_CPU_BVH=0` disables it for A/B checks, and `libs/raytrace/tests/check_scene_bvh` enforces equality (pixels + G-buffer) on randomized scenes. The OpenGL backend reuses the same builder each frame and traverses it in the compute shader (nodes appended after the mesh BVH nodes in SSBO 16, leaf refs after the heightfield data in SSBO 10, to stay within 16 storage blocks), with the same (t, kind rank, index) tie-break so BVH on/off is pixel-identical; `RT_GPU_BVH=0` disables it, and frames containing portal spheres fall back to the linear scan.
- **Mesh acceleration**: `scene_mesh` carries vertex/index buffers plus an opaque `accel` slot. `rt_scene_build_accel` (CPU) builds a per-mesh BVH; the OpenGL backend builds GPU BVH descriptors. A bounding sphere (`bounds_center` / `bounds_radius`) gives an O(1) reject before BVH traversal.
- **Node hierarchy + skinning**: `scene_node` forms a tree via `parent_index`. `scene_resolve_world_transforms` does one forward sweep to compute world matrices. Meshes with `skin_index >= 0` are deformed by `scene_apply_skinning` from a preserved rest pose; rigid meshes follow the existing path. FBX import lives in `libs/scene/fbx.c` (via vendored ufbx).
- **Animation**: `scene_animation` is a bundle of per-node transform tracks (9 channels: pos/rot/scale × xyz). `scene_anim_sample` writes into `scene_node.transform`; renderers see only resolved node transforms.
- **Post-processing**: `libs/postfx` runs CPU passes on a finished ARGB framebuffer, in place. Edge and toon passes consume a `postfx_gbuffer` view — renderer-agnostic; copy pointers from `rt_gbuffer` at the call site. Stack passes by call order; `apps/showcase` and `apps/crt` show two real wirings.
    - **Stateless passes** (no per-frame allocation): edges, palette quantize, posterize, scanlines, vignette, grain, toon.
    - **Stateful passes** auto-resize their scratch when width/height change:
        - `postfx_bloom_ctx` — half-resolution float ping-pong buffers for the separable Gaussian.
        - `postfx_halftone_ctx` — per-cell averages array (`cells_x × cells_y × 4` floats), much smaller than a full pixel scratch since the cell grid is coarser than the framebuffer.
        - `postfx_chromatic_ctx` — full-resolution snapshot so the shifted reads see clean source data.
    - **Toon + edges** is the cel-shading recipe: run toon to band the lighting, then edges to outline the silhouettes.
- **ECS-ish entity model**: Used in `barrier/` for entities with position/animation/behavior.
- **Thread pool**: CPU raytrace backend parallelizes chunk rendering via `libs/thread/thread_pool`.
- **Physics world**: `libs/physics` is one API for every app — a pool of sphere bodies (DYNAMIC: moved by the world; KINEMATIC: moved by the app, collided against) with features switched on in `physics_config` (all off by default except nbody's mutual gravity). Game rules never live in the library: collisions are resolved there and reported through `on_contact`, and the app turns them into sounds, damage and knockback (see `on_contact` in `apps/ricochet/game.c`). Bodies are processed in ID order and only mutual gravity is threaded, so worlds without it are deterministic; apps can disable bodies to keep fixed IDs (ricochet: enemy i = body i, ball k = body MAX_ENEMIES + k).
- **Modular Autotools**: Each library has its own `Makefile.am`; root `Makefile.am` enforces build order (libs before apps).

## Possible Improvements

Not blocking, but worth knowing when touching the relevant areas:

- **`libs/ini` silently truncates on overflow.** Fixed-size static buffers (`INI_MAX_KEYS=64`, `INI_MAX_VALUE=512`) — a too-large config parses successfully with missing data. Consider returning an error code, or growing buffers dynamically.
- **Sparse error propagation.** `rt_renderer`'s `render_fn` returns `void` (no way to signal OOM or GPU errors). `ini_load` returns NULL only on malloc failure. Public APIs should consider returning status codes.
- **Duplicated sprite-generation code.** `apps/rtdemo/main.c` and `apps/barrier/main.c` both inline their own copies of `fill_circle`, `draw_head`, `clear_frame`, `init_sprite_frames`. Natural candidate for a small shared sprite-gen helper (or to live in `libs/slice` or `libs/battleforge`).
- **No pixel-write bounds checks** in the CPU render path (`libs/raytrace/cpu/render_chunk.c` trusts the caller's viewport matches the output buffer size).
- **No memory-safety tooling wired up.** No ASAN/UBSAN targets, no valgrind suppressions, no documented sanitizer build. Adding a `./configure --enable-sanitize` flag would make ad-hoc debugging cheaper.
- **OpenGL backend is functional but young.** Error paths in `libs/raytrace/opengl/renderer.c` would benefit from a pass once the API stabilizes.
- **FBX skinning loads in rest pose only by default** (see `SCENE_FBX_ALLOW_SKINNED` in `libs/scene/fbx.h`). Bone tracks animate the node tree, but skin deformation is gated.
