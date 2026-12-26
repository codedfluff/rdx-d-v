/* poke - look into a running program's memory, and change it.
   Usage: poke PROGRAM                     what memory it has, and for what
          poke PROGRAM find VALUE          where that number (or "text") is
          poke PROGRAM still VALUE         which of those places have it now
          poke PROGRAM read ADDRESS [LENGTH]
          poke PROGRAM set ADDRESS VALUE   put a number or "text" there
   PROGRAM is its number in ps, or its name. Numbers are 4 bytes; with b, w,
   q, f or d behind (5b, 5w, 5q, 1.5f, 1.5d) they are 1, 2, 8 bytes or real
   numbers. To find a score in a game: find it, play on until it changes,
   "still" with the new one until one place is left, then set it.
   Changing the wrong thing makes the program crash; its report in /crashes
   says that this one had changed it. */
#include "rdx.h"

#define PLACES home_path(".poke-places")
#define MOST 100000
#define PIECE 65536

static int find_program(const char *name) {
    int number = 1;
    for (const char *p = name; *p; p++)
        if (*p < '0' || *p > '9') number = 0;
    if (number) return atoi(name);
    proc_info t;
    int found = -1;
    for (int i = 0; proc_list(i, &t) == 0; i++) {
        size_t n = strlen(name);
        if (t.user && (int)t.pid != getpid() && !strncmp(t.name, name, n) && (!t.name[n] || !strcmp(t.name + n, ".exe"))) found = (int)t.pid;
    }
    return found;
}

static int hex_digit(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }

static u64 hex(const char *text) {
    u64 v = 0;
    if (text[0] == '0' && (text[1] | 32) == 'x') text += 2;
    for (; hex_digit(*text) >= 0; text++) v = v * 16 + (u64)hex_digit(*text);
    return v;
}

/* What was typed as bytes; how many, or 0. */
static size_t value_of(const char *text, unsigned char *out, size_t max) {
    size_t n = strlen(text);
    const char *p = text;
    int minus = *p == '-', digits = 0, point = 0;
    i64 whole = 0;
    double real = 0, unit = 1;
    if (minus) p++;
    if (p[0] == '0' && p[1] == 'x') {
        whole = (i64)hex(p);
        for (p += 2; hex_digit(*p) >= 0; p++) digits++;
    } else {
        for (; (*p >= '0' && *p <= '9') || (*p == '.' && !point); p++) {
            if (*p == '.') {
                point = 1;
                continue;
            }
            digits++;
            if (point) unit /= 10;
            else whole = whole * 10 + (*p - '0');
            real = point ? real + (*p - '0') * unit : real * 10 + (*p - '0');
        }
    }
    if (minus) whole = -whole, real = -real;
    if (digits && !point && (!*p || (!p[1] && strchr("bwq", *p)))) {
        size_t size = *p == 'b' ? 1 : *p == 'w' ? 2 : *p == 'q' ? 8 : 4;
        memcpy(out, &whole, size);
        return size;
    }
    if (digits && (!strcmp(p, "f") || !strcmp(p, "d"))) {
        float small = (float)real;
        if (*p == 'f') memcpy(out, &small, 4);
        else memcpy(out, &real, 8);
        return *p == 'f' ? 4 : 8;
    }
    if (n > max) n = max;
    memcpy(out, text, n);
    return n;
}

static int say_places(const u64 *places, int count) {
    for (int i = 0; i < count && i < 20; i++) printf("  %llx\n", places[i]);
    if (count > 20) printf("  and %d more\n", count - 20);
    printf("%d place%s%s\n", count, count == 1 ? "" : "s", count == MOST ? " (and maybe more)" : "");
    if (file_write(PLACES, places, (size_t)count * 8) < 0) eprintf("poke: cannot keep the list for \"still\"\n");
    return count ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        eprintf("usage: poke PROGRAM [find VALUE | still VALUE | read ADDRESS [LENGTH] | set ADDRESS VALUE]\n");
        return 2;
    }
    int pid = find_program(argv[1]);
    mem_region r;
    if (pid < 0 || proc_region(pid, 0, &r) < 0) {
        eprintf("poke: no program \"%s\" is running\n", argv[1]);
        return 1;
    }
    const char *what = argc > 2 ? argv[2] : "list";
    unsigned char value[256];
    if (!strcmp(what, "list")) {
        u64 total = 0;
        for (u64 at = 0; proc_region(pid, at, &r) == 0; at = r.start + r.len) {
            printf("%llx  %8llu KB  %s\n", r.start, r.len / 1024, r.rights & MEM_RUN ? (r.rights & MEM_WRITE ? "code, can be changed" : "code") : r.rights & MEM_WRITE ? "data" : "data, read only");
            total += r.len;
        }
        printf("%llu KB in all\n", total / 1024);
        return 0;
    }
    if (!strcmp(what, "find") && argc > 3) {
        size_t size = value_of(argv[3], value, sizeof(value));
        u64 *places = malloc(MOST * 8);
        unsigned char *piece = malloc(PIECE + sizeof(value));
        int count = 0;
        if (!places || !piece || !size) return 1;
        for (u64 at = 0; proc_region(pid, at, &r) == 0 && count < MOST; at = r.start + r.len) {
            if (!(r.rights & MEM_WRITE)) continue;
            for (u64 off = 0; off < r.len && count < MOST; off += PIECE) {
                /* (a little of the next piece too, for what lies across) */
                size_t n = r.len - off < PIECE + size - 1 ? (size_t)(r.len - off) : PIECE + size - 1;
                if (proc_read(pid, r.start + off, piece, n) < 0) break;
                for (size_t i = 0; i + size <= n && count < MOST; i++)
                    if (piece[i] == value[0] && !memcmp(piece + i, value, size)) places[count++] = r.start + off + i;
            }
        }
        return say_places(places, count);
    }
    if (!strcmp(what, "still") && argc > 3) {
        size_t size = value_of(argv[3], value, sizeof(value)), bytes = 0;
        u64 *places = (u64 *)read_all(PLACES, &bytes);
        unsigned char now[256];
        int count = 0;
        if (!places) {
            eprintf("poke: use find first\n");
            return 1;
        }
        for (size_t i = 0; i < bytes / 8; i++)
            if (proc_read(pid, places[i], now, size) == (i64)size && !memcmp(now, value, size)) places[count++] = places[i];
        return say_places(places, count);
    }
    if (!strcmp(what, "read") && argc > 3) {
        u64 at = hex(argv[3]);
        int len = argc > 4 ? atoi(argv[4]) : 64;
        for (int i = 0; i < len; i += 16) {
            unsigned char line[16];
            int n = len - i < 16 ? len - i : 16;
            if (proc_read(pid, at + (u64)i, line, (size_t)n) < 0) {
                eprintf("poke: %s\n", last_error());
                return 1;
            }
            printf("%llx ", at + (u64)i);
            for (int k = 0; k < 16; k++) k < n ? printf(" %02x", line[k]) : printf("   ");
            printf("  ");
            for (int k = 0; k < n; k++) printf("%c", line[k] >= 32 && line[k] < 127 ? line[k] : '.');
            printf("\n");
        }
        return 0;
    }
    if (!strcmp(what, "set") && argc > 4) {
        size_t size = value_of(argv[4], value, sizeof(value));
        if (proc_write(pid, hex(argv[3]), value, size) < 0) {
            eprintf("poke: %s\n", last_error());
            return 1;
        }
        printf("%llu byte%s changed\n", (u64)size, size == 1 ? "" : "s");
        return 0;
    }
    eprintf("poke: do what? (find, still, read, set)\n");
    return 2;
}
