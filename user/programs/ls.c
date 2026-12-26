/* ls - what is in a folder: ls, ls Documents, ls *.txt
   Usage: ls [-l] [-a] [-1] [-R] [-t] [-S] [-r] [-d] [files and folders]
     -l  who may do what (owner, group, others: read, write, run), whose each is,
         sizes and when each was last changed   -h  sizes as 1.5M
     -a  hidden ones too (.names)   -R  what is in the folders too
     -t  the newest first   -S  the largest first   -r  the other way round
     -1  one on each line   -d  folders themselves, not what is in them
     -F  a / behind folders in a pipeline too
   A word that is no file here shows what has it in its name: ls doc */
#include "tools.h"
#include "accounts.h"

#define FOLDER 0x57C7FF
#define PROGRAM 0x5AF78E
#define LINK 0x4FD6BE
#define DIM 0x6C7380

typedef struct {
    char *name;
    i64 size;                 /* -2: a folder */
    u64 changed;
    file_info info;           /* (-l) */
    char *leads;              /* a link: where to */
} Entry;

static int details, hidden, single, deep, by_time, by_size, backwards, themselves, human, marks, on_screen, columns = 80, status, shown_any;

void qsort(void *data, size_t count, size_t size, int (*compare)(const void *, const void *));

static int compare(const void *x, const void *y) {
    const Entry *a = x, *b = y;
    int c = 0;
    if (by_time) c = (a->changed < b->changed) - (a->changed > b->changed);
    else if (by_size) c = (a->size < b->size) - (a->size > b->size);
    if (!c) c = strcmp(a->name, b->name);
    return backwards ? -c : c;
}

static size_t cells(const char *s) {
    size_t n = 0;
    for (; *s; s++) n += (*s & 0xC0) != 0x80;
    return n;
}

static void name(const Entry *e, size_t width) {
    size_t n = strlen(e->name);
    int program = n > 4 && !strcmp(e->name + n - 4, ".exe");
    if (on_screen && (e->size == -2 || program || e->leads)) screen_color(e->leads ? LINK : e->size == -2 ? FOLDER : PROGRAM);
    printf("%s%s", e->name, e->size == -2 && marks ? "/" : "");
    if (on_screen) screen_color(COLOR_DEFAULT);
    if (e->leads) printf(" -> %s", e->leads);
    for (size_t k = cells(e->name) + (e->size == -2); k < width; k++) putchar(' ');
}

static void show(Entry *all, int count) {
    qsort(all, (size_t)count, sizeof(Entry), compare);
    if (details) {
        i64 total = 0;
        int folders = 0;
        for (int i = 0; i < count; i++) {
            char when[20] = "-", size[32] = "<dir>";
            if (all[i].changed) format_time((u64)((i64)all[i].changed + 60 * time_zone_minutes()), when);
            if (all[i].size >= 0) {
                i64 s = all[i].size;
                if (!human || s < 1024) snprintf(size, sizeof(size), "%lld", s);
                else {
                    int unit = 0;
                    i64 tenths = s * 10;
                    while (tenths >= 10240) tenths /= 1024, unit++;
                    snprintf(size, sizeof(size), "%lld.%lld%c", tenths / 10, tenths % 10, " KMGT"[unit]);
                }
                total += s;
            } else folders++;
            char rights[11] = "?rwxrwxrwx", room[32];
            const file_info *f = &all[i].info;
            rights[0] = "?-dl"[f->kind & 3];
            for (int k = 0; k < 9; k++)
                if (!(f->mode >> (8 - k) & 1)) rights[1 + k] = '-';
            printf("%s %-8s %10s  %19s  ", rights, account_name((int)f->owner, room), size, when);
            name(&all[i], 0);
            putchar('\n');
        }
        if (on_screen) screen_color(DIM);
        if (on_screen) printf("%d file(s), %d dir(s), %lld bytes\n", count - folders, folders, total);
        if (on_screen) screen_color(COLOR_DEFAULT);
        return;
    }
    /* Side by side, as many as fit, read downwards. */
    size_t width = 0;
    for (int i = 0; i < count; i++) {
        size_t n = cells(all[i].name) + (all[i].size == -2) + 2;
        if (n > width) width = n;
    }
    int across = single || !on_screen || !width ? 1 : columns / (int)width;
    if (across < 1) across = 1;
    int down = (count + across - 1) / across;
    for (int y = 0; y < down; y++) {
        for (int i = y; i < count; i += down) name(&all[i], i + down < count ? width : 0);
        putchar('\n');
    }
}

static int know(const char *path, Entry *e) {
    file_info *f = &e->info;
    e->leads = NULL;
    if (file_look(path, f, 0) != 0) return -1;
    e->size = f->kind == KIND_FOLDER ? -2 : f->size;
    e->changed = f->changed;
    if (f->kind == KIND_LINK && details) {
        e->leads = must(malloc(LINK_ROOM));
        if (file_link_target(path, e->leads, LINK_ROOM) < 0) strcpy(e->leads, "?");
    }
    return 0;
}

static int look_at(const char *path, const char *shown, Entry *e) {
    if (know(path, e) != 0) return -1;
    e->name = must(malloc(strlen(shown) + 1));
    strcpy(e->name, shown);
    return 0;
}

static void folder(const char *path, const char *part, int with_title) {
    int count, n = 0;
    char **names = folder_names(path, &count);
    if (!names) {
        eprintf("ls: %s: %s\n", path, last_error());
        status = 1;
        return;
    }
    if (with_title) printf("%s%s:\n", shown_any ? "\n" : "", path);
    shown_any = 1;
    Entry *all = must(calloc((size_t)count + 1, sizeof(Entry)));
    for (int i = 0; i < count; i++) {
        size_t len = strlen(names[i]);
        int is_folder = len && names[i][len - 1] == '/';
        if (is_folder) names[i][len - 1] = 0;
        if ((!hidden && names[i][0] == '.') || (part && !strstr(names[i], part))) continue;
        all[n].name = names[i];
        all[n].size = is_folder ? -2 : 0;
        if (details || by_time || by_size) {
            char *full = path_join(path, names[i]);
            know(full, &all[n]);
            free(full);
        }
        n++;
    }
    show(all, n);
    for (int i = 0; deep && i < n; i++) {
        if (all[i].size != -2) continue;
        char *more = path_join(path, all[i].name);
        folder(more, NULL, 1);
        free(more);
    }
    for (int i = 0; i < count; i++) free(names[i]);
    free(names);
    free(all);
}

int main(int argc, char **argv) {
    int i = 1, rows, no_more = 0, count = 0;
    char **given = must(calloc((size_t)argc + 1, sizeof(char *)));
    for (; i < argc; i++) {
        if (argv[i][0] != '-' || !argv[i][1] || no_more) {
            given[count++] = argv[i];
            continue;
        }
        if (!strcmp(argv[i], "--")) {
            no_more = 1;
            continue;
        }
        for (const char *f = argv[i] + 1; *f; f++) {
            if (*f == 'l') details = 1;
            else if (*f == 'a' || *f == 'A') hidden = 1;
            else if (*f == '1') single = 1;
            else if (*f == 'R') deep = 1;
            else if (*f == 't') by_time = 1;
            else if (*f == 'S') by_size = 1;
            else if (*f == 'r') backwards = 1;
            else if (*f == 'd') themselves = 1;
            else if (*f == 'h') human = 1;
            else if (*f == 'F' || *f == 'p') marks = 1;
            else {
                eprintf("ls: there is no option -%c\n", *f);
                return 2;
            }
        }
    }
    on_screen = isatty(1);
    if (on_screen) marks = 1;
    if (on_screen) screen_size(&columns, &rows);
    if (columns < 20) columns = 80;
    if (!count) {
        folder(".", NULL, deep);
        return status;
    }
    Entry *files = must(calloc((size_t)count, sizeof(Entry)));
    int file_count = 0;
    for (i = 0; i < count; i++) {
        file_info f;
        int kind = file_stat(given[i], NULL, NULL);
        if (kind == 1 && !themselves) continue;
        if (kind < 0 && file_look(given[i], &f, 0) == 0) kind = 0; /* (a link that leads nowhere) */
        if (kind >= 0) look_at(given[i], given[i], &files[file_count++]);
        else if (count == 1 && !strchr(given[i], '/') && !strchr(given[i], '*')) {
            folder(".", given[i], 0); /* a part of names */
            return status;
        } else {
            eprintf("ls: %s: no such file\n", given[i]);
            status = 1;
        }
    }
    if (file_count) show(files, file_count), shown_any = 1;
    for (i = 0; i < count; i++)
        if (!themselves && file_stat(given[i], NULL, NULL) == 1) folder(given[i], NULL, count > 1 || deep);
    return status;
}
