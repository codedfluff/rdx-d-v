/* web/sites.c - what a site may do here, what it keeps, and forgetting it.
   Part of the browser.

   ~/.browser/sites has a line for each site that is not as usual:
   "SCRIPTS PICTURES COOKIES example.com", each a number (0: as usual).
   It goes for all of a site's hosts (www.example.com, shop.example.com).
   The page rdx:site/HOST shows and changes them. */

#pragma clang section bss="" data=""

#define SITES_MAX 300
#define SITE_PAGE "rdx:site/"
static struct { unsigned char says[SITE_THINGS]; char site[100]; } sites[SITES_MAX];
static int sites_n = -1;

static void sites_path(char *path, size_t max) { snprintf(path, max, "%s/sites", PLACES_FOLDER); }

/* (Read once for each page: another tab may have changed it.) */
static void sites_read(void) {
    char path[200], *text;
    sites_path(path, sizeof(path));
    mutex_lock(&fetch_lock); /* (the threads that fetch ask, too) */
    int n = 0;
    text = read_all(path, NULL);
    for (char *line = text, *next; line && *line && n < SITES_MAX; line = next) {
        if ((next = strchr(line, '\n'))) *next++ = 0;
        if (strlen(line) < 7 || line[1] != ' ' || line[3] != ' ' || line[5] != ' ') continue;
        for (int k = 0; k < SITE_THINGS; k++) sites[n].says[k] = line[2 * k] >= '0' && line[2 * k] <= '2' ? (unsigned char)(line[2 * k] - '0') : 0;
        snprintf(sites[n++].site, sizeof(sites[0].site), "%s", line + 6);
    }
    sites_n = n;
    mutex_unlock(&fetch_lock);
    free(text);
}

static int site_find(const char *host) {
    const char *site = site_of(host);
    for (int i = 0; i < sites_n; i++) if (!strcmp(sites[i].site, site)) return i;
    return -1;
}

static int site_says(const char *host, int what) {
    int i = site_find(host);
    return i >= 0 ? sites[i].says[what] : 0;
}

static int site_says_url(const char *url, int what) {
    char host[256], path[8];
    int https;
    if (strncasecmp(url, "http", 4) || !url_host_path(url, &https, host, sizeof(host), path, sizeof(path))) return 0;
    return site_says(host, what);
}

static void site_set(const char *host, int what, int says) {
    sites_read();
    mutex_lock(&fetch_lock);
    int i = site_find(host);
    if (i < 0) {
        if (sites_n == SITES_MAX) memmove(sites, sites + 1, sizeof(sites[0]) * (size_t)--sites_n);
        memset(&sites[i = sites_n++], 0, sizeof(sites[0]));
        snprintf(sites[i].site, sizeof(sites[0].site), "%s", site_of(host));
    }
    sites[i].says[what] = (unsigned char)says;
    if (!sites[i].says[0] && !sites[i].says[1] && !sites[i].says[2]) sites[i] = sites[--sites_n];
    PlacesText t = {0};
    put_plain(&t, "");
    for (int k = 0; k < sites_n; k++) {
        char line[120];
        snprintf(line, sizeof(line), "%d %d %d %s\n", sites[k].says[0], sites[k].says[1], sites[k].says[2], sites[k].site);
        put_plain(&t, line);
    }
    mutex_unlock(&fetch_lock);
    if (t.s) place_write("sites", t.s, t.len);
    free(t.s);
}

/* ---- what is kept ---- */

/* Does this name of a store ("https://a.example.com in other.com") belong to the site (NULL: any)? */
static int store_of(const char *name, const char *site) {
    char host[256], path[8];
    int https;
    if (!site) return 1;
    if (strncmp(name, "http", 4) || !url_host_path(name, &https, host, sizeof(host), path, sizeof(path))) return 0;
    char *in = strchr(host, ' ');
    if (in) *in = 0;
    return !strcmp(site_of(host), site);
}

/* What is kept in local storage by a site (NULL: by all), in bytes; and that goes, if `forget`. */
static u64 stores_look(const char *site, int forget) {
    int count = 0;
    u64 all = 0;
    char **names = folder_names(STORAGE_FOLDER, &count);
    for (int i = 0; names && i < count; i++) {
        char path[400], first[700];
        i64 size = 0;
        snprintf(path, sizeof(path), "%s/%s", STORAGE_FOLDER, names[i]);
        i64 got = file_read(path, first, sizeof(first) - 1);
        first[got > 0 ? got : 0] = 0;
        first[strcspn(first, "\n")] = 0;
        if (store_of(first, site) && file_stat(path, &size, NULL) == 0) {
            all += (u64)size;
            if (forget) file_delete(path);
        }
        free(names[i]);
    }
    free(names);
    for (TabStore *t = tab_stores; t; t = t->next)
        if (store_of(t->name + 1, site)) {
            all += t->len;
            if (forget) free(t->text), t->text = NULL, t->len = 0;
        }
    if (forget) stores_epoch++; /* (what the pages here still have in memory is not written again) */
    return all;
}

static int cookies_look(const char *site, int forget) {
    int n = 0;
    mutex_lock(&fetch_lock);
    jar_lock();
    cookies_load();
    for (int i = cookie_count - 1; i >= 0; i--) {
        if (site && strcmp(site_of(cookies[i].domain), site)) continue;
        n++;
        if (forget) {
            cookies_dirty = 1;
            cookie_remove(i);
        }
    }
    if (forget) jar_out();
    jar_unlock();
    if (forget) cookies_save();
    mutex_unlock(&fetch_lock);
    return n;
}

static void put_size(PlacesText *t, u64 bytes) {
    char s[40];
    if (bytes < 1024) snprintf(s, sizeof(s), "%d bytes", (int)bytes);
    else if (bytes < (1 << 20)) snprintf(s, sizeof(s), "%d KB", (int)(bytes >> 10));
    else snprintf(s, sizeof(s), "%d MB", (int)(bytes >> 20));
    put_plain(t, s);
}

/* ---- the page about a site ---- */

static void put_choice(PlacesText *t, const char *name, const char *key, const char *const *what, int count, int now) {
    char s[80];
    put_plain(t, "<tr><th>"), put_plain(t, name), put_plain(t, "</th><td>");
    for (int i = 0; i < count; i++) {
        snprintf(s, sizeof(s), "<a class='c%s' href='rdx-site:%s%d'>", i == now ? " on" : "", key, i);
        put_plain(t, s), put_plain(t, what[i]), put_plain(t, "</a>");
    }
    put_plain(t, "</td></tr>");
}

static char *site_page(const char *host) {
    static const char *const RUN[] = {"Run", "Do not run"}, *const LOAD[] = {"Load", "Do not load"}, *const KEEP[] = {"Keep", "Only until the browser closes", "None"};
    PlacesText t = {0};
    char s[80];
    sites_read();
    const char *site = site_of(host);
    put_plain(&t, "<!DOCTYPE html><html><head><title>Settings for ");
    put_safe(&t, site);
    put_plain(&t, "</title><style>body{font-family:sans-serif;margin:20px 28px;font-size:14px}h1{font-size:22px;margin:0 0 4px}h2{font-size:16px;margin:24px 0 8px}"
                  ".u{color:#6a7287;font-size:12px}th{text-align:left;font-weight:normal;padding:8px 24px 8px 0}a{color:#1d5fa8;text-decoration:none}"
                  ".c{display:inline-block;padding:5px 12px;border:1px solid #b8c4d3;border-radius:4px;margin-right:6px;color:#1b2a3d;background:#fff}.on{background:#1d5fa8;border-color:#1d5fa8;color:#fff}"
                  "@media (prefers-color-scheme:dark){body{background:#1f2328;color:#e3e8ee}a{color:#7db8ff}.c{background:#2b3138;border-color:#4a5562;color:#e3e8ee}.on{background:#2f6fb8;border-color:#2f6fb8}}"
                  "</style></head><body><h1>");
    put_safe(&t, site);
    put_plain(&t, "</h1><p class=u>What this site may do in the browser. It takes effect when its pages are loaded again.</p><table>");
    put_choice(&t, "Scripts", "s", RUN, 2, site_says(host, SITE_SCRIPTS));
    put_choice(&t, "Pictures", "p", LOAD, 2, site_says(host, SITE_PICTURES));
    put_choice(&t, "Cookies and storage", "c", KEEP, 3, site_says(host, SITE_COOKIES));
    put_plain(&t, "</table><h2>What it keeps here</h2><p>");
    int n = cookies_look(site, 0);
    snprintf(s, sizeof(s), "%d cookie%s, ", n, n == 1 ? "" : "s");
    put_plain(&t, s);
    u64 bytes = stores_look(site, 0);
    put_size(&t, bytes);
    put_plain(&t, " of storage</p>");
    if (n || bytes) put_plain(&t, "<p><a class=c href='rdx-site:forget'>Forget it</a> <span class=u>You may have to sign in there again.</span></p>");
    put_plain(&t, "<h2>All sites</h2><p><a href='rdx:places'>Bookmarks, history, and clearing what the browser keeps</a></p></body></html>");
    return t.s;
}

/* A click on that page (what comes after "rdx-site:"). */
static void site_do(const char *host, const char *what) {
    if (!strcmp(what, "forget")) cookies_look(site_of(host), 1), stores_look(site_of(host), 1);
    else if (what[0] && what[1] >= '0' && what[1] <= '2') site_set(host, what[0] == 's' ? SITE_SCRIPTS : what[0] == 'p' ? SITE_PICTURES : SITE_COOKIES, what[1] - '0');
    if (what[0] == 'c' && what[1] == '2') cookies_look(site_of(host), 1), stores_look(site_of(host), 1);
}

/* For the page of bookmarks and history: how much there is, and what clears it. */
static void put_clearing(PlacesText *t) {
    char s[60];
    int n = cookies_look(NULL, 0);
    put_plain(t, "<h2>What the browser keeps</h2><p>");
    snprintf(s, sizeof(s), "%d cookie%s, ", n, n == 1 ? "" : "s");
    put_plain(t, s), put_size(t, stores_look(NULL, 0)), put_plain(t, " of storage: <a href='rdx-forget:kept:'>forget</a> <span class=u>(you will be signed out everywhere)</span></p>");
    if (sites_n > 0) {
        put_plain(t, "<p>Sites with settings of their own: ");
        for (int i = 0; i < sites_n; i++) put_plain(t, i ? ", <a href='rdx:site/" : "<a href='rdx:site/"), put_safe(t, sites[i].site), put_plain(t, "'>"), put_safe(t, sites[i].site), put_plain(t, "</a>");
        put_plain(t, "</p>");
    }
    put_plain(t, "<p><a href='rdx-forget:everything:'>Forget all of it</a> <span class=u>pages visited, copies of them, cookies and storage; bookmarks stay</span></p>");
}

static void forget_kept(void) { cookies_look(NULL, 1), stores_look(NULL, 1); }
