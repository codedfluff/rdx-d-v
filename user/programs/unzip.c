/* unzip - take a zip archive apart: unzip all.zip
   Usage: unzip [-l] [-t] [-p] [-o] [-q] ARCHIVE [names] [-d FOLDER]
     -l list    -t test    -p to standard output    -o over files that are there    -q say little */
#include "inflate.h"
#include "tools.h"

static unsigned at2(const unsigned char *p) { return p[0] | (unsigned)p[1] << 8; }
static unsigned at4(const unsigned char *p) { return at2(p) | at2(p + 2) << 16; }

int main(int argc, char **argv) {
    char what = 'x', *archive = NULL, *folder = NULL;
    int over = 0, quiet = 0, count = 0, status = 0;
    char **names = must(calloc((size_t)argc + 1, sizeof(char *)));
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-d") && i + 1 < argc) folder = argv[++i];
        else if (argv[i][0] == '-' && argv[i][1]) {
            for (const char *f = argv[i] + 1; *f; f++) {
                if (strchr("ltp", *f)) what = *f;
                else if (*f == 'o') over = 1;
                else if (*f == 'q') quiet = 1;
            }
        } else if (!archive) archive = argv[i];
        else names[count++] = argv[i];
    }
    if (!archive) {
        eprintf("usage: unzip [-l] [-t] [-p] [-o] [-q] ARCHIVE [names] [-d FOLDER]\n");
        return 2;
    }
    size_t len;
    unsigned char *d = (unsigned char *)read_all(archive, &len);
    if (!d) {
        eprintf("unzip: %s: no such file\n", archive);
        return 9;
    }
    /* The list of what is in it stands at the end. */
    size_t end = len >= 22 ? len - 22 : 0;
    while (end && len - end < 65557 && memcmp(d + end, "PK\5\6", 4)) end--;
    if (len < 22 || memcmp(d + end, "PK\5\6", 4)) {
        eprintf("unzip: %s: this is no zip archive, or it is not complete\n", archive);
        return 9;
    }
    if (folder) {
        char *inside = path_join(folder, "x");
        make_folders_for(inside);
        free(inside);
        if (chdir(folder) != 0) {
            eprintf("unzip: %s: %s\n", folder, last_error());
            return 1;
        }
    }
    int entries = (int)at2(d + end + 10), files = 0, bad = 0;
    u64 total = 0;
    size_t at = at4(d + end + 16);
    if (what == 'l') printf("      Size  Changed           Name\n");
    for (int i = 0; i < entries; i++) {
        if (at + 46 > len || memcmp(d + at, "PK\1\2", 4)) {
            eprintf("unzip: %s: the list in the archive is damaged\n", archive);
            return 3;
        }
        const unsigned char *h = d + at;
        unsigned flags = at2(h + 8), method = at2(h + 10), when = at2(h + 12), date = at2(h + 14), crc = at4(h + 16), packed = at4(h + 20), size = at4(h + 24);
        unsigned name_len = at2(h + 28);
        size_t from = at4(h + 42);
        at += 46u + name_len + at2(h + 30) + at2(h + 32);
        if (at > len) at = len;
        char *name = must(calloc(1, name_len + 1u));
        if (h + 46 + name_len <= d + len) memcpy(name, h + 46, name_len);
        for (char *p = name; *p; p++)
            if (*p == '\\') *p = '/';
        int ask = !count;
        for (int k = 0; k < count; k++) ask |= !strcmp(names[k], name) || (!strncmp(names[k], name, strlen(names[k])) && name[strlen(names[k])] == '/');
        if (!ask) continue;
        files++;
        total += size;
        size_t n = strlen(name);
        int is_folder = n && name[n - 1] == '/';
        if (what == 'l') {
            printf("%10u  %04u-%02u-%02u %02u:%02u  %s\n", size, 1980 + (date >> 9), date >> 5 & 15, date & 31, when >> 11, when >> 5 & 63, name);
            continue;
        }
        /* Never out of this folder: no /x and no ../x. */
        char *safe = name;
        while (*safe == '/') safe++;
        int leaves = !strcmp(safe, "..") || !strncmp(safe, "../", 3) || strstr(safe, "/../") || (n > 3 && !strcmp(name + n - 3, "/.."));
        if (leaves || strchr(safe, ':')) {
            eprintf("unzip: %s: left out, it would leave this folder\n", name);
            status = 1;
            continue;
        }
        if (is_folder) {
            if (what == 'x') make_folders_for(safe);
            continue;
        }
        unsigned char *data = NULL;
        size_t data_len = 0;
        const char *why = NULL;
        if (flags & 1) why = "it is encrypted, which unzip does not know";
        else if (from + 30 > len || memcmp(d + from, "PK\3\4", 4) || from + 30 + at2(d + from + 26) + at2(d + from + 28) + (u64)packed > len) why = "damaged";
        else {
            const unsigned char *in = d + from + 30 + at2(d + from + 26) + at2(d + from + 28);
            if (method == 0) {
                data = must(malloc((size_t)packed + 1));
                memcpy(data, in, packed);
                data_len = packed;
            } else if (method != 8) why = "packed in a way unzip does not know";
            else if (inflate_raw(in, packed, &data, &data_len, (size_t)size + 1) != 0) why = "damaged", data = NULL;
            if (!why && (data_len != size || crc32_of(0, data, data_len) != crc)) why = "damaged (the checksum is wrong)";
        }
        if (why) {
            eprintf("unzip: %s: %s\n", name, why);
            status = 2;
            bad++;
        } else if (what == 't') {
            if (!quiet) printf("  %s: OK\n", name);
        } else if (what == 'p') {
            flush();
            fd_write(1, data, data_len);
        } else if (!over && file_stat(safe, NULL, NULL) >= 0) {
            eprintf("unzip: %s is there already (-o replaces it)\n", safe);
            status = 1;
        } else {
            make_folders_for(safe);
            if (file_write(safe, data, data_len) != 0) {
                eprintf("unzip: %s: %s\n", safe, last_error());
                status = 2;
            } else if (!quiet) printf("  %s\n", safe);
        }
        free(data);
        free(name);
    }
    if (what == 'l') printf("%10llu  %d file(s)\n", total, files);
    if (what == 't') printf("%s: %d file(s), %d damaged\n", archive, files, bad);
    if (count && !files) {
        eprintf("unzip: nothing of that name is in it\n");
        return 11;
    }
    return status;
}
