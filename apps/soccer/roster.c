#include "roster.h"
#include "flags.h"

#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------ Name pools
 * Common surnames by language, plain ASCII (the HUD font has no
 * accents). Squads are random draws, so they are fictional; surnames
 * that would point at one famous player are left out. */

static const char *const POOL_PT_BR[] = {
    "Silveira", "Moraes", "Rezende", "Tavares", "Barbosa", "Campos", "Pacheco", "Cardoso",
    "Farias", "Peixoto", "Quintela", "Bittencourt", "Medeiros", "Lacerda", "Siqueira", "Rocha",
    "Nogueira", "Brandao", "Teixeira", "Gusmao", "Damasceno", "Valadares", "Arruda", "Fontes",
    "Prado", "Correia", "Leitao", NULL};
static const char *const POOL_PT[] = {
    "Sequeira", "Valente", "Mendonca", "Carvalhais", "Pinheiro", "Antunes", "Figueiras", "Gaspar",
    "Lobato", "Moita", "Branco", "Serrano", "Calado", "Aguiar", "Simoes", "Rebelo", "Brito",
    "Paiva", "Couto", "Esteves", "Garrido", "Matos", "Loureiro", "Teles", "Amaral", NULL};
static const char *const POOL_ES[] = {
    "Herrera", "Castillo", "Navarro", "Salazar", "Fuentes", "Ortega", "Medina", "Cabrera",
    "Aguilar", "Robles", "Pastor", "Ibarra", "Montero", "Delgado", "Escobar", "Villalobos",
    "Rosales", "Bermudez", "Soler", "Arenas", "Valdivia", "Cuesta", "Zamora", "Prieto", "Mora",
    "Cordero", NULL};
static const char *const POOL_RIOPLATA[] = {
    "Bustos", "Ferreyra", "Ledesma", "Arrieta", "Sosa", "Cattaneo", "Gorosito", "Villagra",
    "Olmedo", "Barrionuevo", "Acosta", "Peralta", "Lucero", "Maidana", "Godoy", "Bonfiglio",
    "Pereyra", "Abeijon", "Larrosa", "Garmendia", "Mansilla", "Ruffini", "Quiroga", "Echeverry",
    "Varela", "Benitez", NULL};
static const char *const POOL_DE[] = {
    "Brenner", "Hartmann", "Vogel", "Kessler", "Lindner", "Albrecht", "Seidel", "Kuhn", "Wendt",
    "Engel", "Haas", "Ludwig", "Franke", "Pohl", "Ritter", "Krause", "Winkler", "Busch", "Beck",
    "Stahl", "Graf", "Thiel", "Roth", "Dietrich", "Horn", "Vollmer", NULL};
static const char *const POOL_FR[] = {
    "Lefevre", "Garnier", "Rousseau", "Fontaine", "Chevalier", "Marchand", "Perrin", "Gauthier",
    "Bertrand", "Lemaire", "Dumont", "Renard", "Leclerc", "Barbier", "Mercier", "Faure", "Brun",
    "Colin", "Arnaud", "Picard", "Roussel", "Vasseur", "Delorme", "Masson", "Boyer", NULL};
static const char *const POOL_IT[] = {
    "Ferraro", "Colombo", "Bruno", "Galli", "Moretti", "Fontana", "Santoro", "Mariani", "Rinaldi",
    "Caruso", "Ferrara", "Gallo", "Martinelli", "Leone", "Longo", "Lombardo", "Serra", "Testa",
    "Bellini", "Grasso", "Pellegrino", "Barbieri", "Vitale", "Sala", "Monti", "Orsini", NULL};
static const char *const POOL_EN[] = {
    "Ashworth", "Pembridge", "Hollins", "Whitaker", "Marsh", "Fletcher", "Bramley", "Harding",
    "Pickering", "Thornton", "Holloway", "Kendall", "Radford", "Sutton", "Garside", "Lockwood",
    "Brindle", "Cartwright", "Dunmore", "Ellison", "Goodwin", "Hesketh", "Mallory", "Ogden",
    "Rowntree", "Stainton", NULL};
static const char *const POOL_US[] = {
    "Callahan", "Brennan", "Novak", "Whitfield", "Mercer", "Hayes", "Ramirez", "Carver", "Dillard",
    "Kowalski", "Ostrander", "Prescott", "Reyes", "Sorensen", "Talbot", "Vance", "Weston", "Yates",
    "Barlow", "Cortez", "Duffy", "Garrity", "Holcomb", "Jennings", "Monroe", "Okoye", NULL};
static const char *const POOL_NL[] = {
    "de Wit", "Bakker", "Visser", "Smit", "Meijer", "de Graaf", "Mulder", "Bos", "Vos", "Hendriks",
    "Dekker", "van Leeuwen", "Brouwer", "de Haan", "Kok", "Verhoeven", "Schouten", "Kuipers",
    "Postma", "Veenstra", "Huisman", "Prins", "Wouters", "Scholten", "Timmermans", NULL};
static const char *const POOL_HR[] = {
    "Babic", "Horvat", "Kovacevic", "Maric", "Juric", "Novak", "Tomic", "Bozic", "Vukovic", "Grgic",
    "Blazevic", "Kolar", "Lovric", "Pavic", "Sertic", "Tadic", "Zoric", "Klaric", "Dujmovic",
    "Galic", "Ivankovic", "Radic", "Petrinovic", "Vidakovic", "Matijevic", NULL};
static const char *const POOL_JA[] = {
    "Takahashi", "Watanabe", "Ito", "Yamamoto", "Nakamura", "Kobayashi", "Yamaguchi", "Matsumoto",
    "Inoue", "Kimura", "Hayashi", "Shimizu", "Yamazaki", "Mori", "Ikeda", "Hashimoto", "Ishikawa",
    "Ogawa", "Fujita", "Okada", "Goto", "Hasegawa", "Murakami", "Sakamoto", "Kondo", NULL};
static const char *const POOL_KO[] = {
    "Kim", "Lee", "Choi", "Jung", "Kang", "Cho", "Yoon", "Jang", "Lim", "Han", "Oh", "Seo", "Shin",
    "Kwon", "Ahn", "Song", "Yoo", "Hong", "Jeon", "Ko", "Moon", "Yang", "Bae", "Baek", "Heo", NULL};
static const char *const POOL_SV[] = {
    "Lindqvist", "Bergstrom", "Holm", "Sandberg", "Lundgren", "Ekstrom", "Nyberg", "Wallin",
    "Sjoberg", "Dahlberg", "Blomqvist", "Engstrom", "Hedlund", "Jonsson", "Kjellberg", "Lofgren",
    "Mattsson", "Nordin", "Ostlund", "Rydell", "Stenberg", "Viklund", "Akesson", "Hallberg", NULL};
static const char *const POOL_DA[] = {
    "Kristensen", "Madsen", "Thomsen", "Rasmussen", "Mortensen", "Andersen", "Christiansen",
    "Clausen", "Dahl", "Frandsen", "Holst", "Iversen", "Juhl", "Lauridsen", "Mikkelsen", "Nygaard",
    "Overgaard", "Pedersen", "Skov", "Steffensen", "Toft", "Winther", "Bach", "Lund", NULL};
static const char *const POOL_MA[] = {
    "El Amrani", "Bennani", "Tazi", "Alaoui", "Berrada", "Chraibi", "El Idrissi", "Fassi", "Haddad",
    "Kettani", "Lahlou", "Mansouri", "Naciri", "Ouazzani", "Rahmouni", "Sabri", "Tahiri",
    "Zerouali", "Benjelloun", "Bouazza", "Cherkaoui", "Daoudi", "Ghazali", "Jabri", "Lamrani", NULL};
static const char *const POOL_SN[] = {
    "Diop", "Ndiaye", "Fall", "Faye", "Sow", "Diallo", "Ba", "Mbaye", "Thiam", "Seck", "Diagne",
    "Ndour", "Camara", "Sy", "Dieng", "Niang", "Badji", "Sylla", "Wade", "Gaye", "Lo", "Tine",
    "Sarr", "Gueye", "Mbengue", NULL};
static const char *const POOL_GH[] = {
    "Mensah", "Owusu", "Asante", "Osei", "Agyeman", "Amoah", "Darko", "Frimpong", "Nkansah",
    "Ofori", "Opoku", "Sarpong", "Twumasi", "Acheampong", "Adjei", "Baffoe", "Danquah", "Gyamfi",
    "Kyei", "Manu", "Nyarko", "Quaye", "Tetteh", "Wiredu", "Bonsu", NULL};
static const char *const POOL_NG[] = {
    "Okafor", "Adeyemi", "Okonkwo", "Babatunde", "Eze", "Nwosu", "Ogunleye", "Uche", "Adebayo",
    "Chukwu", "Ibrahim", "Bello", "Okoro", "Olawale", "Onyekachi", "Nnamdi", "Afolabi", "Igwe",
    "Obi", "Okeke", "Salisu", "Usman", "Akinola", "Lawal", "Oyelaran", NULL};

static const struct {
    const char *code;
    const char *const *pool[2];   /* second may be NULL; both are mixed */
} LANG[] = {
    {"BRA", {POOL_PT_BR}}, {"ARG", {POOL_RIOPLATA}}, {"GER", {POOL_DE}}, {"FRA", {POOL_FR}},
    {"ITA", {POOL_IT}}, {"ESP", {POOL_ES}}, {"ENG", {POOL_EN}}, {"NED", {POOL_NL}},
    {"POR", {POOL_PT}}, {"BEL", {POOL_NL, POOL_FR}}, {"URU", {POOL_RIOPLATA, POOL_ES}},
    {"CRO", {POOL_HR}}, {"MEX", {POOL_ES}}, {"USA", {POOL_US}}, {"JPN", {POOL_JA}},
    {"KOR", {POOL_KO}}, {"SWE", {POOL_SV}}, {"DEN", {POOL_DA}}, {"MAR", {POOL_MA}},
    {"SEN", {POOL_SN}}, {"GHA", {POOL_GH}}, {"NGA", {POOL_NG}},
};

/* --------------------------------------------------------------- Squads */

static squad   squads[64];
static uint8_t loaded[64];
static char    dirs[4][1024];
static int     n_dirs;

void roster_add_dir(const char *dir) {
    if (n_dirs < 4 && dir && *dir) {
        snprintf(dirs[n_dirs++], sizeof dirs[0], "%s", dir);
        memset(loaded, 0, sizeof loaded);   /* re-read with the new search path */
    }
}

static uint32_t next(uint32_t *s) {
    *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5;
    return *s;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* The built-in eleven, in pick order: keeper, then centre-backs before
 * full-backs, and so on, so small sides get the central players. */
static void generate(squad *sq, int c) {
    static const struct { int number; roster_pos pos; } ELEVEN[11] = {
        {1, POS_GK}, {4, POS_DEF}, {5, POS_DEF}, {2, POS_DEF}, {3, POS_DEF},
        {8, POS_MID}, {6, POS_MID}, {7, POS_MID}, {11, POS_MID}, {9, POS_FWD}, {10, POS_FWD},
    };
    const char *code = country_get(c)->code;
    uint32_t seed = 2166136261u;
    for (const char *p = code; *p; p++) seed = (seed ^ (uint8_t)*p) * 16777619u;
    if (!seed) seed = 1;

    const char *const *pools[2] = {POOL_EN, NULL};
    for (size_t i = 0; i < sizeof LANG / sizeof LANG[0]; i++)
        if (!strcmp(LANG[i].code, code)) { pools[0] = LANG[i].pool[0]; pools[1] = LANG[i].pool[1]; }

    /* Shuffle the pool(s) together and deal from the top. */
    const char *deck[64];
    int n = 0;
    for (int k = 0; k < 2; k++)
        for (int i = 0; pools[k] && pools[k][i] && n < 64; i++) deck[n++] = pools[k][i];
    for (int i = n - 1; i > 0; i--) {
        int j = (int)(next(&seed) % (uint32_t)(i + 1));
        const char *t = deck[i]; deck[i] = deck[j]; deck[j] = t;
    }

    sq->n = 11;
    sq->from_file = 0;
    for (int i = 0; i < 11; i++) {
        squad_member *m = &sq->p[i];
        memset(m, 0, sizeof *m);
        m->number = ELEVEN[i].number;
        m->pos = ELEVEN[i].pos;
        snprintf(m->name, sizeof m->name, "%s", deck[i % n]);
        int r[3];
        for (int k = 0; k < 3; k++) r[k] = 58 + (int)(next(&seed) % 23u);   /* 58..80 */
        /* A lean per position: quick forwards, strong defenders, tireless
         * midfielders, slow keepers. */
        int ds = m->pos == POS_FWD ? 8 : m->pos == POS_GK ? -10 : 0;
        int dt = m->pos == POS_MID ? 8 : 0;
        int dg = m->pos == POS_DEF || m->pos == POS_GK ? 8 : 0;
        m->stats = (player_stats){clampi(r[0] + ds, 1, 99), clampi(r[1] + dt, 1, 99), clampi(r[2] + dg, 1, 99)};
    }
}

/* Accented Latin letters to their plain ASCII ones (U+00C0..U+017F). */
static const char FOLD_LATIN1[] =
    "AAAAAAACEEEEIIII" "DNOOOOOxOUUUUYTs" "aaaaaaaceeeeiiii" "dnooooo/ouuuuyty";
static const char FOLD_EXT_A[] =
    "AaAaAaCcCcCcCcDd" "DdEeEeEeEeEeGgGg" "GgGgHhHhIiIiIiIi" "IiJjJjKkkLlLlLlL"
    "lLlNnNnNnnNnOoOo" "OoOoRrRrRrSsSsSs" "SsTtTtTtUuUuUuUu" "UuUuWwYyYZzZzZzs";

/* UTF-8 (or plain ASCII) to what the HUD font can draw; other
 * characters are dropped. */
static void fold_ascii(char *dst, size_t cap, const char *src) {
    size_t n = 0;
    const unsigned char *s = (const unsigned char *)src;
    while (*s && n + 1 < cap) {
        unsigned cp;
        if (s[0] < 0x80) { cp = s[0]; s += 1; }
        else if ((s[0] & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) { cp = ((s[0] & 0x1Fu) << 6) | (s[1] & 0x3Fu); s += 2; }
        else { s++; while ((*s & 0xC0) == 0x80) s++; continue; }   /* 3- and 4-byte: drop */
        char c = 0;
        if (cp >= 0x20 && cp < 0x7F) c = (char)cp;
        else if (cp >= 0xC0 && cp < 0x100) c = FOLD_LATIN1[cp - 0xC0];
        else if (cp >= 0x100 && cp < 0x180) c = FOLD_EXT_A[cp - 0x100];
        if (c) dst[n++] = c;
    }
    dst[n] = 0;
}

static int parse_pos(const char *s, roster_pos *out) {
    static const char *const NAMES[4] = {"GK", "DEF", "MID", "FWD"};
    for (int i = 0; i < 4; i++) {
        const char *a = NAMES[i], *b = s;
        while (*a && toupper((unsigned char)*b) == *a) { a++; b++; }
        if (!*a && !*b) { *out = (roster_pos)i; return 1; }
    }
    return 0;
}

/* One line: number pos "name" [spd N] [sta N] [str N]. 1 ok, 0 blank or
 * comment, -1 error. */
static int parse_line(char *line, squad_member *m) {
    char *s = line;
    while (isspace((unsigned char)*s)) s++;
    if (!*s || *s == '#') return 0;
    memset(m, 0, sizeof *m);
    m->stats = (player_stats){70, 70, 70};
    m->from_file = 1;
    char *end;
    long num = strtol(s, &end, 10);
    if (end == s || num < 1 || num > 99) return -1;
    m->number = (int)num;
    s = end;
    while (isspace((unsigned char)*s)) s++;
    char pos[8];
    int k = 0;
    while (*s && !isspace((unsigned char)*s) && k < 7) pos[k++] = *s++;
    pos[k] = 0;
    if (!parse_pos(pos, &m->pos)) return -1;
    while (isspace((unsigned char)*s)) s++;
    char raw[64];
    k = 0;
    if (*s == '"') {
        s++;
        while (*s && *s != '"' && k < 63) raw[k++] = *s++;
        if (*s != '"') return -1;
        s++;
    } else {
        while (*s && !isspace((unsigned char)*s) && k < 63) raw[k++] = *s++;
    }
    raw[k] = 0;
    fold_ascii(m->name, sizeof m->name, raw);
    if (!m->name[0]) return -1;
    for (;;) {
        while (isspace((unsigned char)*s)) s++;
        if (!*s || *s == '#') break;
        char key[8];
        k = 0;
        while (*s && !isspace((unsigned char)*s) && k < 7) key[k++] = (char)tolower((unsigned char)*s++);
        key[k] = 0;
        long v = strtol(s, &end, 10);
        if (end == s) return -1;
        s = end;
        int *dst = !strcmp(key, "spd") ? &m->stats.spd : !strcmp(key, "sta") ? &m->stats.sta
                 : !strcmp(key, "str") ? &m->stats.str : NULL;
        if (!dst) return -1;
        *dst = clampi((int)v, 1, 99);
    }
    return 1;
}

static int load_file(squad *sq, int c) {
    const char *code = country_get(c)->code;
    for (int d = 0; d < n_dirs; d++) {
        char path[1100];
        snprintf(path, sizeof path, "%s/%s.txt", dirs[d], code);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        sq->n = 0;
        char line[512];
        int ln = 0;
        while (fgets(line, sizeof line, f)) {
            ln++;
            line[strcspn(line, "\r\n")] = 0;
            squad_member m;
            int r = parse_line(line, &m);
            if (r < 0) { fprintf(stderr, "%s:%d: can't read this player, skipped\n", path, ln); continue; }
            if (r == 0) continue;
            int dup = 0;
            for (int i = 0; i < sq->n; i++) dup |= sq->p[i].number == m.number;
            if (dup) { fprintf(stderr, "%s:%d: number %d is taken, skipped\n", path, ln, m.number); continue; }
            if (sq->n == SQUAD_MAX) { fprintf(stderr, "%s:%d: squad full (%d)\n", path, ln, SQUAD_MAX); break; }
            sq->p[sq->n++] = m;
        }
        fclose(f);
        sq->from_file = sq->n > 0;
        return sq->from_file;
    }
    return 0;
}

const squad *roster_get(int c) {
    if (c < 0 || c >= country_count()) c = 0;
    squad *sq = &squads[c];
    if (loaded[c]) return sq;
    loaded[c] = 1;
    squad gen;
    generate(&gen, c);
    if (!load_file(sq, c)) { *sq = gen; return sq; }
    /* Fill up from the built-in eleven with numbers the file left free,
     * so any side size can be picked. */
    for (int i = 0; i < gen.n && sq->n < SQUAD_MAX; i++) {
        int taken = 0;
        for (int k = 0; k < sq->n; k++) taken |= sq->p[k].number == gen.p[i].number;
        if (!taken) sq->p[sq->n++] = gen.p[i];
    }
    return sq;
}

void roster_pick(const squad *sq, const roster_pos *slot_pos, int n, int *out) {
    uint8_t used[SQUAD_MAX] = {0};
    for (int s = 0; s < n; s++) {
        int got = -1;
        for (int i = 0; i < sq->n && got < 0; i++)
            if (!used[i] && sq->p[i].pos == slot_pos[s]) got = i;
        for (int i = 0; i < sq->n && got < 0; i++)
            if (!used[i] && (sq->p[i].pos != POS_GK || slot_pos[s] == POS_GK)) got = i;
        for (int i = 0; i < sq->n && got < 0; i++)
            if (!used[i]) got = i;
        out[s] = got < 0 ? 0 : got;
        if (got >= 0) used[got] = 1;
    }
}

void roster_write(FILE *f, int c) {
    static const char *const POS[4] = {"GK ", "DEF", "MID", "FWD"};
    const squad *sq = roster_get(c);
    fprintf(f, "# %s (%s): number position \"shirt name\" spd sta str (1..99)\n",
            country_get(c)->name, country_get(c)->code);
    for (int i = 0; i < sq->n; i++) {
        const squad_member *m = &sq->p[i];
        char q[ROSTER_NAME_MAX + 3];
        snprintf(q, sizeof q, "\"%s\"", m->name);
        fprintf(f, "%-2d  %s  %-16s spd %d  sta %d  str %d\n", m->number, POS[m->pos], q,
                m->stats.spd, m->stats.sta, m->stats.str);
    }
}
