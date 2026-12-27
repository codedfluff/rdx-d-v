/* notes.c - the notes in ~/Notes. */
#include "notes.h"
#include "fileops.h"

static const struct { const char *name; unsigned paper, bar, edge; } COLORS[NOTES_COLORS] = {
    {"Yellow", 0xFFF3AE, 0xF3DD74, 0xC9A52C}, {"Green", 0xDDF3C4, 0xBCE096, 0x7FAE4C}, {"Blue", 0xD3E9FB, 0xA9D0F2, 0x5B93C6},
    {"Pink", 0xFBD9E6, 0xF1B1CA, 0xC4708F}, {"Purple", 0xE6DDF8, 0xCDBCEF, 0x8E75C2}, {"White", 0xF7F7F4, 0xE1E1DC, 0x9C9C94},
};
unsigned notes_color(int color, int part) {
    if (color < 0 || color >= NOTES_COLORS) color = 0;
    return part == 0 ? COLORS[color].paper : part == 1 ? COLORS[color].bar : COLORS[color].edge;
}
const char *notes_color_name(int color) { return COLORS[color >= 0 && color < NOTES_COLORS ? color : 0].name; }

void notes_path(const char *name, char out[256]) { snprintf(out, 256, "%s/%s.txt", NOTES_FOLDER, name); }

static char *read_whole(const char *path) {
    i64 size;
    if (file_stat(path, &size, NULL) != 0 || size > 4 * 1024 * 1024) return NULL;
    char *text = malloc((size_t)size + 1);
    if (!text) return NULL;
    i64 n = file_read(path, text, (size_t)size);
    if (n < 0) {
        free(text);
        return NULL;
    }
    text[n] = 0;
    return text;
}

char *notes_read(const char *name) {
    char path[256];
    notes_path(name, path);
    return read_whole(path);
}

/* All of it or nothing: a crash in the middle leaves the old one. */
static int write_safely(const char *path, const char *text) {
    char part[270];
    snprintf(part, sizeof(part), "%s~", path);
    mkdir(NOTES_FOLDER);
    if (file_write(part, text, strlen(text)) < 0) {
        file_delete(part);
        return -1;
    }
    return file_replace(part, path);
}

int notes_write(const char *name, const char *text) {
    char path[256];
    notes_path(name, path);
    return write_safely(path, text);
}

/* ---- how they look ---- */

/* A line of it: "color on x y w h name". Returns the next line. */
static const char *look_line(const char *p, note_look *look) {
    int *into[] = {&look->color, &look->on, &look->x, &look->y, &look->w, &look->h};
    memset(look, 0, sizeof(*look));
    for (int i = 0; i < 6; i++) {
        *into[i] = atoi(p);
        while (*p && *p != ' ' && *p != '\n') p++;
        if (*p == ' ') p++;
    }
    int n = 0;
    for (; *p && *p != '\n'; p++)
        if (n < (int)sizeof(look->name) - 1) look->name[n++] = *p;
    look->name[n] = 0;
    return *p ? p + 1 : p;
}

int notes_look_keep(const note_look *look, int put) {
    char *old = read_whole(NOTES_LOOKS);
    size_t room = (old ? strlen(old) : 0) + 300, at = 0;
    char *text = malloc(room);
    if (!text) {
        free(old);
        return -1;
    }
    text[0] = 0;
    for (const char *p = old ? old : ""; *p;) {
        note_look other;
        const char *next = look_line(p, &other);
        if (strcmp(other.name, look->name)) {
            memcpy(text + at, p, (size_t)(next - p));
            at += (size_t)(next - p);
        }
        p = next;
    }
    if (put && (look->color || look->on)) snprintf(text + at, room - at, "%d %d %d %d %d %d %s\n", look->color, look->on, look->x, look->y, look->w, look->h, look->name);
    else text[at] = 0;
    int result = write_safely(NOTES_LOOKS, text);
    free(text);
    free(old);
    return result;
}

/* ---- the list ---- */

typedef struct { note_look *list; int count, max; } Listing;

static int list_one(const char *path, int is_folder, void *arg) {
    Listing *l = arg;
    const char *name = path_name(path);
    size_t n = strlen(name);
    if (is_folder || name[0] == '.' || n < 5 || strcmp(name + n - 4, ".txt") || n - 4 >= sizeof(l->list->name) || l->count == l->max) return 0;
    note_look *look = &l->list[l->count];
    memset(look, 0, sizeof(*look));
    if (file_stat(path, &look->size, &look->modified) != 0) return 0;
    memcpy(look->name, name, n - 4);
    l->count++;
    return 0;
}

int notes_list(note_look *list, int max) {
    Listing l = {list, 0, max};
    folder_each(NOTES_FOLDER, list_one, &l);
    char *looks = read_whole(NOTES_LOOKS);
    for (const char *p = looks ? looks : ""; *p;) {
        note_look look;
        p = look_line(p, &look);
        for (int i = 0; i < l.count; i++)
            if (!strcmp(list[i].name, look.name)) {
                look.modified = list[i].modified;
                look.size = list[i].size;
                list[i] = look;
            }
    }
    free(looks);
    for (int i = 1; i < l.count; i++) { /* the newest first */
        note_look it = list[i];
        int k = i;
        while (k > 0 && list[k - 1].modified < it.modified) list[k] = list[k - 1], k--;
        list[k] = it;
    }
    return l.count;
}

/* ---- names ---- */

const char *notes_title(const char *text, char *out, int max) {
    const char *p = text;
    int n = 0;
    while (*p) {
        const char *q = p;
        while (*q == ' ' || *q == '\t') q++;
        if (q[0] == '[' && q[1] && q[2] == ']' && q[3] == ' ') q += 4;
        while (*q == ' ' || *q == '\t' || *q == '#' || *q == '-' || *q == '*') q++;
        if (*q && *q != '\n') {
            while (*q && *q != '\n' && *q != '\r' && n < max - 1) out[n++] = *q++;
            out[n] = 0;
            utf8_trim(out);
            while (*q && *q != '\n') q++;
            return *q ? q + 1 : q;
        }
        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
    out[0] = 0;
    return p;
}

/* `wanted`, or with a number after it if that is taken. */
static void free_name(const char *wanted, char out[100]) {
    char path[256];
    snprintf(out, 100, "%s", wanted);
    for (int i = 2; i < 1000; i++) {
        notes_path(out, path);
        if (file_stat(path, NULL, NULL) < 0) return;
        snprintf(out, 100, "%s %d", wanted, i);
    }
}

int notes_new(note_look *look) {
    free_name(NOTES_NEW, look->name);
    return notes_write(look->name, "");
}

int notes_name(note_look *look, const char *text) {
    size_t n = strlen(NOTES_NEW);
    if (strncmp(look->name, NOTES_NEW, n) || (look->name[n] && look->name[n] != ' ')) return 0;
    char title[64], name[100], from[256], to[256];
    notes_title(text, title, 48);
    int k = 0;
    for (int i = 0; title[i]; i++) /* (what a file's name may not have, or is trouble in a terminal) */
        title[k++] = strchr("/\\:*?\"<>|", title[i]) || (unsigned char)title[i] < ' ' ? ' ' : title[i];
    while (k > 0 && (title[k - 1] == ' ' || title[k - 1] == '.')) k--;
    title[k] = 0;
    const char *t = title;
    while (*t == ' ' || *t == '.') t++;
    if (!*t || !strncmp(t, NOTES_NEW, n)) return 0;
    free_name(t, name);
    notes_path(look->name, from);
    notes_path(name, to);
    if (file_rename(from, to) != 0) return 0;
    if (look->color || look->on) notes_look_keep(look, 0);
    snprintf(look->name, sizeof(look->name), "%s", name);
    if (look->color || look->on) notes_look_keep(look, 1);
    return 1;
}
