# soccer — resume context

**Status:** a working prototype in `apps/soccer/` (rules, AI, replays, night mode, shadows, sphere-skeleton figures, fouls with free kicks and penalties). `README.md` here is the backlog of what comes next, written down on 2026-12-09. Done since: #6 (replay follow camera) and the first part of #7 (a "B REPLAY" prompt at dead balls; no moment scoring yet).

## Suggested order

Cheap, self-contained items first, then the data model that several others hang off, then the big gameplay one:

1. **#6 Replay follow camera tracks the carrier.** A small `render.c` change.
2. **#3 Wind-up grows with the charge.** A backswing timer in `match.c` plus the figure pose.
3. **#5 + #4 Kits and rosters together.** One per-country data file (kit colours and pattern, squad names, numbers, positions). Kits replace the flag texture. Names go in the HUD.
4. **#1 Stats.** Read from the roster: speed, stamina (energy and a HUD bar), strength (contact weighting). Team strength and AI difficulty come out of it.
5. **#9 then #8 Officials.** Linesmen first (they just track `match_offside_line` along a touchline), then the referee's diagonal run, signals, and later cards.
6. **#7 Replays of good moments.** Moment scoring while recording, a replay prompt at dead balls, then a full-time highlights reel.
7. **#2 Headers.** The largest: a new contact zone, jumping for outfield players, controls, AI going for crosses, and an animation clip.

## Decided

- Player names are **fictional**, generated per country, not real players. Real names can be typed into the roster files by hand.
- Kits are inspired by national colours, with our own designs: no crests or makers' logos.
- New visual-only systems keep the rule the figures follow: all state the renderer needs lives in `match` (so replays show it), and the drawing is a pure function of it.

## Open questions

See each item in `README.md`. The main ones:
- **Stats:** realistic ratings per country, or one difficulty slider per team?
- **Headers:** auto-jump or a button?
- **Replays of good moments:** offered with a prompt, or auto-played for the very best?
- **Referee:** does the ball collide with them? Cards?

## Known quirk

At a goal kick, an AI rival who walks into the box gets pushed back out every few frames (`keep_back`), so you see it pop about 0.6 m at a time. It's visible live. Play replays start after the restart, so they don't show it.

## Next concrete step

#3: a backswing timer after K is released, `0.06 + 0.25 × charge` seconds before the ball leaves, with the figure's leg drawn back in proportion.
