/* rdx_game.c - the side of the port that knows Doom: input, the text patches
   in a game's data (DEHACKED), the data files, and quitting. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "d_englsh.h"
#include "d_event.h"
#include "deh_main.h"
#include "deh_misc.h"
#include "doomkeys.h"
#include "doomstat.h"
#include "i_system.h"
#include "info.h"
#include "m_controls.h"
#include "rdx_port.h"
#include "w_file.h"
#include "w_wad.h"
#include "z_zone.h"

extern int prndindex; /* (m_random.c: how far the game is in its table of dice) */

extern boolean menuactive, sendpause;
extern int usemouse, dclick_use, vanilla_savegame_limit, vanilla_demo_limit;

/* ---------------------------------------------------------------- input */

void game_prepare(void) {
    key_strafeleft = ',';  /* (A and D are sent as these, W and S as the arrows) */
    key_straferight = '.';
    key_fire = KEY_RCTRL;
    key_use = ' ';
    key_prevweapon = '[';
    key_nextweapon = ']';
    mousebstrafe = -1;
    mousebforward = -1;
    mousebuse = 1; /* the right button opens doors */
    dclick_use = 0;
    usemouse = 1;
    vanilla_savegame_limit = vanilla_demo_limit = 0;
}

/* What happened since the last step of the game. A key that went down and up
   within one step is held until the next one, or the game would miss it. */
typedef struct { int type, a, b, c; } Happening;
static Happening waiting[256];
static int first, count;
static int mouse_buttons, mouse_x;

static void happens(int type, int a, int b, int c) {
    if (count == 256) return;
    waiting[(first + count++) % 256] = (Happening){type, a, b, c};
}

void game_key(int down, int key, int typed) { happens(down ? ev_keydown : ev_keyup, key, typed, 0); }

void game_mouse(int buttons, int dx) {
    mouse_x += dx;
    if (buttons == mouse_buttons && dx) return;
    mouse_buttons = buttons;
    happens(ev_mouse, buttons, 0, 0);
}

void game_key_wheel(int by) {
    int key = by > 0 ? key_nextweapon : key_prevweapon;
    game_key(1, key, 0);
    game_key(0, key, 0);
}

static int dead[MAXPLAYERS]; /* the step at which each player died */

/* For the log: which level is played, and how it ended. */
static void note(void) {
    static int state = -1, level = -1, demo = -1;
    int now = gameepisode * 100 + gamemap;
    if (!gamemap) return; /* (still starting) */
    for (int i = 0; i < MAXPLAYERS && gamestate == GS_LEVEL; i++) {
        if (!playeringame[i] || players[i].playerstate != PST_DEAD) dead[i] = 0;
        else if (!dead[i]) dead[i] = leveltime;
    }
    if (state == gamestate && level == now && demo == demoplayback) return;
    if (gamestate == GS_INTERMISSION && state == GS_LEVEL) printf("doom: level finished\n");
    if (gamestate == GS_LEVEL)
        printf("doom: %s E%dM%d, skill %d, health %d\n", demoplayback ? "demo of" : "playing", gameepisode, gamemap, gameskill + 1, players[consoleplayer].health);
    fflush(stdout);
    state = gamestate;
    level = now;
    demo = demoplayback;
}

/* How a demo came out: the same on every machine, or it went astray. */
void game_result(void) {
    player_t *p = &players[consoleplayer];
    if (!p->mo) return;
    printf("doom: result E%dM%d after %d steps: at %d %d, health %d, killed %d of %d, items %d, secrets %d, dice %d\n", gameepisode, gamemap, leveltime,
           p->mo->x >> FRACBITS, p->mo->y >> FRACBITS, p->health, p->killcount, totalkills, p->itemcount, p->secretcount, prndindex);
    for (int i = 0; i < MAXPLAYERS; i++)
        if (playeringame[i]) printf("doom: player %d %s %d\n", i, dead[i] ? "died at step" : "alive, health", dead[i] ? dead[i] : players[i].health);
    fflush(stdout);
}

/* Doom asks before each of its steps. */
void I_GetEvent(void) {
    static int pressed[32];
    int n = 0, buttons_told = 0;
    note();
    port_events();
    while (count) {
        Happening h = waiting[first];
        if (h.type == ev_keyup) {
            for (int i = 0; i < n; i++)
                if (pressed[i] == h.a) goto later;
        }
        if (h.type == ev_mouse && buttons_told) break;
        event_t e = {h.type, h.a, h.b, h.c};
        if (h.type == ev_keydown && n < 32) pressed[n++] = h.a;
        if (h.type == ev_mouse) {
            buttons_told = 1;
            e.data2 = mouse_x * 4;
            mouse_x = 0;
        }
        D_PostEvent(&e);
        first = (first + 1) % 256;
        count--;
    }
later:
    if (mouse_x && !buttons_told) {
        event_t e = {ev_mouse, mouse_buttons, mouse_x * 4, 0};
        mouse_x = 0;
        D_PostEvent(&e);
    }
}

int vanilla_keyboard_mapping = 0; /* (names are typed as the keyboard says) */
void I_InitInput(void) {}

int game_wants_mouse(void) { return gamestate == GS_LEVEL && !menuactive && !paused && !demoplayback; }

void game_away(int away) {
    static int by_us;
    if (away && usergame && !demoplayback && gamestate == GS_LEVEL && !menuactive && !paused) sendpause = by_us = 1;
    else if (!away && by_us && paused) sendpause = 1;
    if (!away) by_us = 0;
}

void game_quit(void) { I_Quit(); }
void D_Endoom(void) {}

/* ---------------------------------------------------------------- data files:
   whole in memory, so that nothing is read twice and nothing waits */

static void close_wad(wad_file_t *wad) {
    free(wad->mapped);
    free(wad);
}

static size_t read_wad(wad_file_t *wad, unsigned int offset, void *buffer, size_t len) {
    if (offset >= wad->length) return 0;
    if (len > wad->length - offset) len = wad->length - offset;
    memcpy(buffer, wad->mapped + offset, len);
    return len;
}

static wad_file_class_t whole_files = {NULL, close_wad, read_wad};

wad_file_t *W_OpenFile(char *path) {
    int size;
    byte *data = port_read_file(path, &size);
    if (!data) return NULL;
    wad_file_t *wad = malloc(sizeof(*wad));
    wad->file_class = &whole_files;
    wad->mapped = data;
    wad->length = (unsigned)size;
    return wad;
}

void W_CloseFile(wad_file_t *wad) { close_wad(wad); }
size_t W_Read(wad_file_t *wad, unsigned int offset, void *buffer, size_t len) { return read_wad(wad, offset, buffer, len); }

/* ---------------------------------------------------------------- DEHACKED:
   the texts and the timing of pictures that a game's data changes. (What
   Freedoom uses of it; what is left out is said at the start.) */

/* What patches for other games change besides; here always as it was. */
int deh_initial_health = DEH_DEFAULT_INITIAL_HEALTH;
int deh_initial_bullets = DEH_DEFAULT_INITIAL_BULLETS;
int deh_max_health = DEH_DEFAULT_MAX_HEALTH;
int deh_max_armor = DEH_DEFAULT_MAX_ARMOR;
int deh_green_armor_class = DEH_DEFAULT_GREEN_ARMOR_CLASS;
int deh_blue_armor_class = DEH_DEFAULT_BLUE_ARMOR_CLASS;
int deh_max_soulsphere = DEH_DEFAULT_MAX_SOULSPHERE;
int deh_soulsphere_health = DEH_DEFAULT_SOULSPHERE_HEALTH;
int deh_megasphere_health = DEH_DEFAULT_MEGASPHERE_HEALTH;
int deh_god_mode_health = DEH_DEFAULT_GOD_MODE_HEALTH;
int deh_idfa_armor = DEH_DEFAULT_IDFA_ARMOR;
int deh_idfa_armor_class = DEH_DEFAULT_IDFA_ARMOR_CLASS;
int deh_idkfa_armor = DEH_DEFAULT_IDKFA_ARMOR;
int deh_idkfa_armor_class = DEH_DEFAULT_IDKFA_ARMOR_CLASS;
int deh_bfg_cells_per_shot = DEH_DEFAULT_BFG_CELLS_PER_SHOT;
int deh_species_infighting = DEH_DEFAULT_SPECIES_INFIGHTING;

typedef struct Text {
    char *from, *to;
    struct Text *next;
} Text;
static Text *texts[256];

static unsigned hash(const char *s) {
    unsigned h = 5381;
    while (*s) h = h * 33 + (unsigned char)*s++;
    return h % 256;
}

char *DEH_String(char *s) {
    for (Text *t = texts[hash(s)]; t; t = t->next)
        if (!strcmp(t->from, s)) return t->to;
    return s;
}

void DEH_AddStringReplacement(char *from, char *to) {
    Text *t;
    unsigned h = hash(from);
    for (t = texts[h]; t && strcmp(t->from, from); t = t->next) {}
    if (!t) {
        t = malloc(sizeof(*t));
        t->from = strdup(from);
        t->next = texts[h];
        texts[h] = t;
    }
    t->to = strdup(to);
}

/* A changed text may be printed with the values of the old one only if it
   asks for the same ones. */
static char *same_values(char *from) {
    char *to = DEH_String(from), *a = from, *b = to;
    for (;;) {
        while (*a && *a != '%') a++;
        while (*b && *b != '%') b++;
        if (!*a || !*b) return *a || *b ? from : to;
        a += 1 + strspn(a + 1, "0123456789.-+ #l");
        b += 1 + strspn(b + 1, "0123456789.-+ #l");
        if (*a != *b) return from;
        a++, b++;
    }
}

void DEH_printf(char *format, ...) {
    va_list ap;
    va_start(ap, format);
    vprintf(same_values(format), ap);
    va_end(ap);
}

void DEH_fprintf(FILE *f, char *format, ...) {
    va_list ap;
    va_start(ap, format);
    vfprintf(f, same_values(format), ap);
    va_end(ap);
}

void DEH_snprintf(char *to, size_t size, char *format, ...) {
    va_list ap;
    va_start(ap, format);
    vsnprintf(to, size, same_values(format), ap);
    va_end(ap);
}

/* The texts that have names in such a patch. */
static const struct { const char *name; char *text; } NAMED[] = {
#include "rdx_texts.h"
};

static void set_text(const char *name, char *value) {
    /* \n and the like in it */
    char *to = value;
    for (char *from = value; *from; from++) {
        if (*from == '\\' && from[1] == 'n') *to++ = '\n', from++;
        else if (*from == '\\' && from[1]) *to++ = *++from;
        else *to++ = *from;
    }
    *to = 0;
    for (size_t i = 0; i < sizeof(NAMED) / sizeof(NAMED[0]); i++)
        if (!strcasecmp(NAMED[i].name, name) && strcmp(NAMED[i].text, value)) DEH_AddStringReplacement(NAMED[i].text, value);
}

static void patch(char *all) {
    enum { NOTHING, FRAME, STRINGS } what = NOTHING;
    int number = 0, left_out = 0;
    char value[4096] = "", name[64] = "";
    int more = 0;
    for (char *line = all; line && *line;) {
        char *end = strchr(line, '\n'), *next = end ? end + 1 : NULL;
        if (end) *end = 0;
        size_t n = strlen(line);
        while (n && isspace((unsigned char)line[n - 1])) line[--n] = 0;
        while (isspace((unsigned char)*line)) line++;
        if (more) goto text; /* (the line before ended in a backslash) */
        if (!*line || *line == '#') goto done;
        if (!strcasecmp(line, "[STRINGS]")) {
            what = STRINGS;
            goto done;
        }
        if (*line == '[') {
            what = NOTHING;
            goto done;
        }
        char *equals = strchr(line, '=');
        if (!equals) {
            what = sscanf(line, "Frame %d", &number) == 1 ? FRAME : NOTHING;
            if (what == NOTHING && sscanf(line, "%*[A-Za-z] %d", &number) == 1 && strncasecmp(line, "par", 3)) left_out++;
            goto done;
        }
        if (what == NOTHING) goto done;
        n = strcspn(line, " \t=");
        if (what == STRINGS) {
            if (n >= sizeof(name)) goto done;
            memcpy(name, line, n);
            name[n] = 0;
            value[0] = 0;
            line = equals + 1;
            while (isspace((unsigned char)*line)) line++;
        text:
            n = strlen(line);
            more = n && line[n - 1] == '\\';
            if (more) line[n - 1] = 0;
            if (strlen(value) + strlen(line) < sizeof(value)) strcat(value, line);
            if (!more) set_text(name, value);
            goto done;
        }
        if (number >= 0 && number < NUMSTATES) {
            int v = atoi(equals + 1);
            state_t *s = &states[number];
            if (!strncasecmp(line, "Sprite number", 13) && v >= 0 && v < NUMSPRITES) s->sprite = v;
            else if (!strncasecmp(line, "Sprite subnumber", 16)) s->frame = v;
            else if (!strncasecmp(line, "Duration", 8)) s->tics = v;
            else if (!strncasecmp(line, "Next frame", 10) && v >= 0 && v < NUMSTATES) s->nextstate = v;
        }
    done:
        line = next;
    }
    if (left_out) printf("DEHACKED: %d changes to other things than texts and frames are left out\n", left_out);
}

int DEH_LoadLump(int lump, boolean allow_long, boolean allow_error) {
    int size = W_LumpLength(lump);
    char *text = malloc(size + 1);
    W_ReadLump(lump, text);
    text[size] = 0;
    patch(text);
    free(text);
    return 1;
}

int DEH_LoadLumpByName(char *name, boolean allow_long, boolean allow_error) {
    int lump = W_CheckNumForName(name);
    return lump >= 0 && DEH_LoadLump(lump, allow_long, allow_error);
}

int DEH_LoadFile(char *path) {
    int size;
    char *text = (char *)port_read_file(path, &size);
    if (!text) return 0;
    text = realloc(text, size + 1);
    text[size] = 0;
    patch(text);
    free(text);
    return 1;
}

void DEH_ParseCommandLine(void) {}
void DEH_Checksum(sha1_digest_t digest) { memset(digest, 0, sizeof(sha1_digest_t)); }
