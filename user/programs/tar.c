/* tar - many files in one: tar -cf all.tar folder, tar -xf all.tar, tar -tf all.tar
   Usage: tar -c|-x|-t [-z] [-v] [-f ARCHIVE] [-C FOLDER] [files]
     -c make   -x take apart   -t list   -v say each name   -z with gzip (found out by
     itself when reading; and .tar.gz and .tgz are written with it)   -O to standard output */
#include "deflate.h"
#include "inflate.h"
#include "tools.h"

static int verbose, to_output, status;
static char *all;             /* the archive that is made */
static size_t all_len, all_room;

static void put(const void *data, size_t n) {
    if (all_len + n > all_room) all = must(realloc(all, all_room = 2 * (all_len + n) + 65536));
    if (data) memcpy(all + all_len, data, n);
    else memset(all + all_len, 0, n);
    all_len += n;
}

static void octal(char *to, int digits, u64 v) {
    for (int i = digits - 1; i >= 0; i--, v >>= 3) to[i] = (char)('0' + (v & 7));
}

static void put_head(const char *name, char kind, u64 size, u64 when) {
    size_t n = strlen(name);
    char h[512] = {0};
    if (n > 100) { /* as GNU tar does it: the name as a file of its own, before */
        const char *slash = n <= 255 ? strchr(name + n - 101, '/') : NULL;
        if (slash && slash - name <= 155 && slash[1]) {
            memcpy(h + 345, name, (size_t)(slash - name));
            strncpy(h, slash + 1, 100);
        } else {
            put_head("././@LongLink", 'L', n + 1, 0);
            put(name, n + 1);
            put(NULL, (512 - (n + 1) % 512) % 512);
            memcpy(h, name, 100);
        }
    } else memcpy(h, name, n);
    octal(h + 100, 7, kind == '5' ? 0755 : 0644);
    octal(h + 108, 7, 0);
    octal(h + 116, 7, 0);
    octal(h + 124, 11, size);
    octal(h + 136, 11, when);
    memset(h + 148, ' ', 8);
    h[156] = kind;
    memcpy(h + 257, "ustar\00000", 8);
    strcpy(h + 265, "user");
    strcpy(h + 297, "user");
    unsigned sum = 0;
    for (int i = 0; i < 512; i++) sum += (unsigned char)h[i];
    octal(h + 148, 6, sum);
    h[154] = 0;
    put(h, 512);
}

static void add(const char *path) {
    i64 size;
    u64 when = 0;
    int kind = file_stat(path, &size, &when);
    if (kind < 0) {
        eprintf("tar: %s: no such file\n", path);
        status = 2;
        return;
    }
    const char *name = path;
    while (*name == '/') name++; /* (never with the whole path: it is to be put anywhere) */
    if (kind == 1) {
        size_t n = strlen(name);
        char *folder = must(malloc(n + 2));
        strcpy(folder, name);
        if (n && folder[n - 1] != '/') strcat(folder, "/");
        if (n) {
            put_head(folder, '5', 0, when);
            if (verbose) eprintf("%s\n", folder);
        }
        free(folder);
        int count;
        char **inside = folder_names(path, &count);
        for (int i = 0; i < count; i++) {
            size_t k = strlen(inside[i]);
            if (k && inside[i][k - 1] == '/') inside[i][k - 1] = 0;
            char *more = path_join(path, inside[i]);
            add(more);
            free(more);
            free(inside[i]);
        }
        free(inside);
        return;
    }
    size_t len;
    char *data = read_all(path, &len);
    if (!data) {
        eprintf("tar: %s: %s\n", path, last_error());
        status = 2;
        return;
    }
    put_head(name, '0', len, when);
    put(data, len);
    put(NULL, (512 - len % 512) % 512);
    free(data);
    if (verbose) eprintf("%s\n", name);
}

static u64 number(const unsigned char *s, int n) {
    u64 v = 0;
    if (*s & 0x80) { /* (too large for octal digits) */
        for (int i = n > 8 ? n - 8 : 1; i < n; i++) v = v << 8 | s[i];
        return v;
    }
    while (n && *s == ' ') s++, n--;
    for (; n && *s >= '0' && *s <= '7'; s++, n--) v = v * 8 + (u64)(*s - '0');
    return v;
}

/* Is it one of those asked for, or in a folder that is? */
static int wanted(const char *name, char **files, int count) {
    if (!count) return 1;
    for (int i = 0; i < count; i++) {
        size_t n = strlen(files[i]);
        while (n && files[i][n - 1] == '/') n--;
        if (!strncmp(files[i], name, n) && (!name[n] || name[n] == '/')) return 1;
    }
    return 0;
}

/* A name that would leave the folder it is unpacked in (../x, /x) is made harmless. */
static char *safe(char *name) {
    while (*name == '/') name++;
    for (char *p = name; *p;) {
        char *end = strchr(p, '/');
        size_t n = end ? (size_t)(end - p) : strlen(p);
        if (n == 2 && p[0] == '.' && p[1] == '.') return NULL;
        p += n + (end != NULL);
    }
    return name;
}

static int read_archive(const unsigned char *d, size_t len, int extract, char **files, int count) {
    char *long_name = NULL;
    size_t at = 0;
    int any = 0;
    while (at + 512 <= len) {
        const unsigned char *h = d + at;
        if (!h[0]) break;
        unsigned sum = 0;
        for (int i = 0; i < 512; i++) sum += i >= 148 && i < 156 ? ' ' : h[i];
        if (sum != number(h + 148, 8)) {
            eprintf(any ? "tar: the archive is damaged at byte %lld\n" : "tar: this is no tar archive\n", (i64)at);
            return 2;
        }
        any = 1;
        u64 size = number(h + 124, 12);
        at += 512;
        if (size > len - at) {
            eprintf("tar: the archive ends in the middle of a file\n");
            return 2;
        }
        const unsigned char *data = d + at;
        at += (size + 511) & ~511ull;
        char kind = (char)h[156];
        if (kind == 'L') {
            free(long_name);
            long_name = must(calloc(1, size + 1));
            memcpy(long_name, data, size);
            continue;
        }
        if (kind == 'x') { /* pax: "27 path=a/b.txt\n" */
            for (size_t i = 0; i < size;) {
                size_t n = 0, k = i;
                while (k < size && data[k] >= '0' && data[k] <= '9') n = n * 10 + (size_t)(data[k++] - '0');
                if (!n || i + n > size) break;
                if (k + 6 < i + n && !memcmp(data + k, " path=", 6)) {
                    size_t m = i + n - 1 - (k + 6);
                    free(long_name);
                    long_name = must(calloc(1, m + 1));
                    memcpy(long_name, data + k + 6, m);
                }
                i += n;
            }
            continue;
        }
        if (kind == 'g' || kind == 'K') continue;
        char short_name[260] = "";
        if (!long_name) {
            if (!memcmp(h + 257, "ustar", 5) && h[345]) {
                memcpy(short_name, h + 345, 155);
                strcat(short_name, "/");
            }
            strncat(short_name, (const char *)h, 100);
        }
        char *full = long_name ? long_name : short_name, *name = safe(full);
        if (name && wanted(name, files, count)) {
            size_t n = strlen(name);
            int folder = kind == '5' || (n && name[n - 1] == '/');
            if (!extract) {
                char when[20];
                format_time(number(h + 136, 12), when);
                if (verbose) printf("%c %10llu  %.16s  ", folder ? 'd' : '-', size, when);
                puts(name);
            } else {
                if (verbose) puts(name);
                if (kind != '0' && kind && kind != '7' && !folder) {
                    eprintf("tar: %s: links are left out (RDX has none yet)\n", name);
                    status = status ? status : 1;
                } else if (to_output) {
                    flush();
                    if (!folder) fd_write(1, data, size);
                } else if (*name) {
                    make_folders_for(name);
                    if (folder && n && name[n - 1] == '/') name[n - 1] = 0;
                    if (folder ? file_stat(name, NULL, NULL) != 1 && mkdir(name) != 0 : file_write(name, data, size) != 0) {
                        eprintf("tar: %s: %s\n", name, last_error());
                        status = 2;
                    } else if (!folder) file_set_time(name, number(h + 136, 12));
                }
            }
        } else if (!name) {
            eprintf("tar: %s: left out, it would leave this folder\n", full);
            status = 2;
        }
        free(long_name);
        long_name = NULL;
    }
    return status;
}

int main(int argc, char **argv) {
    char what = 0, *archive = NULL, *folder = NULL;
    int gzip = 0, count = 0;
    char **files = must(calloc((size_t)argc + 1, sizeof(char *)));
    for (int i = 1; i < argc; i++) {
        const char *f = argv[i];
        if (*f != '-' && i > 1) { /* (tar xf a.tar: the first word may go without its -) */
            files[count++] = argv[i];
            continue;
        }
        if (*f == '-') f++;
        for (; *f; f++) {
            if (strchr("cxt", *f)) what = *f;
            else if (*f == 'z') gzip = 1;
            else if (*f == 'v') verbose = 1;
            else if (*f == 'O') to_output = 1;
            else if (*f == 'p') ;
            else if (*f == 'f' || *f == 'C') {
                /* (tar -cfz x: the rest of the letters go on after the name was taken) */
                char *word = i + 1 < argc ? argv[i + 1] : NULL;
                if (!word) {
                    eprintf("tar: something is missing behind -%c\n", *f);
                    return 2;
                }
                if (*f == 'f') archive = word;
                else folder = word;
                for (int k = i + 1; k + 1 < argc; k++) argv[k] = argv[k + 1];
                argc--;
            } else {
                eprintf("tar: there is no option %c\n", *f);
                return 2;
            }
        }
    }
    if (archive && !strcmp(archive, "-")) archive = NULL;
    if (!what) {
        eprintf("usage: tar -c|-x|-t [-z] [-v] [-f ARCHIVE] [-C FOLDER] [files]\n");
        return 2;
    }
    if (what == 'c') {
        char here[512];
        if (!count) {
            eprintf("tar: which files are to go in?\n");
            return 2;
        }
        getcwd(here, sizeof(here));
        if (folder && chdir(folder) != 0) {
            eprintf("tar: %s: no such folder\n", folder);
            return 2;
        }
        for (int i = 0; i < count; i++) add(files[i]);
        chdir(here);
        put(NULL, 1024);
        put(NULL, (10240 - all_len % 10240) % 10240);
        size_t n = archive ? strlen(archive) : 0;
        if ((n > 3 && !strcmp(archive + n - 3, ".gz")) || (n > 4 && !strcmp(archive + n - 4, ".tgz"))) gzip = 1;
        if (gzip) all = (char *)must(gzip_compress((unsigned char *)all, all_len, 6, &all_len));
        if (!archive) fd_write(1, all, all_len);
        else if (file_write(archive, all, all_len) != 0) {
            eprintf("tar: %s: %s\n", archive, last_error());
            return 2;
        }
        return status;
    }
    size_t len;
    unsigned char *data = (unsigned char *)read_all(archive, &len);
    if (!data) {
        eprintf("tar: %s: no such file\n", archive);
        return 2;
    }
    if (len > 2 && data[0] == 0x1f && data[1] == 0x8b) {
        unsigned char *plain;
        if (gzip_decompress(data, len, &plain, &len, (size_t)1 << 31) != 0) {
            eprintf("tar: %s: the gzip data is damaged\n", archive ? archive : "input");
            return 2;
        }
        free(data);
        data = plain;
    }
    if (folder && chdir(folder) != 0) {
        eprintf("tar: %s: no such folder\n", folder);
        return 2;
    }
    return read_archive(data, len, what == 'x', files, count);
}
