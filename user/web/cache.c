/* web/cache.c - what was fetched before, kept on the disk. Part of the
   browser (included by fetch.c).

   It goes by the rules of HTTP (RFC 9111), as a private cache:
     - only answers to a plain GET with status 200 are kept, and none that
       say "no-store";
     - a copy is used without asking for as long as the server said
       (Cache-Control: max-age, or Expires); if it said nothing, for a tenth
       of the time since the last change, an hour at most, and never for a
       page itself;
     - after that the server is asked whether it has changed (ETag,
       Last-Modified): "304 Not Modified" is all it has to send then;
     - loading a page again (Ctrl+R) always asks;
     - answers that depend on cookies or on who asks (Vary) are used only
       for the same ones.
   Each site has its own copies: otherwise one could find out, by the time
   it takes, what the user has seen elsewhere.

   One file for each, /.browser/cache/NUMBER: a few lines about it, the
   answer's headers, and its body, unpacked. All together they take 192 MB
   at most, or a quarter of what is free on the disk; those not used for the
   longest go first.

   fetch_lock is not held here; the files are replaced in one step, so two
   browsers may keep the same thing at once. */

#define CACHE_FOLDER home_path(".browser/cache")
#define CACHE_SIZE home_path(".browser/cache-size") /* how much is in it, or "?" while a browser runs */
#define CACHE_MOST ((u64)192 << 20)
#define CACHE_ONE (8u << 20) /* nothing bigger is kept */

u64 strtoull(const char *s, char **end, int base);
void qsort(void *data, size_t count, size_t size, int (*compare)(const void *, const void *));

static volatile int cache_ask;     /* the page is being loaded again: ask about everything */
static volatile u64 cache_added;   /* bytes kept since the browser started */
static u64 cache_before;           /* what was there when it started */
static volatile int cache_used, cache_renewed; /* (for BROWSER_TRACE and the tests) */
static u64 cache_room;             /* how much may be there (0: nothing is kept) */

/* Writing to the disk takes a few ms for each file, so a thread of its own
   does it, in order. What still waits here is as good as written: it is
   looked for here first. */
typedef struct CacheJob {
    struct CacheJob *next;
    char path[64];
    char *file; /* NULL: the file is to go */
    size_t len;
} CacheJob;
#define CACHE_WAITING (24u << 20) /* more than this does not wait: it is not kept */
static CacheJob *cache_jobs;      /* the oldest first; it leaves when it is done */
static size_t cache_waiting;
static mutex_t cache_lock;
static cond_t cache_news;
static int cache_ending, cache_writer_tid = -1;

static void cache_do(const CacheJob *j) {
    if (!j->file) {
        file_delete(j->path);
        return;
    }
    if (file_write(j->path, j->file, j->len) == 0) cache_added += j->len; /* (in one step, also over an older one) */
}

static void cache_writer(void *arg) {
    (void)arg;
    mutex_lock(&cache_lock);
    for (;;) {
        CacheJob *j = cache_jobs;
        if (!j) {
            if (cache_ending) break;
            cond_wait(&cache_news, &cache_lock);
            continue;
        }
        mutex_unlock(&cache_lock);
        cache_do(j);
        mutex_lock(&cache_lock);
        cache_jobs = j->next;
        cache_waiting -= j->len;
        free(j->file);
        free(j);
    }
    mutex_unlock(&cache_lock);
    thread_exit();
}

/* Have a file written (it is freed then), or deleted. */
static void cache_later(const char *path, char *file, size_t len) {
    CacheJob *j = calloc(1, sizeof(*j));
    if (!j) {
        free(file);
        return;
    }
    strcpy(j->path, path);
    mutex_lock(&cache_lock);
    if (file && cache_waiting + len > CACHE_WAITING) { /* (then at least no older copy stays) */
        free(file);
        file = NULL;
        len = 0;
    }
    j->file = file;
    j->len = len;
    CacheJob **end = &cache_jobs;
    while (*end) end = &(*end)->next;
    *end = j;
    cache_waiting += len;
    cond_wake(&cache_news);
    mutex_unlock(&cache_lock);
}

/* The file, from what waits or from the disk (NUL-terminated), or NULL. */
static char *cache_read(const char *path, size_t *len) {
    int waits = 0;
    char *file = NULL;
    mutex_lock(&cache_lock);
    CacheJob *last = NULL;
    for (CacheJob *j = cache_jobs; j; j = j->next)
        if (!strcmp(j->path, path)) last = j;
    if (last) {
        waits = 1;
        if (last->file && (file = malloc(last->len + 1)) != NULL) {
            memcpy(file, last->file, last->len);
            file[last->len] = 0;
            *len = last->len;
        }
    }
    mutex_unlock(&cache_lock);
    if (waits) return file;
    i64 size;
    u64 when, now = time_now();
    if (file_stat(path, &size, &when) != 0) return NULL;
    file = read_all(path, len);
    if (file && when + 86400 < now) file_set_time(path, now); /* (used again) */
    return file;
}

typedef struct {
    char key[2048 + 320];  /* the address, and for whom */
    char etag[256], modified[64];
    char vary[200];        /* the headers it depends on */
    u64 vary_sum;          /* and what they were */
    u64 until;             /* good without asking until then */
    char *file;            /* the whole file (malloc'd); these are in it: */
    char *head, *body;
    size_t head_len, body_len;
    char type[96], security[256];
} CacheEntry;

static u64 cache_sum(u64 h, const char *s) {
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 1099511628211ull;
    return (h ^ 0xFF) * 1099511628211ull;
}

static void cache_path(const char *key, char *out) {
    snprintf(out, 64, "%s/%016llx", CACHE_FOLDER, cache_sum(14695981039346656037ull, key));
}

/* "Sun, 06 Nov 1994 08:49:37 GMT" in seconds since 1970, or 0. */
static u64 http_date(const char *s) {
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const char *p = strchr(s, ',');
    if (!p) return 0;
    while (*++p == ' ') {}
    int day = atoi(p), month = -1;
    while (*p && *p != ' ' && *p != '-') p++;
    if (!*p) return 0;
    for (int i = 0; i < 12; i++)
        if (!strncasecmp(p + 1, months + i * 3, 3)) month = i;
    if (month < 0 || strlen(p) < 6) return 0;
    int year = atoi(p + 5);
    const char *t = strchr(p, ':');
    if (!t || t - p < 2 || day < 1 || day > 31 || year < 1970 || year > 9999) return 0;
    int hour = atoi(t - 2), minute = atoi(t + 1), second = t[1] && t[2] && t[3] == ':' ? atoi(t + 4) : 0;
    int y = year - (month < 2), m = (month + 10) % 12; /* (years from March: the leap day is last) */
    i64 days = (i64)365 * y + y / 4 - y / 100 + y / 400 + (m * 153 + 2) / 5 + day - 1 - 719468;
    return (u64)(days * 86400 + hour * 3600 + minute * 60 + second);
}

/* The number after a word of Cache-Control ("max-age=60"): -1 if it is not
   there, 0 if it has none. */
static i64 cache_word(const char *control, const char *word) {
    size_t n = strlen(word);
    for (const char *p = control; *p;) {
        while (*p == ' ' || *p == ',') p++;
        if (!strncasecmp(p, word, n) && (!p[n] || p[n] == '=' || p[n] == ',' || p[n] == ' ')) {
            if (p[n] != '=') return 0;
            const char *d = p + n + 1 + (p[n + 1] == '"');
            i64 v = 0;
            for (; *d >= '0' && *d <= '9' && v < 4000000000ll; d++) v = v * 10 + (*d - '0');
            return v;
        }
        while (*p && *p != ',') p++;
    }
    return -1;
}

/* What the request sends for the headers in `vary` (Origin and Cookie; the
   others are always the same here). 0 if it names one that is not known. */
static int cache_vary(const char *vary, const char *request, u64 *sum) {
    *sum = 14695981039346656037ull;
    for (const char *p = vary; *p;) {
        while (*p == ' ' || *p == ',') p++;
        size_t n = strcspn(p, ", ");
        if (!n) break;
        static const char *const same[] = {"accept", "accept-encoding", "accept-language", "user-agent", "host", "connection"};
        static const char *const known[] = {"origin", "cookie", "referer"};
        int found = 0;
        for (int i = 0; i < 6; i++) found |= strlen(same[i]) == n && !strncasecmp(p, same[i], n);
        for (int i = 0; i < 3; i++) {
            if (strlen(known[i]) != n || strncasecmp(p, known[i], n)) continue;
            char *value = malloc(8192);
            if (!value) return 0;
            value[0] = 0;
            header_value(request, known[i], value, 8192);
            *sum = cache_sum(*sum, value);
            free(value);
            found = 1;
        }
        /* (what browsers may tell, and this one does not) */
        if (!strncasecmp(p, "sec-", 4) || !strncasecmp(p, "x-requested-with", n) || !strncasecmp(p, "save-data", n) || !strncasecmp(p, "dpr", n)) found = 1;
        if (!found) return 0;
        p += n;
    }
    return 1;
}

static void cache_entry_free(CacheEntry *e) {
    if (!e) return;
    free(e->file);
    free(e);
}

static char *cache_line(char **at) {
    char *line = *at, *end = line ? strchr(line, '\n') : NULL;
    if (!end) {
        *at = NULL;
        return "";
    }
    *end = 0;
    *at = end + 1;
    return line;
}

/* The copy for `key` that fits this request, or NULL. */
static CacheEntry *cache_find(const char *key, const char *request) {
    char path[64];
    cache_path(key, path);
    if (!cache_room) return NULL;
    CacheEntry *e = calloc(1, sizeof(*e));
    size_t len = 0;
    if (!e || !(e->file = cache_read(path, &len))) {
        free(e);
        return NULL;
    }
    char *at = e->file;
    int ok = !strcmp(cache_line(&at), "RDX kept 1") && !strcmp(cache_line(&at), key);
    if (ok) {
        e->until = strtoull(cache_line(&at), NULL, 10);
        e->vary_sum = strtoull(cache_line(&at), NULL, 10);
        e->head_len = (size_t)strtoull(cache_line(&at), NULL, 10);
        e->body_len = (size_t)strtoull(cache_line(&at), NULL, 10);
        snprintf(e->vary, sizeof(e->vary), "%s", cache_line(&at));
        snprintf(e->etag, sizeof(e->etag), "%s", cache_line(&at));
        snprintf(e->modified, sizeof(e->modified), "%s", cache_line(&at));
        snprintf(e->type, sizeof(e->type), "%s", cache_line(&at));
        snprintf(e->security, sizeof(e->security), "%s", cache_line(&at));
        u64 sum;
        ok = at && e->head_len && e->head_len < len && e->body_len < len && (size_t)(at - e->file) + e->head_len + e->body_len == len
             && cache_vary(e->vary, request, &sum) && sum == e->vary_sum;
        snprintf(e->key, sizeof(e->key), "%s", key);
        e->head = at;
        e->body = at + e->head_len;
        ok = ok && !e->head[e->head_len - 1]; /* (it ends with a 0) */
    }
    if (!ok) {
        cache_entry_free(e);
        return NULL;
    }
    return e;
}

/* How long an answer with these headers is good: until when, or 0 if it
   may not be kept at all. */
static u64 cache_until(const char *head, int page) {
    char value[600];
    u64 now = time_now();
    value[0] = 0;
    header_value(head, "Cache-Control", value, sizeof(value));
    if (cache_word(value, "no-store") >= 0) return 0;
    i64 most = cache_word(value, "max-age"), age = 0;
    int none = cache_word(value, "no-cache") >= 0;
    char text[64];
    if (header_value(head, "Age", text, sizeof(text))) age = atoi(text);
    if (none) return 1;
    if (most >= 0) return most > age ? now + (u64)(most - age) : 1;
    u64 date = header_value(head, "Date", text, sizeof(text)) ? http_date(text) : 0;
    if (!date) date = now;
    if (header_value(head, "Expires", text, sizeof(text))) {
        u64 end = http_date(text);
        return end > date + (u64)age ? now + (end - date) - (u64)age : 1;
    }
    if (header_value(head, "Pragma", text, sizeof(text)) && !strncasecmp(text, "no-cache", 8)) return 1;
    if (!page && header_value(head, "Last-Modified", text, sizeof(text))) {
        u64 changed = http_date(text);
        if (changed && changed < date) return now + ((date - changed) / 10 < 3600 ? (date - changed) / 10 : 3600);
    }
    return 1;
}

static void cache_write(const CacheEntry *e) {
    char path[64];
    size_t room = strlen(e->key) + e->head_len + e->body_len + 1200;
    char *file = malloc(room);
    if (!file) return;
    size_t n = (size_t)snprintf(file, room, "RDX kept 1\n%s\n%llu\n%llu\n%llu\n%llu\n%s\n%s\n%s\n%s\n%s\n", e->key, e->until, e->vary_sum,
                                (u64)e->head_len, (u64)e->body_len, e->vary, e->etag, e->modified, e->type, e->security);
    memcpy(file + n, e->head, e->head_len);
    memcpy(file + n + e->head_len, e->body, e->body_len);
    n += e->head_len + e->body_len;
    cache_path(e->key, path);
    cache_later(path, file, n);
}

/* Keep an answer, if it may be. `head` ends with an empty string after its
   last line. */
static void cache_keep(const char *key, const char *request, const char *head, const Fetched *f, int page) {
    if (!cache_room || cache_added > cache_room || f->len > CACHE_ONE || strlen(key) >= sizeof(((CacheEntry *)0)->key) - 1 || strchr(key, '\n')) return;
    char text[300];
    CacheEntry *e = calloc(1, sizeof(*e));
    if (!e) return;
    int cookies = header_value(head, "Set-Cookie", text, sizeof(text));
    e->until = cookies && page ? 0 : cache_until(head, page);
    header_value(head, "ETag", e->etag, sizeof(e->etag));
    header_value(head, "Last-Modified", e->modified, sizeof(e->modified));
    int plain = !header_value(head, "Vary", text, sizeof(text)) || strlen(text) < sizeof(e->vary) - 1;
    if (plain && header_value(head, "Vary", text, sizeof(text))) strcpy(e->vary, text);
    int usable = e->until > 1 || e->etag[0] || e->modified[0];
    if (e->until && usable && plain && !f->refresh[0] && !f->disposition[0] && strlen(e->etag) < sizeof(e->etag) - 1
        && cache_vary(e->vary, request, &e->vary_sum) && (e->file = malloc(strlen(head) + 3)) != NULL) {
        /* (cookies are set once, not again whenever the copy is used) */
        for (const char *line = head; *line;) {
            const char *end = strchr(line, '\n');
            size_t n = end ? (size_t)(end + 1 - line) : strlen(line);
            if (strncasecmp(line, "Set-Cookie", 10)) memcpy(e->file + e->head_len, line, n), e->head_len += n;
            line += n;
        }
        e->file[e->head_len++] = 0;
        snprintf(e->key, sizeof(e->key), "%s", key);
        e->head = e->file;
        e->body = f->body;
        e->body_len = f->len;
        snprintf(e->type, sizeof(e->type), "%s", f->type);
        snprintf(e->security, sizeof(e->security), "%s", f->security);
        cache_write(e);
    }
    cache_entry_free(e);
}

/* Answer with the copy. 0, or -1 if there is no memory. */
static int cache_answer(const CacheEntry *e, Fetched *f, int with_head) {
    f->body = malloc(e->body_len + 1);
    if (with_head) f->head = malloc(e->head_len);
    if (!f->body || (with_head && !f->head)) {
        free(f->body);
        free(f->head);
        f->body = f->head = NULL;
        return -1;
    }
    memcpy(f->body, e->body, e->body_len);
    f->body[e->body_len] = 0;
    f->len = e->body_len;
    if (with_head) memcpy(f->head, e->head, e->head_len);
    strcpy(f->type, e->type);
    strcpy(f->security, e->security);
    f->status = 200;
    return 0;
}

/* The server says the copy is still right: it is good for a while again. */
static void cache_renew(CacheEntry *e, const char *head, int page) {
    char text[64];
    u64 until = cache_until(header_value(head, "Cache-Control", text, sizeof(text)) || header_value(head, "Expires", text, sizeof(text)) ? head : e->head, page);
    if (until > e->until && until > 1) {
        e->until = until;
        cache_write(e);
    }
}

static void cache_drop(const char *key) {
    char path[64];
    cache_path(key, path);
    if (cache_room) cache_later(path, NULL, 0);
}

typedef struct { char *name; u64 when, size; } CacheFile;
static int cache_older(const void *a, const void *b) {
    u64 x = ((const CacheFile *)a)->when, y = ((const CacheFile *)b)->when;
    return x < y ? -1 : x > y;
}

/* Throw away what was not used for the longest until `most` bytes are left.
   How many are. (Not while other threads work: it changes the folder.) */
static u64 cache_trim(u64 most) {
    int count = 0;
    char **names = folder_names(CACHE_FOLDER, &count);
    CacheFile *files = calloc((size_t)count + 1, sizeof(CacheFile));
    u64 all = 0;
    for (int i = 0; names && files && i < count; i++) {
        char path[400];
        i64 size = 0;
        files[i].name = names[i];
        snprintf(path, sizeof(path), "%s/%s", CACHE_FOLDER, names[i]);
        if (file_stat(path, &size, &files[i].when) == 0 && size > 0) files[i].size = (u64)size;
        all += files[i].size;
    }
    if (files && all > most) {
        qsort(files, (size_t)count, sizeof(CacheFile), cache_older);
        for (int i = 0; i < count && all > most / 4 * 3; i++) {
            char path[400];
            snprintf(path, sizeof(path), "%s/%s", CACHE_FOLDER, files[i].name);
            if (file_delete(path) == 0) all -= files[i].size;
        }
    }
    for (int i = 0; names && i < count; i++) free(names[i]);
    free(names);
    free(files);
    return all;
}

/* When the browser starts, and ends. */
static void cache_open(int is_tab) {
    sys_info s;
    if (is_tab) { /* (whoever has the window has opened it, and keeps the count) */
        cache_room = shared ? shared->cache_room : 0;
        cache_writer_tid = cache_room ? thread_create(cache_writer, NULL) : -1;
        if (cache_writer_tid < 0) cache_room = 0;
        return;
    }
    if (is_private || getenv("BROWSER_NO_CACHE") || sysinfo(&s) || !s.disk_capacity) return;
    u64 free_there = s.disk_capacity > s.disk_used ? s.disk_capacity - s.disk_used : 0;
    cache_room = free_there / 4 < CACHE_MOST ? free_there / 4 : CACHE_MOST;
    if (cache_room < (1 << 20)) cache_room = 0;
    if (!cache_room) return;
    mkdir(home_path(".browser"));
    mkdir(CACHE_FOLDER);
    char *text = read_all(CACHE_SIZE, NULL);
    cache_before = !text ? 0 : text[0] == '?' ? cache_trim(cache_room) : strtoull(text, NULL, 10);
    free(text);
    file_write(CACHE_SIZE, "?", 1);
    if (shared) {
        shared->cache_room = cache_room;
        shared->cache_before = cache_before;
        shared->counted = 1;
        return; /* (it keeps nothing itself) */
    }
    cache_writer_tid = thread_create(cache_writer, NULL);
    if (cache_writer_tid < 0) cache_room = 0;
}

/* Everything goes (with the pages visited), or what one page was. */
static void cache_forget(const char *url) {
    if (!cache_room) return;
    if (url) {
        char *key = malloc(strlen(url) + 8);
        if (key) cache_drop(strcat(strcpy(key, url), " page"));
        free(key);
        return;
    }
    for (int waits = 1; waits;) { /* (what is still to be written: first that) */
        mutex_lock(&cache_lock);
        waits = cache_jobs != NULL;
        mutex_unlock(&cache_lock);
        if (waits) sleep_ms(1);
    }
    cache_before = cache_trim(0);
    cache_added = 0;
    if (shared) shared->cache_before = shared->cache_added = 0;
}

static void cache_close(int is_tab) {
    if (!cache_room) return;
    char text[32];
    mutex_lock(&cache_lock); /* what waits is written first */
    cache_ending = 1;
    cond_wake(&cache_news);
    mutex_unlock(&cache_lock);
    if (cache_writer_tid >= 0) thread_join(cache_writer_tid);
    if (getenv("BROWSER_TRACE")) printf("[cache] %d used, %d still right, %llu bytes kept\n", cache_used, cache_renewed, cache_added);
    if (is_tab) {
        __sync_fetch_and_add(&shared->cache_added, cache_added);
        return;
    }
    if (shared && !shared->counted) return; /* (a tab crashed: the next browser counts anew) */
    u64 all = shared ? shared->cache_before + shared->cache_added : cache_before + cache_added; /* (what was replaced is counted twice: then it is counted anew) */
    if (all > cache_room) all = cache_trim(cache_room);
    file_write(CACHE_SIZE, text, (size_t)snprintf(text, sizeof(text), "%llu", all));
}
