/* web/storage.c - what localStorage and sessionStorage hold, between pages.
   Part of the browser.

   While a page is there its storage is two maps in the scripts' heap
   (js_dom.c). localStorage is also kept on the disk, one file for each
   site, ~/.browser/storage/NUMBER; sessionStorage, and in a private window
   both, only in the memory of the tab.

   A file is the site ("https://example.com"), a line end, and for each entry
   "LENGTH LENGTH\n", the key and the value. It is written a moment after a
   change and when the page goes. Another tab may show the same site: only
   the entries that were changed here are put into the file as it is then.

   A page from another site inside a page has a store of its own for each
   site it stands in: otherwise it could follow people from site to site. */

#define STORAGE_FOLDER home_path(".browser/storage")

static int site_says_url(const char *url, int what); /* (sites.c) */

#pragma clang section bss="" data=""
typedef struct TabStore {
    struct TabStore *next;
    char *name, *text;
    size_t len;
} TabStore;
static TabStore *tab_stores; /* (only in memory) */
static int stores_epoch;     /* grows when something was forgotten */
#pragma clang section bss=".rlmb$m" data=".rlmd$m"

static u64 local_since;
static int session_dirty, storage_in_memory, storage_epoch;
static char storage_name[600]; /* the site ("": it has no storage: nothing is kept) */

static void storage_file(const char *name, char *path, size_t max) {
    u64 h = 14695981039346656037ull;
    for (const char *p = name; *p; p++) h = (h ^ (unsigned char)*p) * 1099511628211ull;
    snprintf(path, max, "%s/%016llx", STORAGE_FOLDER, h);
}

static TabStore *tab_store(const char *name, int session, int make) {
    char full[620];
    snprintf(full, sizeof(full), "%c%s", session ? 's' : 'l', name);
    for (TabStore *t = tab_stores; t; t = t->next) if (!strcmp(t->name, full)) return t;
    TabStore *t = make ? calloc(1, sizeof(TabStore)) : NULL;
    if (!t) return NULL;
    if (!(t->name = copy_of(full, (int)strlen(full)))) { free(t); return NULL; }
    t->next = tab_stores;
    return tab_stores = t;
}

/* The entries as text (malloc'd, NULL: none). */
static char *store_read(int session, size_t *len) {
    char path[200];
    *len = 0;
    if (session || storage_in_memory) {
        TabStore *t = tab_store(storage_name, session, 0);
        char *copy = t && t->len ? malloc(t->len) : NULL;
        if (copy) memcpy(copy, t->text, *len = t->len);
        return copy;
    }
    storage_file(storage_name, path, sizeof(path));
    char *text = read_all(path, len);
    size_t n = strlen(storage_name);
    if (!text || *len <= n || memcmp(text, storage_name, n) || text[n] != '\n') { /* (or two sites with one number) */
        free(text);
        *len = 0;
        return NULL;
    }
    *len -= n + 1;
    memmove(text, text + n + 1, *len);
    return text;
}

/* The entry at *at; 0 at the end, or if the rest is damaged. */
static int store_entry(const char *text, size_t len, size_t *at, const char **key, int *klen, const char **value, int *vlen) {
    size_t p = *at, n[2] = {0, 0};
    for (int k = 0; k < 2; k++) {
        size_t from = p;
        while (p < len && text[p] >= '0' && text[p] <= '9' && n[k] < 100000000) n[k] = n[k] * 10 + (size_t)(text[p++] - '0');
        if (p == from || p >= len || text[p++] != (k ? '\n' : ' ')) return 0;
    }
    if (n[0] > len - p || n[1] > len - p - n[0]) return 0;
    *key = text + p, *klen = (int)n[0], *value = text + p + n[0], *vlen = (int)n[1];
    *at = p + n[0] + n[1];
    return 1;
}

static void store_put(Buf *b, const char *key, int klen, const char *value, int vlen) {
    char head[40];
    snprintf(head, sizeof(head), "%d %d\n", klen, vlen);
    buf_c(b, head), buf_add(b, key, klen), buf_add(b, value, vlen);
}

/* A page begins: what its site has kept. */
static void storage_fill(void) {
    storage_name[0] = 0;
    storage_bytes[0] = storage_bytes[1] = 0;
    storage_in_memory = is_private || site_says_url(current_url, SITE_COOKIES);
    storage_epoch = stores_epoch;
    local_dirty = session_dirty = local_cleared = 0;
    const Realm *me = &realm_list[realm_now];
    if (me->kind == REALM_WORKER) return;
    char own[256];
    origin_of(current_url, own, sizeof(own));
    if (!strcmp(own, "null")) { /* a file on this computer: each its own */
        if (current_url[0] != '/' && strncmp(current_url, "file:", 5)) return;
        snprintf(storage_name, sizeof(storage_name), "file:%.500s", current_url);
        storage_name[5 + strcspn(storage_name + 5, "?#")] = 0;
    } else {
        const Realm *top = me;
        for (int i = 0; top->kind == REALM_FRAME && i < MAX_REALMS; i++)
            if (realm_list[i].used && realm_list[i].id == top->parent) top = &realm_list[i], i = -1;
        char outer[256] = "", host[256], outer_host[256], path[8];
        int https;
        if (top != me) origin_of(top->url, outer, sizeof(outer));
        if (outer[0] && url_host_path(own, &https, host, sizeof(host), path, sizeof(path)) && url_host_path(outer, &https, outer_host, sizeof(outer_host), path, sizeof(path)) && strcmp(site_of(host), site_of(outer_host)))
            snprintf(storage_name, sizeof(storage_name), "%s in %s", own, site_of(outer_host));
        else snprintf(storage_name, sizeof(storage_name), "%s", own);
    }
    for (int session = 0; session < 2; session++) {
        size_t len, at = 0;
        char *text = store_read(session, &len);
        const char *key, *value;
        int klen, vlen;
        JsObj *map = (session ? session_storage : local_storage)->target;
        while (text && store_entry(text, len, &at, &key, &klen, &value, &vlen)) {
            Value k = v_str(str_new(key, klen)), v = v_str(str_new(value, vlen));
            map_put(map, k, v);
            storage_bytes[session] += (size_t)klen + (size_t)vlen;
        }
        free(text);
    }
}

static void store_save(int session) {
    JsObj *map = (session ? session_storage : local_storage)->target;
    Buf b = {0};
    size_t len = 0, at = 0;
    if (!session && !local_cleared) { /* what others have there, and was not changed here */
        char *text = store_read(0, &len);
        const char *key, *value;
        int klen, vlen;
        while (text && store_entry(text, len, &at, &key, &klen, &value, &vlen))
            if (map_find(local_changed, v_str(str_new(key, klen))) < 0) store_put(&b, key, klen, value, vlen);
        free(text);
    }
    const Value *e = map->extra;
    for (int i = 0; i < map->extra_len; i++) {
        if (map_gone(map, i) || e[2 * i].t != V_STR || e[2 * i + 1].t != V_STR || (!session && !local_cleared && map_find(local_changed, e[2 * i]) < 0)) continue;
        store_put(&b, e[2 * i].u.s->s, e[2 * i].u.s->len, e[2 * i + 1].u.s->s, e[2 * i + 1].u.s->len);
    }
    if (session || storage_in_memory) {
        TabStore *t = tab_store(storage_name, session, b.len != 0);
        if (t) free(t->text), t->text = b.p, t->len = (size_t)b.len, b.p = NULL;
    } else {
        char path[200];
        storage_file(storage_name, path, sizeof(path));
        if (!b.len) file_delete(path);
        else {
            Buf whole = {0};
            buf_c(&whole, storage_name), buf_ch(&whole, '\n'), buf_add(&whole, b.p, b.len);
            mkdir(PLACES_FOLDER), mkdir(STORAGE_FOLDER);
            if (whole.p) file_put(path, whole.p, (size_t)whole.len);
            free(whole.p);
        }
    }
    free(b.p);
}

/* A moment after a change (at once: `now`). Much is written less often. */
static void storage_save(int now) {
    if (!storage_name[0] || !local_storage || !session_storage || js_oom || storage_epoch != stores_epoch) return;
    if (session_dirty && now) session_dirty = 0, store_save(1);
    if (local_dirty && (now || uptime_ms() - local_since > 1000 + storage_bytes[0] / 100)) {
        store_save(0);
        local_dirty = local_cleared = 0;
        map_clear(local_changed);
    }
}

/* An entry is new, other or gone (key undefined: all are gone). */
static void storage_changed(JsObj *st, Value key) {
    if (st == session_storage) { session_dirty = 1; return; }
    if (st != local_storage) return;
    if (key.t == V_UNDEF) local_cleared = 1, map_clear(local_changed);
    else map_put(local_changed, key, v_num(1));
    if (!local_dirty) local_dirty = 1, local_since = uptime_ms();
}

/* The tab ends: that of its page and of the frames in it. */
static void storages_save(void) {
    int back = realm_now;
    for (int i = 0; i < MAX_REALMS; i++) {
        if (!realm_list[i].used || realm_list[i].kind == REALM_WORKER || realm_list[i].job) continue;
        if (i != realm_now) realm_switch(i);
        storage_save(1);
    }
    if (realm_now != back) realm_switch(back);
}
