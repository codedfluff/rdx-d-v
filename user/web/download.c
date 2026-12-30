/* web/download.c - files saved from the web (part of browser.c). Each is
   fetched by a thread of its own while the person goes on browsing, and put
   in /Downloads; a strip at the bottom of the window shows them. */

#define DOWNLOADS home_path("Downloads")
#define DOWNLOADS_MAX 8
#define SHELF 46

enum { DOWNLOAD_RUNNING = 1, DOWNLOAD_ARRIVED, DOWNLOAD_DONE, DOWNLOAD_FAILED };

typedef struct {
    volatile int state;
    int tid;
    char url[2048], from[URL_MAX];
    char name[120];  /* the page's own idea of it, then the file's */
    char path[256];  /* where it is, once done */
    volatile i64 got, whole; /* bytes; whole is 0 until known */
    Fetched f;
    char error[400];
} Download;

static Download *downloads[DOWNLOADS_MAX]; /* the newest first */
static int download_count;
static int shelf_h; /* SHELF while the strip is there */

/* A name that is safe for a file, from an address or what the site says. */
static void file_name_from(const char *text, size_t n, char *out, size_t max) {
    size_t at = 0;
    for (size_t i = 0; i < n && at + 1 < max; i++) {
        int ch = (unsigned char)text[i];
        if (ch == '%' && i + 2 < n && hex_digit(text[i + 1]) >= 0 && hex_digit(text[i + 2]) >= 0) {
            ch = hex_digit(text[i + 1]) * 16 + hex_digit(text[i + 2]);
            i += 2;
        }
        if (ch < 32 || ch == 127 || strchr("/\\:*?\"<>|", ch)) ch = '_';
        out[at++] = (char)ch;
    }
    out[at] = 0;
    at = whole_letters(out);
    while (at && (out[at - 1] == ' ' || out[at - 1] == '.')) at--;
    out[at] = 0;
    if (out[0] == '.') out[0] = '_'; /* (no hidden files, and no "..") */
}

/* The name for what came from `url`: the site's, else the page's, else the
   address's last part. */
static void download_name(const char *url, const char *disposition, const char *hint, char *out, size_t max) {
    out[0] = 0;
    const char *said = NULL;
    for (const char *p = disposition; *p; p++) {
        if (strncasecmp(p, "filename", 8)) continue;
        const char *v = p + 8;
        int coded = *v == '*';
        if (coded) v++;
        while (*v == ' ') v++;
        if (*v != '=') continue;
        v++;
        while (*v == ' ') v++;
        if (coded && strstr(v, "''")) v = strstr(v, "''") + 2;
        if (!said || coded) said = v;
        p = v - 1;
        if (!*v) break;
    }
    if (said) {
        int quoted = *said == '"';
        if (quoted) said++;
        file_name_from(said, strcspn(said, quoted ? "\"" : ";"), out, max);
    }
    if (!out[0] && hint) file_name_from(hint, strlen(hint), out, max);
    if (!out[0] && !strncasecmp(url, "http", 4)) {
        const char *p = strstr(url, "://");
        p = p ? p + 3 : url;
        size_t n = strcspn(p, "?#");
        size_t start = n;
        while (start && p[start - 1] != '/') start--;
        if (start) file_name_from(p + start, n - start, out, max);
    }
    if (!out[0]) strcpy(out, "download");
}

/* Put what came in the folder, under a name nothing has yet. */
static void download_store(Download *d, const char *body, size_t len) {
    char name[sizeof(d->name)];
    download_name(d->url, d->f.disposition, d->name[0] ? d->name : NULL, name, sizeof(name));
    mkdir(DOWNLOADS);
    snprintf(d->path, sizeof(d->path), "%s/%s", DOWNLOADS, name);
    path_make_free(d->path);
    snprintf(d->name, sizeof(d->name), "%s", path_name(d->path));
    d->got = (i64)len;
    if (file_write(d->path, body, len) != 0) {
        snprintf(d->error, sizeof(d->error), "%s", last_error());
        d->state = DOWNLOAD_FAILED;
    } else {
        d->state = DOWNLOAD_DONE;
    }
}

static Download *download_new(const char *url, const char *name) {
    Download *d = malloc(sizeof(Download));
    if (!d) return NULL;
    memset(d, 0, sizeof(*d));
    if (download_count == DOWNLOADS_MAX) { /* full: the oldest that is over goes */
        int i = DOWNLOADS_MAX - 1;
        while (i >= 0 && downloads[i]->state < DOWNLOAD_DONE) i--;
        if (i < 0) {
            free(d);
            return NULL;
        }
        free(downloads[i]);
        for (; i < download_count - 1; i++) downloads[i] = downloads[i + 1];
        download_count--;
    }
    strncpy(d->url, url, sizeof(d->url) - 1);
    strncpy(d->from, current_url, sizeof(d->from) - 1);
    if (name) file_name_from(name, strlen(name), d->name, sizeof(d->name));
    d->tid = -1;
    memmove(downloads + 1, downloads, sizeof(downloads[0]) * (size_t)download_count);
    downloads[0] = d;
    download_count++;
    shelf_h = SHELF;
    return d;
}

static void download_thread(void *arg) {
    Download *d = arg;
    Request rq;
    memset(&rq, 0, sizeof(rq));
    rq.navigation = 1;
    rq.from = d->from;
    rq.url_max = sizeof(d->url);
    rq.got = &d->got;
    rq.whole = &d->whole;
    int bad = fetch_request(d->url, &rq, &d->f, d->error) != 0;
    if (!bad && d->f.status >= 400) {
        snprintf(d->error, sizeof(d->error), "the site answers: error %d", d->f.status);
        free(d->f.body);
        d->f.body = NULL;
        bad = 1;
    }
    d->state = bad ? DOWNLOAD_FAILED : DOWNLOAD_ARRIVED; /* (the main thread stores it) */
    thread_exit();
}

/* Fetch `url` into a file, behind what the person is doing. */
static void download_start(const char *url, const char *name) {
    Download *d = download_new(url, name);
    if (!d) return;
    if (!d->name[0]) download_name(url, "", NULL, d->name, sizeof(d->name));
    char *hash = strchr(d->url, '#');
    if (hash) *hash = 0;
    if (!name) { /* (only for showing until the site has named it) */
        d->f.disposition[0] = 0;
    }
    d->state = DOWNLOAD_RUNNING;
    tls_prepare();
    d->tid = thread_create(download_thread, d);
    if (d->tid < 0) {
        strcpy(d->error, "too much is going on at once");
        d->state = DOWNLOAD_FAILED;
    }
}

/* A page turned out to be a file: keep it. */
static Download *download_keep(const char *url, const Fetched *f) {
    Download *d = download_new(url, NULL);
    if (!d) return NULL;
    strcpy(d->f.disposition, f->disposition);
    download_store(d, f->body, f->len);
    return d;
}

/* The same for something the page made itself: at once, as it is often
   thrown away right after (URL.revokeObjectURL). */
static void download_made(const char *url, const char *name) {
    Download *d = download_new(url, name);
    if (!d) return;
    Request rq;
    memset(&rq, 0, sizeof(rq));
    if (fetch_request(d->url, &rq, &d->f, d->error) != 0) {
        d->state = DOWNLOAD_FAILED;
        return;
    }
    download_store(d, d->f.body, d->f.len);
    free(d->f.body);
    d->f.body = NULL;
}

/* Is this address a file to save rather than a page to look at? */
static int download_wanted(const char *url) {
    static const char *KINDS[] = {".zip", ".gz", ".tgz", ".xz", ".bz2", ".7z", ".rar", ".tar", ".iso", ".img", ".exe", ".msi", ".dmg", ".deb", ".rpm",
                                  ".apk", ".pdf", ".doc", ".docx", ".xls", ".xlsx", ".ppt", ".pptx", ".epub", ".wav", ".flac", ".bin", ".jar", ".ttf", ".otf"};
    if (strncasecmp(url, "http", 4)) return 0;
    const char *p = strstr(url, "://");
    if (!p || !strchr(p + 3, '/')) return 0;
    size_t n = strcspn(url, "?#");
    for (int i = 0; i < (int)(sizeof(KINDS) / sizeof(KINDS[0])); i++) {
        size_t k = strlen(KINDS[i]);
        if (n > k && !strncasecmp(url + n - k, KINDS[i], k)) return 1;
    }
    return 0;
}

static int downloads_running(void) {
    int n = 0;
    for (int i = 0; i < download_count; i++) n += downloads[i]->state == DOWNLOAD_RUNNING || downloads[i]->state == DOWNLOAD_ARRIVED;
    return n;
}

/* Store what has arrived. 1 if the strip has something new to show. */
static int downloads_look(gui_window *window) {
    static int were_running;
    static u64 last;
    int news = 0;
    i64 got = 0, whole = 0;
    for (int i = 0; i < download_count; i++) {
        Download *d = downloads[i];
        if (d->tid >= 0 && d->state != DOWNLOAD_RUNNING) {
            thread_join(d->tid);
            d->tid = -1;
            if (d->state == DOWNLOAD_ARRIVED) {
                download_store(d, d->f.body, d->f.len);
                free(d->f.body);
                d->f.body = NULL;
            }
            news = 1;
        }
        if (d->state == DOWNLOAD_RUNNING) {
            got += d->got;
            whole += d->whole > d->got ? d->whole : d->got;
        }
    }
    int running = downloads_running();
    if (running && uptime_ms() - last >= 200) {
        last = uptime_ms();
        gui_progress(window, whole ? (int)(got * 100 / whole) : 0);
        news = 1;
    }
    if (were_running && !running) gui_progress(window, -1);
    were_running = running;
    return news;
}

/* ---- the strip ---- */

static void size_words(i64 bytes, char *out, size_t max) {
    if (bytes < 1024) snprintf(out, max, "%d bytes", (int)bytes);
    else if (bytes < 1024 * 1024) snprintf(out, max, "%d KB", (int)(bytes / 1024));
    else snprintf(out, max, "%d.%d MB", (int)(bytes / 1048576), (int)(bytes % 1048576 * 10 / 1048576));
}

#define CARD_W 220
static int shelf_cards(int width) {
    int fit = (width - 130) / (CARD_W + 8);
    return download_count < fit ? download_count : fit < 1 ? 1 : fit;
}

/* What is at x in the strip: a card's number, 100 the folder, 101 the
   cross, or -1. */
static int shelf_at(int x, int width) {
    if (x >= width - 34) return 101;
    if (x >= width - 116) return 100;
    int i = (x - 8) / (CARD_W + 8);
    return x >= 8 && i < shelf_cards(width) && (x - 8) % (CARD_W + 8) < CARD_W ? i : -1;
}

static void shelf_draw(canvas *c, int y, int width, int hot_at) {
    ui_surface(c, 0, y, width, SHELF, 0, 0xF7FAFD, 0xE6EEF6);
    ui_surface(c, 0, y, width, 1, 0, 0xB4C5D8, 0xB4C5D8);
    for (int i = 0; i < shelf_cards(width); i++) {
        Download *d = downloads[i];
        int x = 8 + i * (CARD_W + 8), top = y + 5;
        char size[32], line[440];
        ui_surface(c, x, top, CARD_W, SHELF - 10, 4, i == hot_at ? 0xEAF6FD : 0xFFFFFF, i == hot_at ? 0xCDE8F8 : 0xF3F6FA);
        ui_edge(c, x, top, CARD_W, SHELF - 10, 4, i == hot_at ? 0x3C7FB1 : 0xB9C6D5);
        ui_icon(c, x + 6, top + 6, 24, d->state == DOWNLOAD_FAILED ? ICON_WARNING : ui_icon_for_file(d->name, 0));
        ui_text_fit(c, x + 36, top + 3, CARD_W - 44, d->name, UI_SIZE, 0, UI_INK);
        size_words(d->got, size, sizeof(size));
        if (d->state == DOWNLOAD_FAILED) snprintf(line, sizeof(line), "Failed: %s", d->error);
        else if (d->state == DOWNLOAD_DONE) snprintf(line, sizeof(line), "%s - click to open", size);
        else if (d->whole > 0) snprintf(line, sizeof(line), "%d%%  (%s)", (int)(d->got * 100 / d->whole), size);
        else snprintf(line, sizeof(line), "%s so far", size);
        ui_text_fit(c, x + 36, top + 18, CARD_W - 44, line, 11, 0, d->state == DOWNLOAD_FAILED ? ui_theme(0xB03A2E) : UI_FAINT);
        if (d->state == DOWNLOAD_RUNNING && d->whole > 0) ui_meter(c, x + 120, top + 21, CARD_W - 130, 8, (u64)d->got, (u64)d->whole, ui_theme(0x3FA45B));
    }
    ui_button(c, width - 116, y + 10, 78, 26, "Downloads", hot_at == 100 ? UI_LIT : 0);
    ui_text(c, width - 24, y + 14, "\xC3\x97", 16, 0, hot_at == 101 ? ui_theme(0xC0392B) : UI_FAINT);
}

/* A click on it. 1 if the strip is to go. */
static int shelf_click(int x, int width) {
    int on = shelf_at(x, width);
    if (on == 101) {
        int kept = 0;
        for (int i = 0; i < download_count; i++) {
            if (downloads[i]->state >= DOWNLOAD_DONE) free(downloads[i]);
            else downloads[kept++] = downloads[i];
        }
        download_count = kept;
        shelf_h = 0;
        return 1;
    }
    if (on == 100) gui_launch("files ~/Downloads");
    else if (on >= 0 && downloads[on]->state == DOWNLOAD_DONE) gui_open(downloads[on]->path);
    return 0;
}
