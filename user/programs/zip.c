/* zip - pack files as Windows and everybody else can open them: zip all.zip a.txt folder
   Usage: zip [-0 to -9] [-q] [-j] ARCHIVE FILES     folders go in with all that is in them
     -j  without the folders' names     (unzip takes it apart) */
#include "deflate.h"
#include "tools.h"

static unsigned char *all, *list;
static size_t all_len, all_room, list_len, list_room;
static int entries, level = 6, quiet, names_only, status;

static void put(unsigned char **to, size_t *len, size_t *room, const void *data, size_t n) {
    if (*len + n > *room) *to = must(realloc(*to, *room = 2 * (*len + n) + 65536));
    memcpy(*to + *len, data, n);
    *len += n;
}
static void put_number(unsigned char *to, u64 v, int n) {
    for (int i = 0; i < n; i++) to[i] = (unsigned char)(v >> 8 * i);
}

static void add(const char *path) {
    i64 size;
    u64 when = 0;
    int kind = file_stat(path, &size, &when);
    if (kind < 0) {
        eprintf("zip: %s: no such file\n", path);
        status = 1;
        return;
    }
    const char *name = path;
    while (*name == '/' || (name[0] == '.' && name[1] == '/')) name += *name == '/' ? 1 : 2;
    if (kind == 1) {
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
        if (count || names_only) return; /* (an empty folder is noted by itself) */
    }
    if (names_only && strrchr(name, '/')) name = strrchr(name, '/') + 1;
    size_t len = 0, packed_len = 0, n = strlen(name);
    unsigned char *data = kind ? NULL : (unsigned char *)read_all(path, &len), *packed = NULL;
    if (!kind && !data) {
        eprintf("zip: %s: %s\n", path, last_error());
        status = 1;
        return;
    }
    if (len && level) packed = must(deflate_raw(data, len, level, &packed_len));
    int method = packed && packed_len < len ? 8 : 0;
    if (!method) packed_len = len;
    char text[20];
    format_time((u64)((i64)when + 60 * time_zone_minutes()), text);
    int year = atoi(text), date = year < 1980 ? 33 : (year - 1980) << 9 | atoi(text + 5) << 5 | atoi(text + 8);
    int time = year < 1980 ? 0 : atoi(text + 11) << 11 | atoi(text + 14) << 5 | atoi(text + 17) / 2;
    char *shown = must(malloc(n + 2));
    strcpy(shown, name);
    if (kind && n && shown[n - 1] != '/') strcat(shown, "/"), n++;
    /* The same twenty-six bytes stand before the file and in the list at the end. */
    unsigned char same[26], h[46] = {'P', 'K', 1, 2, 20, 0};
    put_number(same, 20, 2);
    put_number(same + 2, 0x800, 2); /* (names are UTF-8) */
    put_number(same + 4, (u64)method, 2);
    put_number(same + 6, (u64)time, 2);
    put_number(same + 8, (u64)date, 2);
    put_number(same + 10, crc32_of(0, data ? data : (unsigned char *)"", len), 4);
    put_number(same + 14, packed_len, 4);
    put_number(same + 18, len, 4);
    put_number(same + 22, n, 2);
    put_number(same + 24, 0, 2);
    memcpy(h + 6, same, 26);
    put_number(h + 38, kind ? 16 : 32, 4);
    put_number(h + 42, all_len, 4);
    put(&list, &list_len, &list_room, h, 46);
    put(&list, &list_len, &list_room, shown, n);
    put(&all, &all_len, &all_room, "PK\3\4", 4);
    put(&all, &all_len, &all_room, same, 26);
    put(&all, &all_len, &all_room, shown, n);
    if (len) put(&all, &all_len, &all_room, method ? packed : data, packed_len);
    entries++;
    if (!quiet) printf("  %s (%d%% smaller)\n", shown, len ? (int)(100 - (i64)packed_len * 100 / (i64)len) : 0);
    free(shown), free(data), free(packed);
}

int main(int argc, char **argv) {
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++)
        for (const char *f = argv[i] + 1; *f; f++) {
            if (*f >= '0' && *f <= '9') level = *f - '0';
            else if (*f == 'q') quiet = 1;
            else if (*f == 'j') names_only = 1;
            else if (*f != 'r') {
                eprintf("zip: there is no option -%c\n", *f);
                return 2;
            }
        }
    if (argc - i < 2) {
        eprintf("usage: zip [-0 to -9] [-q] [-j] ARCHIVE FILES\n");
        return 2;
    }
    char *archive = argv[i++];
    const char *slash = strrchr(archive, '/');
    if (!strchr(slash ? slash : archive, '.')) {
        char *longer = must(malloc(strlen(archive) + 5));
        archive = strcat(strcpy(longer, archive), ".zip");
    }
    for (; i < argc; i++) add(argv[i]);
    if (all_len + list_len >= 0xFFFFFFFFull || entries > 65535) {
        eprintf("zip: that is too much for one zip archive\n");
        return 1;
    }
    unsigned char end[22] = {'P', 'K', 5, 6};
    put_number(end + 8, (u64)entries, 2);
    put_number(end + 10, (u64)entries, 2);
    put_number(end + 12, list_len, 4);
    put_number(end + 16, all_len, 4);
    if (list_len) put(&all, &all_len, &all_room, list, list_len);
    put(&all, &all_len, &all_room, end, 22);
    if (file_write(archive, all, all_len) != 0) {
        eprintf("zip: %s: %s\n", archive, last_error());
        return 1;
    }
    return status;
}
