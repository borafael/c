Sphere soccer squads
====================

Every country has a built-in squad of 11 made-up players. To change one,
put a file named after the country's code here (BRA.txt, ARG.txt, ...;
`soccer --list-teams` lists the codes). One player per line:

    # number  position  "shirt name"  spd N  sta N  str N
    1   GK   "Barros"      spd 55  sta 70  str 75
    9   FWD  "Silveira"    spd 82  sta 70  str 64
    10  FWD  "Da Costa"

- number: 1..99, each once.
- position: GK, DEF, MID or FWD.
- name: in quotes if it has spaces. Accents are dropped for the HUD font.
- spd / sta / str: ratings 1..99 (default 70). Not used by the game yet.
- Lines starting with # are comments.

Players are picked keeper first, then by position, in the order the file
lists them. A file can name just a few players: the built-in squad fills
the rest (with the numbers the file left free).

Start from the built-in squad with:

    soccer --dump-roster BRA > rosters/BRA.txt

The game looks for this folder next to the program and in the current
directory; --rosters DIR adds another place, searched first.
