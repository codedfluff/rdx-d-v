/* tools.c - what several of the command-line tools need. */
#include "tools.h"

void *must(void *pointer) {
    if (!pointer) {
        eprintf("%s: out of memory\n", program_name());
        exit(2);
    }
    return pointer;
}

int lines_open(line_reader *r, const char *name) {
    memset(r, 0, sizeof(*r));
    if (name && strcmp(name, "-")) {
        r->fd = open(name, OPEN_READ);
        if (r->fd < 0) return -1;
    }
    return 0;
}

int lines_next(line_reader *r, char **line, size_t *len) {
    size_t looked = r->at;
    for (;;) {
        char *end = r->have > looked ? memchr(r->data + looked, '\n', r->have - looked) : NULL;
        if (end || r->ended) {
            if (!end && r->at == r->have) return 0;
            *line = r->data + r->at;
            *len = end ? (size_t)(end - *line) : r->have - r->at;
            (*line)[*len] = 0;
            r->at += *len + (end != NULL);
            return end ? 1 : 2;
        }
        looked = r->have;
        if (r->at) { /* make room by moving what is left to the front */
            memmove(r->data, r->data + r->at, r->have - r->at);
            r->have -= r->at;
            looked -= r->at;
            r->at = 0;
        }
        if (r->room < r->have + 4097) r->data = must(realloc(r->data, r->room = 2 * r->room + 65536));
        i64 n = read(r->fd, r->data + r->have, r->room - r->have - 1);
        if (n <= 0) r->ended = 1;
        else r->have += (size_t)n;
    }
}

void lines_close(line_reader *r) {
    if (r->fd > 0) close(r->fd);
    free(r->data);
    r->data = NULL;
}

static int compare_names(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
void qsort(void *data, size_t count, size_t size, int (*compare)(const void *, const void *));

char **folder_names(const char *path, int *count) {
    char here[512], name[300];
    *count = 0;
    if (getcwd(here, sizeof(here)) != 0 || chdir(path) != 0) return NULL;
    char **names = NULL;
    int room = 0;
    i64 size;
    for (int i = 0; (size = file_list(i, name, sizeof(name) - 2)) != -1; i++) {
        if (*count + 1 >= room) names = must(realloc(names, (size_t)(room = 2 * room + 64) * sizeof(char *)));
        if (size == -2) strcat(name, "/");
        names[*count] = must(malloc(strlen(name) + 1));
        strcpy(names[(*count)++], name);
    }
    chdir(here);
    if (!names) names = must(malloc(sizeof(char *)));
    qsort(names, (size_t)*count, sizeof(char *), compare_names);
    return names;
}

char *path_join(const char *folder, const char *name) {
    size_t n = strlen(folder);
    char *all = must(malloc(n + strlen(name) + 2));
    strcpy(all, folder);
    if (n && all[n - 1] != '/') strcat(all, "/");
    return strcat(all, name);
}

void make_folders_for(const char *path) {
    char *part = must(malloc(strlen(path) + 1));
    strcpy(part, path);
    for (char *p = part + (*part == '/'); *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        if (file_stat(part, NULL, NULL) < 0) mkdir(part);
        *p = '/';
    }
    free(part);
}

unsigned crc32_of(unsigned crc, const void *data, size_t len) {
    static unsigned table[256];
    if (!table[1]) {
        for (unsigned i = 0; i < 256; i++) {
            unsigned c = i;
            for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0);
            table[i] = c;
        }
    }
    crc = ~crc;
    for (const unsigned char *p = data; len--; p++) crc = crc >> 8 ^ table[(crc ^ *p) & 255];
    return ~crc;
}
