/* filetest - tries reading and writing files in pieces.
     filetest                 the calls: seek, append, truncate, change, abandon
     filetest make NAME MB    write a file of that size
     filetest check NAME MB   see whether it (or a copy) has the right contents
     filetest churn           change files for ever (for the power-cut test)
     filetest slow NAME       write a line every tenth of a second, for ever */
#include "rdx.h"

static u64 piece[8192]; /* 64 KiB */

static void fill(u64 at) {
    for (int i = 0; i < 8192; i++) {
        u64 x = (at + (u64)i * 8) * 0x9E3779B97F4A7C15ull;
        piece[i] = x ^ (x >> 29);
    }
}

static int make(const char *name, i64 mb) {
    int fd = open(name, OPEN_WRITE);
    if (fd < 0) return printf("filetest: %s\n", last_error()), 1;
    u64 start = uptime_ms();
    for (i64 at = 0; at < mb << 20; at += (i64)sizeof(piece)) {
        fill((u64)at);
        if (fd_write(fd, piece, sizeof(piece)) < 0) {
            printf("filetest: at %lld MB: %s\n", at >> 20, last_error());
            file_abandon(fd);
            return 1;
        }
    }
    close(fd);
    if (sync() != 0) return printf("filetest: %s\n", last_error()), 1;
    u64 ms = uptime_ms() - start;
    printf("made %lld MB, %lld MB a second\n", mb, mb * 1000 / (i64)(ms ? ms : 1));
    return 0;
}

static int check(const char *name, i64 mb) {
    static u64 got[8192];
    int fd = open(name, OPEN_READ);
    if (fd < 0) return printf("filetest: %s\n", last_error()), 1;
    if (file_seek(fd, 0, SEEK_END) != mb << 20) return printf("filetest: wrong size\n"), 1;
    file_seek(fd, 0, SEEK_SET);
    u64 start = uptime_ms();
    for (i64 at = 0; at < mb << 20; at += (i64)sizeof(piece)) {
        fill((u64)at);
        i64 n = read(fd, got, sizeof(got));
        if (n != (i64)sizeof(got) || memcmp(got, piece, sizeof(got))) {
            printf("filetest: wrong at %lld MB (%lld bytes read)\n", at >> 20, n);
            return 1;
        }
    }
    u64 ms = uptime_ms() - start;
    printf("%lld MB are right, %lld MB a second\n", mb, mb * 1000 / (i64)(ms ? ms : 1));
    return 0;
}

static int bad(const char *what) {
    printf("filetest: %s went wrong (%s)\n", what, last_error());
    return 1;
}

static int is(const char *name, const char *want) {
    size_t len;
    char *text = read_all(name, &len);
    int same = text && len == strlen(want) && !memcmp(text, want, len);
    free(text);
    return same;
}

static int calls(void) {
    char buf[32];
    int fd = open("ft.txt", OPEN_WRITE);
    if (fd < 0 || fd_write(fd, "0123456789", 10) != 10 || file_stat("ft.txt", NULL, NULL) != -1) return bad("writing");
    close(fd);
    if (!is("ft.txt", "0123456789")) return bad("writing from scratch");
    fd = open("ft.txt", OPEN_APPEND);
    fd_write(fd, "abc", 3);
    close(fd);
    if (!is("ft.txt", "0123456789abc")) return bad("adding");
    fd = open("ft.txt", OPEN_CHANGE);
    if (file_seek(fd, 4, SEEK_SET) != 4 || fd_write(fd, "XY", 2) != 2 || file_seek(fd, 0, SEEK_CUR) != 6) return bad("changing");
    if (read(fd, buf, 4) != 4 || memcmp(buf, "6789", 4)) return bad("reading on");
    if (file_seek(fd, -3, SEEK_END) != 10 || read(fd, buf, 9) != 3 || memcmp(buf, "abc", 3)) return bad("reading the end");
    if (file_seek(fd, -30, SEEK_END) != -1) return bad("seeking before the start");
    if (file_truncate(fd, 5) != 0 || !is("ft.txt", "0123X")) return bad("shortening");
    if (file_truncate(fd, 9000) != 0 || file_seek(fd, 8998, SEEK_SET) != 8998 || read(fd, buf, 9) != 2 || buf[0] || buf[1]) return bad("lengthening");
    if (file_seek(fd, 100000, SEEK_SET) != 100000 || fd_write(fd, "end", 3) != 3) return bad("writing past the end");
    close(fd);
    i64 size;
    if (file_stat("ft.txt", &size, NULL) != 0 || size != 100003) return bad("the size");
    fd = open("ft.txt", OPEN_WRITE);
    fd_write(fd, "never mind", 10);
    file_abandon(fd);
    close(fd);
    if (file_stat("ft.txt", &size, NULL) != 0 || size != 100003) return bad("giving up");
    /* A file that is open stays readable when it is deleted. */
    fd = open("ft.txt", OPEN_READ);
    file_delete("ft.txt");
    if (file_stat("ft.txt", NULL, NULL) != -1 || file_seek(fd, 100000, SEEK_SET) != 100000 || read(fd, buf, 9) != 3 || memcmp(buf, "end", 3)) return bad("reading a deleted file");
    close(fd);
    if (sync() != 0) return bad("sync");
    printf("files in pieces: all well\n");
    return 0;
}

/* Every file always has the same number on each of its lines, and its last
   line is "end": a mixture of two saves would show. */
static int churn(void) {
    mkdir("churn");
    static char text[200000];
    for (int round = 1;; round++) {
        char name[32];
        int len = 0, lines = 1 + (round * 7919) % 8000;
        for (int i = 0; i < lines && len < 199000; i++) len += snprintf(text + len, 100, "round %d\n", round);
        len += snprintf(text + len, 100, "end\n");
        snprintf(name, sizeof(name), "churn/%d", round % 13);
        if (file_write(name, text, (size_t)len) != 0) return bad("churn");
        if (round % 5 == 0) {
            snprintf(name, sizeof(name), "churn/%d", (round * 5) % 13);
            file_delete(name);
        }
        if (round % 20 == 0) {
            sync();
            printf("round %d\n", round);
        }
    }
}

static int slow(const char *name) {
    int fd = open(name, OPEN_WRITE);
    if (fd < 0) return bad("opening");
    while (fd_write(fd, "until the end\n", 14) == 14) sleep_ms(100);
    return bad("writing");
}

/* After the power cut: is each file of churn whole? */
static int whole(void) {
    int good = 0;
    for (int i = 0; i < 13; i++) {
        char name[32], first[32];
        size_t len;
        snprintf(name, sizeof(name), "churn/%d", i);
        char *text = read_all(name, &len);
        if (!text) continue;
        size_t n = 1, at = 0;
        while (n < len && text[n - 1] != '\n') n++;
        if (len < n + 4 || n >= sizeof(first)) return printf("filetest: %s is cut off\n", name), 1;
        while (at + n <= len - 4 && !memcmp(text + at, text, n)) at += n;
        if (at != len - 4 || memcmp(text + at, "end\n", 4)) return printf("filetest: %s is a mixture\n", name), 1;
        free(text);
        good++;
    }
    printf("%d files, all whole\n", good);
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 4 && !strcmp(argv[1], "make")) return make(argv[2], atoi(argv[3]));
    if (argc == 4 && !strcmp(argv[1], "check")) return check(argv[2], atoi(argv[3]));
    if (argc == 2 && !strcmp(argv[1], "churn")) return churn();
    if (argc == 3 && !strcmp(argv[1], "slow")) return slow(argv[2]);
    if (argc == 2 && !strcmp(argv[1], "whole")) return whole();
    return calls();
}
