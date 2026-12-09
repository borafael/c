# soccer — feature backlog

Sphere soccer is a working prototype in `apps/soccer/`. This is the list of features planned next. For each one: what it is, how it would fit the code as it stands, and the open questions. Status and the suggested order are in `CLAUDE.md`.

## 1. Player stats: speed, stamina, strength

Each player gets a few ratings, about 0–100:

- **Speed** scales `PLAYER_SPEED` / `KEEPER_SPEED` and acceleration (`PLAYER_ACCEL`) per player.
- **Stamina** sets the size of an energy pool. Sprinting (SHIFT, and AI `sprint`) drains it; walking or standing refills it. When it runs low, sprint gets weaker and then stops working. The HUD shows a small bar for your active player. Over a whole match, energy can also slowly wear down, so late games get tired.
- **Strength** decides body contact. In `move_players`, the overlap split and the cancelled closing speed are weighted by strength instead of 50/50, so a strong player shoulders a weak one aside. It could also decide what happens when a rival touches the carried ball (today anyone touching it takes it): a strong carrier might keep it some of the time.
- Later, maybe also passing, shooting and tackling: aim error, shot power, and slide reach (`SLIDE_LEG`).

**Where it lives:** a `player_stats` struct in `player` (`match.h`), filled from the roster (#4). The AI reads the same numbers, so team ratings (stronger and weaker nations) and AI difficulty come out of this almost for free.

**Open:** are ratings real-ish per country, or one slider per team (difficulty)? How visible should they be (a team screen in the menu)?

## 2. Headers

Today a ball above the player's sphere just bounces off it. Outfield players should be able to jump and head it:

- **Rule:** a header zone above the sphere, around head height (the figure's head is about 1.8 m up). A ball reached there can be headed toward a target. Jumping is a new player state (`PS_JUMP`, or `PS_AIRBORNE` with a flag), reusing the dive's ballistic arc (`JUMP_SPEED`) without the hands.
- **Control:** when a high ball drops near you, J heads it to a team-mate and K heads it at goal. With nothing pressed, a ball in the zone could be cushioned down (the `CONTROL_SPEED` rule applied at head height).
- **AI:** attackers go for crosses and corners in the air (where the ball will come down: `ai_intercept` with the arc), defenders head clear, and corners and chips aim at heads.
- **Figures:** a `ACT_HEADER` clip in `anim.c` (jump, neck snap) plus `lift` while airborne.

**Open:** auto-jump or a button? How strong headed shots are compared with kicks. Keepers punch instead of heading?

## 3. Kick wind-up that grows with the charge — done

Today `BALL_WINDUP` only swings the ball round to the kick angle (`WINDUP_REVS`), so a full-power shot leaves as quickly as a tap. Change: after K is released, add a **backswing** of about `0.06 + 0.25 × charge` seconds before the ball goes. A big shot is then readable, and a defender can block or tackle it in that gap. The figure's `WINDUP_POSE` would draw the leg back in proportion to the charge.

**Open:** should passes (J) get a smaller version of it? Does the AI hold back power under pressure?

**Done:** `PS_KICK`. The backswing is `match_backswing(power) = 0.04 + 0.16 × power` s, with power taken from the kick's speed (12 m/s → 0, 34 m/s → 1), so passes get a short one too. The first try (`0.06 + 0.25 × power`) cut 5-a-side goals from 31 to 21 over 6 seeds: defenders stepped into the line. The shorter one gives 33.

## 4. Rosters and player names — done

Each team gets a squad: name, shirt number, position and the stats from #1. The HUD shows **the name (and number) of the player you control**, e.g. in a corner or above the yellow ring, plus who is on the ball.

- **Data:** one text file per country (like `apps/ricochet/levels/`), e.g. `rosters/BRA.txt` with lines like `9 FWD  "Name"  spd 82 sta 70 str 64`. It's parsed at start and falls back to generated names.
- **Names:** fictional names generated per country (name pools by language), not real players. That avoids using real people's names and likenesses. You can type real ones into the files yourself if you want.
- The match picks the first N from the squad for `--players N`, keeper first. Substitutions come much later.

**Done:** `roster.c`. Built-in squads of 11 (names from per-language pools, seeded by the country code, so the same every match), overridden by `rosters/CODE.txt` (format in `apps/soccer/rosters/README.txt`; a file can name just a few players, the built-in squad fills the rest). Picked keeper first then by position. The HUD shows your player and the carrier ("9 SILVEIRA") in the bottom corners and the scorer under GOAL. `--dump-roster CODE` prints a squad to start a file from. Stats columns are read and stored but unused until #1.

## 5. Real kits instead of flags — done (figures)

A kit table per country: **shirt, shorts and socks colours plus a pattern** (plain, vertical stripes, hoops, sash, halves), with home and away versions. Away is used when the two kits clash; "clash" is a colour-distance check like the one `figure_kit_add` already does for shorts.

- **Figures:** chest and shoulders in the shirt, the hips sphere and knees in the shorts, boots as they are. The pattern on the chest sphere is a baked texture (`texgen.c` already bakes per-player sphere textures each frame), with the **shirt number** on the back.
- **Sphere mode:** the single sphere wears the kit texture instead of the flag.
- The flag could stay as a small crest on the chest, and in the HUD and menus.
- Colours are inspired by each country's usual colours. The designs are our own, with no federation crests or makers' logos.

**Done:** `kit.c` for the figures only; plain spheres keep the flag (decided). Home / away per country, patterns plain, stripes, hoops, sash, halves, checks and a chest band; the away side changes when the shirts are closer than a redmean colour distance; keepers get a plain kit unlike both. Sleeves are the shoulder and elbow spheres, socks the knees. The number is on the back (white or near-black, outlined on patterns). No socks / shorts clash check yet.

## 6. The follow camera in replays tracks the ball carrier — done

When a replay uses the follow camera, it should follow **whoever has the ball** in the replayed frame (or whoever is nearest a loose ball), not the live game's selected player. A small change in `render.c` (`follow_camera` picks "who"), passing a "replay" mode. Probably also a bit more smoothing so it doesn't snap between players on every pass.

## 7. Replays of good moments, not just goals

The 12-second ring buffer (`replay.c`) already holds everything, so most of the work is deciding **when a moment is worth showing**:

- **Score each moment** while recording. Points for a shot on target, a save (more for a dive), a near miss (the ball crossing the goal line within about 1.5 m of a post or the bar), a hard shot (over about 20 m/s at goal), a foul (with the scatter), a slide that wins it, a long dribble past several players.
- **When play stops** (ball out, foul, save held) and the last few seconds scored high, offer it: a "B REPLAY" prompt during the dead-ball pause. Very high scores (post, worldie save) could auto-replay the way goals do. A plain throw-in after midfield play scores about 0, so it never offers.
- **Highlights at full time:** a reel of the best moments. The ring only keeps 12 s, so each marked moment would be copied out when it happens, at a lower rate (e.g. 30 Hz, about 0.3 MB/s, so 10 s ≈ 3.6 MB) and kept up to a cap (e.g. the 6 best).

**Open:** offer only, or auto-play the top ones? How long the replay clip is (from the last restart or a fixed few seconds).

**Done so far (the "replay button"):** at every dead ball a "B REPLAY" prompt shows the play that led to it: from the kick that started it, up to 7 s, slowing for the last 1.5 s. It's offered once per play, only for plays of at least 2 s. There's no moment scoring yet: every dead ball offers, and nothing plays automatically.

## 8. Referee

A referee figure (black kit, sphere skeleton) who **follows play**: the classic diagonal path, staying 10–20 m from the ball, out of passing lanes and on the side away from the play. It's visual first: a kinematic body that players and the ball avoid, or that the ball can actually hit (in real football that's play on). The referee points the direction of free kicks, raises an arm for an indirect free kick, and later shows cards.

**Open:** whether the ball collides with the referee. Cards: yellow for reckless (repeat) fouls, red for a last-man foul?

## 9. Assistant referees (linesmen)

Two assistants, each running one touchline for one half of the pitch, **level with the second-last defender**. `match_offside_line` already computes that line, so they show it visually as a side effect. They raise the flag on offside (the restart already knows `restart_offside`) and point the direction at throw-ins and corners. Cheap to add once the referee figure exists, and they make offside easier to read.

## Leftovers from earlier sessions

- A pass-power meter or a heavy first touch (offered earlier, not built).
- Team ratings / AI difficulty, which mostly falls out of #1 and #4.
- Night mode and figures as title-menu options (flag and keys only for now).
- Shadows on by default on the GPU backend (they run smoothly on a real card).
- Point lights in `libs/raytrace` (true floodlight falloff and shadows that change angle across the pitch).
- Without `--figures`, a fouled sphere just stops: maybe a wobble or a spin.
- Yellow and red cards (with #8).
