/* man - what a program does and which options it has: man ls
   Usage: man NAME...    its page
          man WORD       (no such name) the pages that have it in them
          man -k WORD    those with it in their first line
          man            all there are
   The pages are the comments at the top of the programs' sources (/manual.txt). */
#include "tools.h"

#define BLUE 0x57C7FF
#define YELLOW 0xF3F99D
#define DIM 0x6C7380

static char *all;
static struct { const char *name, *text; } page[600];
static int count;
static char *out;
static size_t used, room;
static int colors;

static void add(const char *s, size_t n) {
    if (used + n + 1 > room) out = must(realloc(out, room = (used + n + 1) * 2));
    memcpy(out + used, s, n);
    used += n;
}

static void color(unsigned rgb) {
    char s[40];
    if (!colors) return;
    snprintf(s, sizeof(s), rgb ? "\x1b[38;2;%d;%d;%dm" : "\x1b[0m", rgb >> 16 & 255, rgb >> 8 & 255, rgb & 255);
    add(s, strlen(s));
}

static void colored(unsigned rgb, const char *s, size_t n) {
    color(rgb);
    add(s, n);
    color(0);
}

static int is_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

static void show(int k) {
    colored(YELLOW, page[k].name, strlen(page[k].name));
    add(" - ", 3);
    for (const char *s = page[k].text; *s;) {
        if ((s == page[k].text || s[-1] == '\n') && !strncmp(s, "Usage:", 6)) {
            colored(BLUE, s, 6);
            s += 6;
        } else if (*s == '-' && strchr(" [|(\n", s == page[k].text ? ' ' : s[-1]) && (is_letter(s[1]) || (s[1] == '-' && is_letter(s[2])))) {
            size_t n = 1;
            while (is_letter(s[n]) || s[n] == '-') n++;
            colored(BLUE, s, n);
            s += n;
        } else add(s++, 1);
    }
    add("\n", 1);
}

static void show_brief(int k) {
    char name[40];
    const char *text = page[k].text;
    size_t n = strcspn(text, "\n");
    snprintf(name, sizeof(name), "%-12s ", page[k].name);
    colored(YELLOW, name, strlen(name));
    add(text, n);
    add("\n", 1);
}

static void load(void) {
    all = read_all("/manual.txt", NULL);
    for (char *s = all; s && !strncmp(s, "#### ", 5) && count < 600; count++) {
        page[count].name = s + 5;
        char *end = strchr(s, '\n');
        *end = 0;
        page[count].text = end + 1;
        char *next = strstr(end + 1, "\n#### ");
        char *last = next ? next : end + 1 + strlen(end + 1);
        while (last > end + 1 && (last[-1] == '\n' || last[-1] == ' ')) last--;
        s = next ? next + 1 : NULL;
        *last = 0;
        if (last + 1 < (next ? next + 1 : last)) last[1] = 0;
    }
}

int main(int argc, char **argv) {
    int brief = argc > 1 && !strcmp(argv[1], "-k"), found = 0, status = 0;
    colors = isatty(1);
    load();
    if (!count) {
        eprintf("man: the pages (/manual.txt) are not there\n");
        return 1;
    }
    if (argc < 2) {
        for (int k = 0; k < count; k++) show_brief(k);
    } else for (int i = 1 + brief; i < argc; i++) {
        int before = found;
        for (int k = 0; k < count && !brief; k++) {
            if (strcmp(page[k].name, argv[i])) continue;
            if (found++) add("\n", 1);
            show(k);
        }
        if (found > before) continue;
        for (int k = 0; k < count; k++) {
            char first[200];
            snprintf(first, sizeof(first), "%s %.*s", page[k].name, (int)strcspn(page[k].text, "\n"), page[k].text);
            if (text_find(brief ? first : page[k].text, argv[i]) == NULL && !text_find(page[k].name, argv[i])) continue;
            if (!found++ && !brief) {
                char line[300];
                snprintf(line, sizeof(line), "There is no page for %s, but these have it in them:\n", argv[i]);
                colored(DIM, line, strlen(line));
            }
            show_brief(k);
        }
        if (found == before) {
            eprintf("man: nothing about %s\n", argv[i]);
            status = 1;
        }
    }
    int ends[2];
    char *argv_less[] = {"less", "-F", NULL};
    if (colors && used && pipe(ends) == 0) {
        int pid = spawn_args(argv_less, ends[0], 1, 2);
        close(ends[0]);
        if (pid > 0) {
            set_foreground(&pid, 1);
            fd_write(ends[1], out, used);
            close(ends[1]);
            wait(pid);
            return status;
        }
        close(ends[1]);
    }
    fd_write(1, out ? out : "", used);
    return status;
}
