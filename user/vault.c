/* vault.c - the encrypted file of passwords (see vault.h).

   The file: "RDXVAULT1\n", salt (16), memory in KiB (4), times (4), nonce
   (12), then the sealed text and its tag (16). All before the text is
   covered by the tag, too. The text: a line for each entry, its five parts
   with tabs between (\t, \n and \\ in them are written with a \). */
#include "vault.h"
#include "argon2.h"
#include "fileops.h"
#include "tls.h"

#define MAGIC "RDXVAULT1\n"
#define HEAD (10 + 16 + 4 + 4 + 12)
#define MOST (4 << 20)

void wipe_out(void *data, size_t len) {
    volatile unsigned char *p = data;
    while (len--) *p++ = 0;
}
static const char *place(const vault *v) { return v->path ? v->path : home_path(".vault"); }
static void put4(unsigned char *p, unsigned v) { for (int i = 0; i < 4; i++) p[i] = (unsigned char)(v >> 8 * i); }
static unsigned get4(const unsigned char *p) { return p[0] | (unsigned)p[1] << 8 | (unsigned)p[2] << 16 | (unsigned)p[3] << 24; }
static void forget_list(vault *v) {
    if (v->list) wipe_out(v->list, sizeof(secret) * (size_t)v->count);
    free(v->list);
    v->list = NULL, v->count = 0;
}
void vault_close(vault *v) {
    forget_list(v);
    wipe_out(v->key, sizeof(v->key));
}
int vault_there(const vault *v) { return file_stat(place(v), NULL, NULL) == 0; }

static int make_key(const char *master, const unsigned char salt[16], unsigned memory, unsigned times, unsigned char key[32]) {
    return argon2id(master, strlen(master), salt, 16, memory, times, 1, NULL, 0, NULL, 0, key, 32);
}

/* ---- the text ---- */

static char *part_out(char *o, const char *s) {
    for (; *s; s++) {
        if (*s == '\t' || *s == '\n' || *s == '\\') *o++ = '\\', *o++ = *s == '\t' ? 't' : *s == '\n' ? 'n' : '\\';
        else *o++ = *s;
    }
    return o;
}
static const char *part_in(const char *p, char *out, size_t max) {
    size_t n = 0;
    for (; *p && *p != '\t' && *p != '\n'; p++) {
        char c = *p;
        if (c == '\\' && p[1]) c = *++p, c = c == 't' ? '\t' : c == 'n' ? '\n' : c;
        if (n + 1 < max) out[n++] = c;
    }
    out[n] = 0;
    return *p == '\t' ? p + 1 : p;
}
static int read_text(vault *v, const char *text) {
    forget_list(v);
    int lines = 0;
    for (const char *p = text; *p; p++) lines += *p == '\n';
    v->list = calloc((size_t)lines + 1, sizeof(secret));
    if (!v->list) return VAULT_FAILED;
    for (const char *p = text; *p;) {
        secret *s = &v->list[v->count];
        char when[24];
        p = part_in(p, s->site, sizeof(s->site)), p = part_in(p, s->user, sizeof(s->user)), p = part_in(p, s->password, sizeof(s->password));
        p = part_in(p, s->note, sizeof(s->note)), p = part_in(p, when, sizeof(when));
        for (const char *d = when; *d >= '0' && *d <= '9'; d++) s->changed = s->changed * 10 + (u64)(*d - '0');
        if (v->count < lines && s->site[0]) v->count++;
        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
    return VAULT_OK;
}

/* ---- the file ---- */

static int write_file(vault *v) {
    size_t room = HEAD + 16 + 1;
    for (int i = 0; i < v->count; i++) room += 2 * (strlen(v->list[i].site) + strlen(v->list[i].user) + strlen(v->list[i].password) + strlen(v->list[i].note)) + 32;
    unsigned char *file = malloc(room);
    if (!file) return VAULT_FAILED;
    memcpy(file, MAGIC, 10), memcpy(file + 10, v->salt, 16), put4(file + 26, v->memory), put4(file + 30, v->times);
    getrandom(file + 34, 12); /* (a new one each time: the same key never seals two texts with one) */
    char *o = (char *)file + HEAD;
    for (int i = 0; i < v->count; i++) {
        const secret *s = &v->list[i];
        o = part_out(o, s->site), *o++ = '\t', o = part_out(o, s->user), *o++ = '\t', o = part_out(o, s->password), *o++ = '\t', o = part_out(o, s->note), *o++ = '\t';
        o += snprintf(o, 24, "%llu\n", s->changed);
    }
    size_t len = (size_t)(o - (char *)file) - HEAD;
    aead_seal(0, v->key, file + 34, file, HEAD, file + HEAD, len, file + HEAD + len);
    const char *to = place(v);
    int bad = file_put(to, file, HEAD + len + 16) != 0;
    wipe_out(file, room), free(file);
    if (bad) return VAULT_FAILED;
    file_set_mode(to, 0600);
    return VAULT_OK;
}

/* With `master` the key is made from it; without, v->key is used. */
static int read_file(vault *v, const char *master) {
    size_t len;
    if (!vault_there(v)) return VAULT_NONE;
    unsigned char *file = (unsigned char *)read_all(place(v), &len);
    if (!file) return VAULT_FAILED;
    int result = VAULT_WRONG;
    if (len >= HEAD + 16 && len < MOST && !memcmp(file, MAGIC, 10)) {
        memcpy(v->salt, file + 10, 16), v->memory = get4(file + 26), v->times = get4(file + 30);
        /* (a file with absurd numbers is not worth hours) */
        if (v->memory >= 8 && v->memory <= 1 << 20 && v->times >= 1 && v->times <= 100) {
            unsigned char key[32];
            if (!master) memcpy(key, v->key, 32);
            if (master && make_key(master, v->salt, v->memory, v->times, key) != 0) result = VAULT_FAILED;
            else if (aead_open(0, key, file + 34, file, HEAD, file + HEAD, len - HEAD - 16, file + len - 16) == 0) {
                file[len - 16] = 0;
                memcpy(v->key, key, 32);
                result = read_text(v, (char *)file + HEAD);
            }
            wipe_out(key, 32);
        }
    }
    wipe_out(file, len), free(file);
    return result;
}

static int new_key(vault *v, const char *master) {
    sys_info info;
    getrandom(v->salt, 16);
    v->memory = sysinfo(&info) == 0 && info.mem_total < 400ull << 20 ? 19456 : 65536, v->times = 3;
    if (make_key(master, v->salt, v->memory, v->times, v->key) != 0) { /* (not that much memory: less, more often) */
        v->memory = 8192, v->times = 8;
        if (make_key(master, v->salt, v->memory, v->times, v->key) != 0) return VAULT_FAILED;
    }
    return VAULT_OK;
}
int vault_make(vault *v, const char *master) {
    if (vault_there(v)) return VAULT_FAILED;
    forget_list(v);
    return new_key(v, master) == VAULT_OK ? write_file(v) : VAULT_FAILED;
}
int vault_unlock(vault *v, const char *master) { return read_file(v, master); }
int vault_again(vault *v) { return read_file(v, NULL); }
int vault_new_master(vault *v, const char *master) {
    int r = vault_again(v);
    vault old = *v;
    if (r != VAULT_OK) return r;
    if (new_key(v, master) == VAULT_OK && write_file(v) == VAULT_OK) { wipe_out(old.key, 32); return VAULT_OK; }
    memcpy(v->key, old.key, 32), memcpy(v->salt, old.salt, 16), v->memory = old.memory, v->times = old.times;
    wipe_out(old.key, 32);
    return VAULT_FAILED;
}

static int find(const vault *v, const char *site, const char *user) {
    for (int i = 0; i < v->count; i++) if (!strcmp(v->list[i].site, site) && !strcmp(v->list[i].user, user)) return i;
    return -1;
}
static void take_out(vault *v, int i) {
    memmove(&v->list[i], &v->list[i + 1], sizeof(secret) * (size_t)(v->count - i - 1));
    wipe_out(&v->list[--v->count], sizeof(secret));
}
int vault_put(vault *v, const secret *s, const char *old_site, const char *old_user) {
    int r = vault_again(v), i;
    if (r != VAULT_OK) return r;
    if (old_site && (i = find(v, old_site, old_user ? old_user : "")) >= 0) take_out(v, i);
    if ((i = find(v, s->site, s->user)) >= 0) take_out(v, i);
    secret *more = calloc((size_t)v->count + 2, sizeof(secret));
    if (!more) return VAULT_FAILED;
    int at = 0; /* by name */
    while (at < v->count && strcmp(v->list[at].site, s->site) <= 0) at++;
    memcpy(more, v->list, sizeof(secret) * (size_t)at), memcpy(more + at + 1, v->list + at, sizeof(secret) * (size_t)(v->count - at));
    more[at] = *s, more[at].changed = time_now();
    int count = v->count + 1;
    forget_list(v);
    v->list = more, v->count = count;
    return write_file(v);
}
int vault_remove(vault *v, const char *site, const char *user) {
    int r = vault_again(v), i;
    if (r != VAULT_OK) return r;
    if ((i = find(v, site, user)) < 0) return VAULT_OK;
    take_out(v, i);
    return write_file(v);
}

/* ---- the keeper: a question is one letter, G (give), K and the key (keep
   it), P (is there one?), U (the same, and it is in use) or L (forget it and
   end). It only talks to programs of its user. ---- */

static int keeper(void) {
    char name[40];
    snprintf(name, sizeof(name), "vault-%d", user_id());
    int fd = local_connect(name);
    if (fd >= 0 && local_peer(fd) != user_id()) { close(fd); return -1; } /* (somebody else took the name) */
    return fd;
}
static int read_whole(int fd, unsigned char *to, int n) {
    int got = 0;
    i64 k;
    while (got < n && (k = read(fd, to + got, (size_t)(n - got))) > 0) got += (int)k;
    return got == n;
}
int vault_from_keeper(vault *v) {
    if (!vault_there(v)) return VAULT_NONE;
    int fd = keeper(), have = 0;
    if (fd < 0) return VAULT_WRONG;
    if (fd_write(fd, "G", 1) >= 0) have = read_whole(fd, v->key, 32);
    close(fd);
    return have ? vault_again(v) : VAULT_WRONG;
}
void vault_to_keeper(const vault *v) {
    int fd = keeper();
    if (fd < 0) {
        int none[2]; /* (it is not to hold the terminal of whoever started it) */
        if (pipe(none) != 0) return;
        spawn("vaultkeeper", none[0], none[1]);
        close(none[0]), close(none[1]);
        for (int i = 0; i < 100 && fd < 0; i++) sleep_ms(20), fd = keeper();
    }
    if (fd < 0) return;
    unsigned char say[33] = {'K'}, yes;
    memcpy(say + 1, v->key, 32);
    if (fd_write(fd, say, 33) >= 0) read_whole(fd, &yes, 1);
    wipe_out(say, 33), close(fd);
}
int vault_unlocked(int used) {
    int fd = keeper();
    unsigned char yes = 0;
    if (fd < 0) return 0;
    if (fd_write(fd, used ? "U" : "P", 1) >= 0) read_whole(fd, &yes, 1);
    close(fd);
    return yes == '+';
}
void vault_lock(void) {
    int fd = keeper();
    if (fd < 0) return;
    fd_write(fd, "L", 1);
    close(fd);
}

/* ---- passwords ---- */

static unsigned below(unsigned n) { /* each number as likely as the others */
    unsigned r, most = 0xFFFFFFFFu / n * n;
    do getrandom(&r, sizeof(r)); while (r >= most);
    return r % n;
}
void password_make(char *out, int len, int how) {
    static const char *const SETS[] = {"abcdefghijkmnpqrstuvwxyz", "ABCDEFGHJKLMNPQRSTUVWXYZ", "23456789", "!#$%&*+-=?@_"}, *const ALIKE[] = {"lo", "IO", "01", ""};
    int on[4] = {1, how & MAKE_CAPITALS, how & MAKE_DIGITS, how & MAKE_SIGNS}, all = 0, size[4];
    for (int s = 0; s < 4; s++) size[s] = on[s] ? (int)strlen(SETS[s]) + (how & MAKE_CLEAR ? 0 : (int)strlen(ALIKE[s])) : 0, all += size[s];
    for (int complete = 0; !complete;) { /* (until there is something of each kind in it) */
        int seen[4] = {0};
        for (int i = 0; i < len; i++) {
            int k = (int)below((unsigned)all), s = 0;
            while (k >= size[s]) k -= size[s++];
            int plain = (int)strlen(SETS[s]);
            out[i] = k < plain ? SETS[s][k] : ALIKE[s][k - plain], seen[s] = 1;
        }
        complete = 1;
        for (int s = 0; s < 4; s++) if (on[s] && !seen[s] && len >= 4) complete = 0;
    }
    out[len] = 0;
}
int password_bits(const char *p) {
    int kinds = 0, len = 0, low = 0, high = 0, digit = 0, other = 0, same = 0;
    for (const char *c = p; *c; c++, len++) {
        if (*c >= 'a' && *c <= 'z') low = 26;
        else if (*c >= 'A' && *c <= 'Z') high = 26;
        else if (*c >= '0' && *c <= '9') digit = 10;
        else other = 33;
        if (c > p && (*c == c[-1] || *c == c[-1] + 1 || *c == c[-1] - 1)) same++; /* (aaaa, 1234) */
    }
    kinds = low + high + digit + other;
    int bits = 0; /* of one letter, in tenths */
    for (double n = kinds; n > 1; n /= 1.1) bits++; /* (log2(1.1) = 0.1375) */
    return (len - same) * bits * 1375 / 10000 + same;
}
