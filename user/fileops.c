/* fileops.c - copying, deleting and the Trash (see fileops.h). */
#include "fileops.h"

const char *path_name(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

/* Call `each` for everything in a folder (names are gathered first, so it
   may add and remove things). Stops at the first failure. */
int folder_each(const char *folder, int (*each)(const char *path, int is_folder, void *arg), void *arg) {
    char here[PATH_ROOM], name[128];
    getcwd(here, sizeof(here));
    if (chdir(folder) != 0) return -1;
    size_t len = 0, room = 4096;
    char *names = malloc(room);
    i64 size;
    for (int i = 0; names && (size = file_list(i, name, sizeof(name))) != -1; i++) {
        size_t n = strlen(name);
        if (len + n + 2 > room) {
            char *more = realloc(names, room *= 2);
            if (!more) free(names);
            names = more;
            if (!names) break;
        }
        names[len] = size == -2 ? '/' : '-';
        memcpy(names + len + 1, name, n + 1);
        len += n + 2;
    }
    chdir(here);
    if (!names) return -1;
    int result = 0;
    for (size_t at = 0; at < len && result == 0; at += strlen(names + at) + 1) {
        char path[PATH_ROOM];
        if (snprintf(path, sizeof(path), "%s/%s", strcmp(folder, "/") ? folder : "", names + at + 1) >= (int)sizeof(path)) result = -1;
        else result = each(path, names[at] == '/', arg);
    }
    free(names);
    return result;
}

typedef struct {
    const char *from, *to;
} Move;

static int copy_one(const char *path, int is_folder, void *arg) {
    const Move *m = arg;
    char to[PATH_ROOM];
    (void)is_folder;
    if (snprintf(to, sizeof(to), "%s%s", m->to, path + strlen(m->from)) >= (int)sizeof(to)) return -1;
    return tree_copy(path, to);
}

void (*tree_copied)(i64 bytes);

/* 1: a folder, 0: a file or a link (that is not followed), -1: nothing. */
static int kind_of(const char *path) {
    file_info f;
    return file_look(path, &f, 0) ? -1 : f.kind == KIND_FOLDER;
}

int tree_copy(const char *from, const char *to) {
    char leads[LINK_ROOM];
    if (file_link_target(from, leads, sizeof(leads)) >= 0) return file_link(leads, to);
    int kind = file_stat(from, NULL, NULL);
    if (kind == 1) {
        size_t n = strlen(from);
        if (!strncmp(to, from, n) && to[n] == '/') return -1; /* (into itself: it would never end) */
        if (mkdir(to) != 0) return -1;
        Move m = {from, to};
        return folder_each(from, copy_one, &m);
    }
    return kind == 0 ? file_copy(from, to, tree_copied) : -1;
}

void folders_for(const char *path) {
    char part[PATH_ROOM];
    for (const char *p = path + 1; (p = strchr(p, '/')); p++) {
        snprintf(part, (size_t)(p - path) + 1 < sizeof(part) ? (size_t)(p - path) + 1 : sizeof(part), "%s", path);
        if (file_stat(part, NULL, NULL) != 1) mkdir(part);
    }
}

int tree_delete(const char *path) {
    if (file_delete(path) == 0) return 0;
    return (int)syscall(42, (i64)path, 1, 0) == 0 ? 0 : -1;
}

typedef struct {
    i64 bytes;
    int files;
} Total;

static int count_one(const char *path, int is_folder, void *arg) {
    Total *t = arg;
    i64 size = 0;
    if (is_folder) return folder_each(path, count_one, arg);
    file_info f;
    if (file_look(path, &f, 0) == 0) {
        size = f.size;
        t->bytes += size;
        t->files++;
    }
    return 0;
}

i64 tree_size(const char *path, int *files) {
    Total t = {0, 0};
    count_one(path, kind_of(path) == 1, &t);
    if (files) *files = t.files;
    return t.bytes;
}

void path_make_free(char *path) {
    if (kind_of(path) < 0) return;
    char start[PATH_ROOM], ending[64] = "";
    snprintf(start, sizeof(start), "%s", path);
    char *dot = strrchr(path_name(start), '.');
    if (dot && dot != path_name(start) && strlen(dot) < sizeof(ending)) {
        strcpy(ending, dot);
        *dot = 0;
    }
    /* (a copy of "a (2)" is "a (3)", not "a (2) (2)") */
    size_t n = strlen(start);
    int number = 2;
    if (n > 4 && start[n - 1] == ')') {
        size_t k = n - 2;
        while (k > 0 && start[k] >= '0' && start[k] <= '9') k--;
        if (k > 0 && k < n - 2 && start[k] == '(' && start[k - 1] == ' ') {
            number = atoi(start + k + 1) + 1;
            start[k - 1] = 0;
        }
    }
    for (int i = 0; i < 10000; i++) {
        snprintf(path, PATH_ROOM, "%s (%d)%s", start, number + i, ending);
        if (kind_of(path) < 0) return;
    }
}

/* ---- the Trash ---- */

/* The notes are lines of "name<tab>where it was". Take out the line for
   `name` (its origin goes to `origin`), and add one if `add` is given. */
static void change_notes(const char *name, char *origin, const char *add) {
    size_t len = 0, out = 0, n = strlen(name);
    char *old = read_all(TRASH_NOTES, &len);
    char *text = malloc(len + 2 * PATH_ROOM + 4);
    if (origin) origin[0] = 0;
    if (!text) {
        free(old);
        return;
    }
    for (char *line = old; line && *line;) {
        char *end = strchr(line, '\n');
        size_t size = end ? (size_t)(end - line) : strlen(line);
        if (size > n && !strncmp(line, name, n) && line[n] == '\t') {
            size_t k = size - n - 1;
            if (origin && k < PATH_ROOM) {
                memcpy(origin, line + n + 1, k);
                origin[k] = 0;
            }
        } else {
            memcpy(text + out, line, size);
            out += size;
            text[out++] = '\n';
        }
        line = end ? end + 1 : line + size;
    }
    if (add) out += (size_t)snprintf(text + out, 2 * PATH_ROOM, "%s\t%s\n", name, add);
    file_write(TRASH_NOTES, text, out);
    free(old);
    free(text);
}

int trash_put(const char *path, char *where) {
    char to[PATH_ROOM];
    mkdir(TRASH);
    snprintf(to, sizeof(to), "%s/%s", TRASH, path_name(path));
    path_make_free(to);
    if (file_rename(path, to) != 0) return -1;
    change_notes(path_name(to), NULL, path);
    if (where) strcpy(where, to);
    return 0;
}

int trash_restore(const char *path, char *where) {
    char origin[PATH_ROOM], folder[PATH_ROOM], name[PATH_ROOM];
    strcpy(name, path_name(path));
    change_notes(name, origin, NULL);
    if (!origin[0]) snprintf(origin, sizeof(origin), "/%s", name);
    strcpy(folder, origin);
    char *slash = strrchr(folder, '/');
    if (slash && slash != folder) { /* (its folder may be gone too) */
        *slash = 0;
        mkdir(folder);
    }
    char was[PATH_ROOM];
    strcpy(was, origin);
    path_make_free(origin);
    if (file_rename(path, origin) != 0) {
        change_notes(name, NULL, was);
        return -1;
    }
    if (where) strcpy(where, origin);
    return 0;
}

void trash_empty(void) {
    tree_delete(TRASH);
    mkdir(TRASH);
}

int file_put(const char *path, const void *data, size_t len) {
    char part[PATH_ROOM + 2];
    file_info old;
    int there = file_look(path, &old, 0) == 0;
    /* A link stays one, and what may not be written or is somebody else's stays as it is. */
    if (there && (old.kind != KIND_FILE || !(old.mode & 0200) || (int)old.owner != user_id())) return file_write(path, data, len) < 0 ? -1 : 0;
    snprintf(part, sizeof(part), "%s~", path);
    if (strlen(path) + 2 > sizeof(part) || file_stat(part, NULL, NULL) >= 0) return file_write(path, data, len) < 0 ? -1 : 0; /* (that name is somebody's) */
    if (file_write(part, data, len) < 0) { file_delete(part); return -1; }
    if (there) file_set_mode(part, (int)old.mode);
    if (file_replace(part, path) == 0) return 0;
    file_delete(part);
    return -1;
}
