/* package.c - programs to install, and those installed (see package.h). */
#include "package.h"
#include "ed25519.h"
#include "inflate.h"
#include "tools.h"
#include "x509.h"

/* ---------------------------------------------------------------- small things */

void to_hex(const unsigned char *data, int len, char *out) {
    for (int i = 0; i < len; i++) snprintf(out + 2 * i, 3, "%02x", data[i]);
}

int from_hex(const char *text, unsigned char *out, int len) {
    for (int i = 0; i < 2 * len; i++) {
        char c = text[i];
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) return -1;
        out[i / 2] = (unsigned char)(i & 1 ? out[i / 2] << 4 | v : v);
    }
    return 0;
}

void key_brief(const unsigned char key[32], char out[24]) {
    unsigned char h[64];
    sha512(key, 32, h);
    snprintf(out, 24, "%02x%02x %02x%02x %02x%02x %02x%02x", h[0], h[1], h[2], h[3], h[4], h[5], h[6], h[7]);
}

void size_words(i64 bytes, char *out, size_t room) {
    static const char *const UNITS[] = {"bytes", "KB", "MB", "GB"};
    int unit = 0;
    i64 tenths = bytes * 10;
    for (; tenths >= 10240 && unit < 3; unit++) tenths = (tenths + 512) / 1024;
    if (!unit || tenths >= 1000) snprintf(out, room, "%lld %s", (tenths + 5) / 10, UNITS[unit]);
    else snprintf(out, room, "%lld.%lld %s", tenths / 10, tenths % 10, UNITS[unit]);
}

int version_compare(const char *a, const char *b) {
    while (*a || *b) {
        if ((*a >= '0' && *a <= '9') || (*b >= '0' && *b <= '9')) {
            u64 x = 0, y = 0;
            for (; *a >= '0' && *a <= '9'; a++) x = x * 10 + (u64)(*a - '0');
            for (; *b >= '0' && *b <= '9'; b++) y = y * 10 + (u64)(*b - '0');
            if (x != y) return x < y ? -1 : 1;
        } else {
            if (*a != *b) return (unsigned char)*a < (unsigned char)*b ? -1 : 1;
            a++, b++;
        }
    }
    return 0;
}

static int good_name(const char *s) {
    size_t n = strlen(s);
    if (!n || n > 32 || s[0] == '-') return 0;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '-')) return 0;
    return 1;
}

static int good_version(const char *s) {
    if (*s < '0' || *s > '9' || strlen(s) > 20) return 0;
    for (; *s; s++)
        if (!((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'z') || *s == '.')) return 0;
    return 1;
}

/* Inside the package's folder, wherever that is, and nothing hidden. */
static int good_path(const char *s) {
    if (!*s || strlen(s) > 100) return 0;
    for (const char *p = s; *p;) {
        size_t n = strcspn(p, "/");
        if (!n || p[0] == '.' || p[0] == ' ' || p[n - 1] == ' ') return 0;
        for (size_t i = 0; i < n; i++)
            if ((unsigned char)p[i] < 32 || p[i] == 127 || strchr("\\:*?\"<>|", p[i])) return 0;
        p += n;
        if (*p && !*++p) return 0;
    }
    return 1;
}

int package_need(const char **list, char name[33], char version[24]) {
    const char *p = *list;
    while (*p == ' ' || *p == ',') p++;
    if (!*p) return 0;
    size_t n = strcspn(p, " ,>");
    snprintf(name, 33, "%.*s", (int)(n < 32 ? n : 32), p);
    p += n;
    version[0] = 0;
    if (p[0] == '>' && p[1] == '=') {
        p += 2;
        n = strcspn(p, " ,>");
        snprintf(version, 24, "%.*s", (int)(n < 23 ? n : 23), p);
        p += n;
    }
    p += strcspn(p, " ,"); /* (package_parse has seen to it that nothing else is there) */
    *list = p;
    return 1;
}

int package_parse(const char *text, package *out, char why[200]) {
    struct {
        const char *name;
        char *to;
        size_t room;
    } fields[] = {
        {"name", out->name, sizeof(out->name)}, {"version", out->version, sizeof(out->version)}, {"title", out->title, sizeof(out->title)},
        {"about", out->about, sizeof(out->about)}, {"publisher", out->publisher, sizeof(out->publisher)}, {"program", out->program, sizeof(out->program)},
        {"needs", out->needs, sizeof(out->needs)}, {"asks", out->asks, sizeof(out->asks)}, {"service", out->service, sizeof(out->service)},
    };
    memset(out, 0, sizeof(*out));
    for (const char *line = text; *line;) {
        size_t n = strcspn(line, "\n"), len = n;
        while (len && (line[len - 1] == '\r' || line[len - 1] == ' ')) len--;
        const char *is = line;
        while (is < line + len && *is != '=') is++;
        if (len && line[0] != '#' && is < line + len) {
            for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
                size_t k = strlen(fields[i].name), value = (size_t)(line + len - is - 1);
                if ((size_t)(is - line) != k || strncmp(line, fields[i].name, k)) continue;
                if (value >= fields[i].room) return snprintf(why, 200, "app.cfg: %s is too long", fields[i].name), -1;
                memcpy(fields[i].to, is + 1, value);
                fields[i].to[value] = 0;
                for (char *c = fields[i].to; *c; c++)
                    if ((unsigned char)*c < 32 || *c == 127) *c = ' ';
            }
        }
        line += n + (line[n] == '\n');
    }
    if (!good_name(out->name)) return snprintf(why, 200, "app.cfg: name= needs small letters, digits and - (at most 32)"), -1;
    if (!strcmp(out->name, "bin")) return snprintf(why, 200, "app.cfg: a package cannot be called bin"), -1;
    if (!good_version(out->version)) return snprintf(why, 200, "app.cfg: version= needs numbers with dots"), -1;
    if (out->program[0] && !good_path(out->program)) return snprintf(why, 200, "app.cfg: program= is no file of the package"), -1;
    if (out->service[0] && (!good_path(out->service) || strchr(out->service, '/'))) return snprintf(why, 200, "app.cfg: service= is no file of the package"), -1;
    if (!out->title[0]) snprintf(out->title, sizeof(out->title), "%s", out->name);
    const char *list = out->needs;
    char name[33], version[24], again[256] = "";
    size_t at = 0;
    while (package_need(&list, name, version)) {
        if (!good_name(name) || (version[0] && !good_version(version)) || !strcmp(name, out->name))
            return snprintf(why, 200, "app.cfg: needs= is a list like: cards>=1.1 sounds"), -1;
        at += (size_t)snprintf(again + at, sizeof(again) - at, "%s%s%s%s", at ? " " : "", name, version[0] ? ">=" : "", version);
        if (at >= sizeof(again)) return snprintf(why, 200, "app.cfg: needs= is too long"), -1;
    }
    strcpy(out->needs, again);
    return 0;
}

/* ---------------------------------------------------------------- signatures */

/* What is signed: the magic and the hash, so that one kind of file cannot stand for another. */
static void to_sign(const char *magic, const void *data, size_t len, unsigned char out[72]) {
    memcpy(out, magic, 8);
    sha512(data, len, out + 8);
}

unsigned char *signed_make(const char *magic, const void *data, size_t len, const unsigned char seed[32], size_t *out_len) {
    unsigned char text[72], *out = malloc(SIGNED_HEAD + len);
    if (!out) return NULL;
    memcpy(out, magic, 8);
    ed25519_public(out + 8, seed);
    to_sign(magic, data, len, text);
    ed25519_sign(out + 40, text, sizeof(text), seed);
    memcpy(out + SIGNED_HEAD, data, len);
    *out_len = SIGNED_HEAD + len;
    return out;
}

int signed_check(const char *magic, const unsigned char *data, size_t len) {
    unsigned char text[72];
    if (len < SIGNED_HEAD || memcmp(data, magic, 8)) return -1;
    to_sign(magic, data + SIGNED_HEAD, len - SIGNED_HEAD, text);
    return ed25519_verify(data + 40, text, sizeof(text), data + 8);
}

/* ---------------------------------------------------------------- package files */

static u64 octal(const unsigned char *s, int n) {
    u64 v = 0;
    while (n && *s == ' ') s++, n--;
    for (; n && *s >= '0' && *s <= '7'; s++, n--) v = v * 8 + (u64)(*s - '0');
    return v;
}

void package_close(package_open_t *p) {
    for (int i = 0; i < p->count; i++) free((void *)p->files[i].name);
    free(p->files);
    free(p->store);
    memset(p, 0, sizeof(*p));
}

const package_file *package_find(const package_open_t *p, const char *name) {
    for (int i = 0; i < p->count; i++)
        if (!strcmp(p->files[i].name, name)) return &p->files[i];
    return NULL;
}

int package_open(const unsigned char *data, size_t len, package_open_t *out, char why[200]) {
    memset(out, 0, sizeof(*out));
    if (len < SIGNED_HEAD || memcmp(data, PACKAGE_MAGIC, 8)) return snprintf(why, 200, "this is no RDX package"), -1;
    if (signed_check(PACKAGE_MAGIC, data, len) != 0) return snprintf(why, 200, "the signature is wrong: the file was changed or damaged on its way"), -1;
    if (package_unpack(data + SIGNED_HEAD, len - SIGNED_HEAD, out, why) != 0) return -1;
    memcpy(out->about.key, data + 8, 32);
    return 0;
}

int package_unpack(const unsigned char *data, size_t len, package_open_t *out, char why[200]) {
    size_t n = 0;
    memset(out, 0, sizeof(*out));
    if (gzip_decompress(data, len, &out->store, &n, 256u << 20) != 0) {
        out->store = NULL;
        return snprintf(why, 200, "its files cannot be unpacked"), -1;
    }
    int room = 0;
    i64 total = 0;
    snprintf(why, 200, "out of memory");
    for (size_t at = 0; at + 512 <= n;) {
        unsigned char *h = out->store + at;
        if (!h[0]) break;
        unsigned sum = 0;
        for (int i = 0; i < 512; i++) sum += i >= 148 && i < 156 ? ' ' : h[i];
        u64 size = octal(h + 124, 12);
        at += 512;
        if (sum != octal(h + 148, 8) || size > n - at) {
            snprintf(why, 200, "its files are damaged");
            goto bad;
        }
        char kind = (char)h[156], name[101];
        memcpy(name, h, 100);
        name[100] = 0;
        size_t k = strlen(name);
        if (kind == '5' && k > 1 && name[k - 1] == '/') name[k - 1] = 0;
        if ((kind != '0' && kind != 0 && kind != '5') || h[345] || !good_path(name) || package_find(out, name)) {
            for (char *c = name; *c; c++)
                if ((unsigned char)*c < 32) *c = '?';
            snprintf(why, 200, "a file in it has a name or kind that is not allowed: %.100s", name);
            goto bad;
        }
        if (kind != '5') { /* (folders come with the files in them) */
            if (out->count == room) {
                package_file *more = out->count < 4096 ? realloc(out->files, (size_t)(room = 2 * room + 32) * sizeof(package_file)) : NULL;
                if (!more) {
                    snprintf(why, 200, "it has too many files");
                    goto bad;
                }
                out->files = more;
            }
            char *own = malloc(k + 1);
            if (!own) goto bad;
            strcpy(own, name);
            out->files[out->count++] = (package_file){own, out->store + at, (size_t)size};
            total += (i64)size;
        }
        at += (size + 511) & ~511ull;
    }
    const package_file *cfg = package_find(out, "app.cfg");
    if (!cfg || cfg->len > 8192) {
        snprintf(why, 200, "app.cfg is missing in it");
        goto bad;
    }
    char text[8193];
    memcpy(text, cfg->data, cfg->len);
    text[cfg->len] = 0;
    if (package_parse(text, &out->about, why) != 0) goto bad;
    char usual[40];
    snprintf(usual, sizeof(usual), "%s.exe", out->about.name);
    if (!out->about.program[0] && !package_find(out, usual)) snprintf(usual, sizeof(usual), "%s.sh", out->about.name);
    if (!out->about.program[0] && package_find(out, usual)) strcpy(out->about.program, usual);
    size_t k = strlen(out->about.program);
    if (k && (!package_find(out, out->about.program) || k < 4 || (strcmp(out->about.program + k - 4, ".exe") && strcmp(out->about.program + k - 3, ".sh")))) {
        snprintf(why, 200, "app.cfg: program= is no .exe or .sh file of the package");
        goto bad;
    }
    if (out->about.service[0] && !package_find(out, out->about.service)) {
        snprintf(why, 200, "app.cfg: service= is no file of the package");
        goto bad;
    }
    out->about.size = total;
    return 0;
bad:
    package_close(out);
    return -1;
}

/* ---------------------------------------------------------------- what is installed */

static int load(const char *folder, int all, package *out) {
    char path[180], why[200], hex[80] = "";
    snprintf(path, sizeof(path), "%s/app.cfg", folder);
    char *text = read_all(path, NULL);
    if (!text) return -1;
    int bad = package_parse(text, out, why);
    free(text);
    const char *name = strrchr(folder, '/');
    if (bad || !name || strcmp(name + 1, out->name)) return -1;
    snprintf(out->folder, sizeof(out->folder), "%s", folder);
    out->all = all;
    if (!out->program[0]) {
        snprintf(path, sizeof(path), "%s/%s.exe", folder, out->name);
        if (file_stat(path, NULL, NULL) == 0) snprintf(out->program, sizeof(out->program), "%s.exe", out->name);
        snprintf(path, sizeof(path), "%s/%s.sh", folder, out->name);
        if (!out->program[0] && file_stat(path, NULL, NULL) == 0) snprintf(out->program, sizeof(out->program), "%s.sh", out->name);
    }
    snprintf(path, sizeof(path), "%s/.key", folder);
    file_read(path, hex, 64);
    from_hex(hex, out->key, 32);
    snprintf(path, sizeof(path), "%s/.files", folder);
    text = read_all(path, NULL); /* "size name" on each line */
    for (char *line = text; line && *line;) {
        i64 size = 0;
        for (; *line >= '0' && *line <= '9'; line++) size = size * 10 + (*line - '0');
        out->size += size;
        line = strchr(line, '\n');
        if (line) line++;
    }
    free(text);
    return 0;
}

static int installed_in(const char *apps, int all, package **out, int count) {
    int n, first = count;
    if (file_stat(apps, NULL, NULL) != 1) return count;
    char **names = folder_names(apps, &n);
    for (int i = 0; names && i < n; i++) {
        size_t k = strlen(names[i]);
        char folder[128];
        package found;
        if (k && names[i][k - 1] == '/') names[i][k - 1] = 0;
        int fits = names[i][0] != '.' && strcmp(names[i], "bin") && snprintf(folder, sizeof(folder), "%s/%s", apps, names[i]) < (int)sizeof(folder);
        for (int j = 0; j < first && fits; j++) fits = strcmp((*out)[j].name, names[i]) != 0;
        free(names[i]);
        if (!fits || load(folder, all, &found) != 0) continue;
        *out = must(realloc(*out, (size_t)(count + 1) * sizeof(package)));
        (*out)[count++] = found;
    }
    free(names);
    return count;
}

int packages_installed(package **out) {
    *out = NULL;
    const char *own = home_path("Apps");
    int count = strcmp(own, "/Apps") ? installed_in(own, 0, out, 0) : 0;
    return installed_in("/Apps", 1, out, count);
}

int package_installed(const char *name, package *out) {
    char folder[128];
    if (!good_name(name)) return -1;
    const char *own = home_path("Apps");
    if (strcmp(own, "/Apps") && snprintf(folder, sizeof(folder), "%s/%s", own, name) < (int)sizeof(folder) && load(folder, 0, out) == 0) return 0;
    snprintf(folder, sizeof(folder), "/Apps/%s", name);
    return load(folder, 1, out);
}

const char *package_path(const char *name, const char *file) {
    static char path[256];
    snprintf(path, sizeof(path), "%s/%s/%s", home_path("Apps"), name, file);
    if (file_stat(path, NULL, NULL) < 0) snprintf(path, sizeof(path), "/Apps/%s/%s", name, file);
    return path;
}

static int listed(const char *file, const char *hex) {
    char *text = read_all(file, NULL);
    int found = 0;
    for (char *line = text; line && *line && !found;) { /* "key who" */
        found = strncmp(line, hex, 64) == 0;
        line = strchr(line, '\n');
        if (line) line++;
    }
    free(text);
    return found;
}

int key_trusted(const unsigned char key[32]) {
    char hex[65];
    to_hex(key, 32, hex);
    return listed(home_path("Apps/.pkg/keys"), hex) || listed("/Apps/.pkg/keys", hex);
}
