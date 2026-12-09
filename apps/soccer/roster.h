#ifndef SOCCER_ROSTER_H
#define SOCCER_ROSTER_H

#include <stdio.h>

/* Squads: who plays for each country. Built in: every country gets 11
 * fictional players, names drawn from name pools by language and seeded
 * by the country code (the same squad every match). A file
 * <dir>/<CODE>.txt in a roster directory overrides it, one player per
 * line:
 *
 *     # number position "shirt name" [spd N] [sta N] [str N]
 *     9  FWD  "Silveira"  spd 82 sta 70 str 64
 *     1  GK   "Barros"
 *
 * Positions GK / DEF / MID / FWD; stats 1..99 (default 70). Names are
 * folded to ASCII for the HUD font (accents dropped). Places the file
 * doesn't fill are taken by the built-in squad, so a file can name just
 * a few players. Players are picked keeper first, then by position, in
 * the order the file lists them. */

#define SQUAD_MAX        30
#define ROSTER_NAME_MAX  20

/* Same order as player_role in match.h. */
typedef enum { POS_GK, POS_DEF, POS_MID, POS_FWD } roster_pos;

/* Ratings, 1..99. Nothing reads them yet (backlog #1). */
typedef struct { int spd, sta, str; } player_stats;

typedef struct {
    int          number;
    roster_pos   pos;
    char         name[ROSTER_NAME_MAX];   /* shirt name, ASCII */
    player_stats stats;
    int          from_file;
} squad_member;

typedef struct {
    int          n;
    squad_member p[SQUAD_MAX];
    int          from_file;               /* a roster file was read */
} squad;

/* Directories searched, in the order added, for <CODE>.txt. */
void roster_add_dir(const char *dir);

/* The squad of country `c` (index into flags.c), loaded on first use. */
const squad *roster_get(int c);

/* Fill slots 0..n-1 (slot_pos[i] each) with distinct squad indices:
 * the first unused member with the slot's position, else the first
 * unused outfield one (any one for the keeper slot). */
void roster_pick(const squad *sq, const roster_pos *slot_pos, int n, int *out);

/* The squad in the file format, to start a roster file from. */
void roster_write(FILE *f, int c);

#endif
