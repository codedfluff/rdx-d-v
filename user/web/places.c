/* web/places.c - bookmarks, the pages that were visited, what the address
   bar offers while one types, and the tabs that were open. Part of the
   browser.

   They are kept in /.browser, in lines of text:
     bookmarks     address, tab, title
     history       when (seconds since 1970), how often, address, title
     tabs-PID      the tabs of a running browser: address, title; the shown
                   one has a * before it. After a restart of the computer the
                   desktop starts "browser --tabs=FILE" with it.
     tabs          those of the browser closed last (Ctrl+Shift+T)
   Several browsers may run: whatever is changed is read again first. */

#pragma clang section bss="" data=""

#define PLACES_FOLDER home_path(".browser")
#define PLACES_PAGE "rdx:places"
#define VISITED_MAX 2000

typedef struct {
    char *url, *title;
    u64 when;
    int count;
} Place;

static Place *marks, *visited, *fresh; /* fresh: visits not in the file yet */
static int mark_count, visited_count, fresh_count;
static u64 fresh_since;

static void place_free(Place *p) {
    free(p->url);
    free(p->title);
}

static void places_free(Place **list, int *count) {
    for (int i = 0; i < *count; i++) place_free(&(*list)[i]);
    free(*list);
    *list = NULL;
    *count = 0;
}

static Place *place_add(Place **list, int *count, const char *url, const char *title) {
    if ((*count & 63) == 0) {
        Place *more = realloc(*list, (size_t)(*count + 64) * sizeof(Place));
        if (!more) return NULL;
        *list = more;
    }
    Place *p = &(*list)[*count];
    p->url = copy_of(url, (int)strlen(url));
    p->title = copy_of(title, (int)strlen(title));
    p->when = 0;
    p->count = 0;
    if (!p->url || !p->title) {
        place_free(p);
        return NULL;
    }
    for (char *t = p->title; *t; t++)
        if ((unsigned char)*t < ' ') *t = ' ';
    (*count)++;
    return p;
}

static int place_find(const Place *list, int count, const char *url) {
    for (int i = 0; i < count; i++)
        if (!strcmp(list[i].url, url)) return i;
    return -1;
}

static void place_remove(Place *list, int *count, int i) {
    place_free(&list[i]);
    (*count)--;
    memmove(&list[i], &list[i + 1], (size_t)(*count - i) * sizeof(Place));
}

/* Cut a line at its tabs; how many parts. */
static int parts_of(char *line, char **part, int most) {
    int n = 0;
    while (n < most) {
        part[n++] = line;
        line = strchr(line, '\t');
        if (!line) break;
        *line++ = 0;
    }
    return n;
}

static u64 number_of(const char *s) {
    u64 v = 0;
    for (; *s >= '0' && *s <= '9'; s++) v = v * 10 + (u64)(*s - '0');
    return v;
}

static void marks_read(void) {
    places_free(&marks, &mark_count);
    char *text = read_all(home_path(".browser/bookmarks"), NULL), *part[2];
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        if (parts_of(line, part, 2) == 2) place_add(&marks, &mark_count, part[0], part[1]);
        line = end ? end + 1 : NULL;
    }
    free(text);
}

static void visited_read(void) {
    places_free(&visited, &visited_count);
    char *text = read_all(home_path(".browser/history"), NULL), *part[4];
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        if (parts_of(line, part, 4) == 4) {
            Place *p = place_add(&visited, &visited_count, part[2], part[3]);
            if (p) p->when = number_of(part[0]), p->count = (int)number_of(part[1]);
        }
        line = end ? end + 1 : NULL;
    }
    free(text);
}

/* A file in its folder, written new and then put in place of the old one. */
static void place_write(const char *name, const char *text, size_t len) {
    char path[80], part[90];
    snprintf(path, sizeof(path), "%s/%s", PLACES_FOLDER, name);
    snprintf(part, sizeof(part), "%s.new", path);
    mkdir(PLACES_FOLDER);
    if (file_write(part, text, len) == 0) file_replace(part, path);
}

static void marks_write(void) {
    size_t room = 1, at = 0;
    for (int i = 0; i < mark_count; i++) room += strlen(marks[i].url) + strlen(marks[i].title) + 2;
    char *out = malloc(room);
    if (!out) return;
    for (int i = 0; i < mark_count; i++) at += (size_t)snprintf(out + at, room - at, "%s\t%s\n", marks[i].url, marks[i].title);
    place_write("bookmarks", out, at);
    free(out);
}

static void visited_write(void) {
    while (visited_count > VISITED_MAX) { /* the oldest go */
        int oldest = 0;
        for (int i = 1; i < visited_count; i++)
            if (visited[i].when < visited[oldest].when) oldest = i;
        place_remove(visited, &visited_count, oldest);
    }
    size_t room = 1, at = 0;
    for (int i = 0; i < visited_count; i++) room += strlen(visited[i].url) + strlen(visited[i].title) + 40;
    char *out = malloc(room);
    if (!out) return;
    for (int i = 0; i < visited_count; i++)
        at += (size_t)snprintf(out + at, room - at, "%llu\t%d\t%s\t%s\n", visited[i].when, visited[i].count, visited[i].url, visited[i].title);
    place_write("history", out, at);
    free(out);
}

/* One visit into the list in memory. */
static void visit_count(const Place *p) {
    int i = place_find(visited, visited_count, p->url);
    Place *v = i >= 0 ? &visited[i] : place_add(&visited, &visited_count, p->url, p->title);
    if (!v) return;
    v->count += p->count;
    if (p->when > v->when) v->when = p->when;
    if (p->title[0] && strcmp(p->title, v->title)) {
        char *title = copy_of(p->title, (int)strlen(p->title));
        if (title) free(v->title), v->title = title;
    }
}

/* Put the new visits into the file (every few seconds, and at the end). */
static void visits_save(int now) {
    if (!fresh_count || (!now && uptime_ms() - fresh_since < 3000)) return;
    visited_read(); /* (another browser may have added some) */
    for (int i = 0; i < fresh_count; i++) visit_count(&fresh[i]);
    visited_write();
    places_free(&fresh, &fresh_count);
}

/* The shown page is `url`: note it, once, and its title when that comes. */
static void visit_note(const char *url, const char *title, int failed) {
    static char last[URL_MAX];
    static char last_title[128];
    if (is_private || failed || (strncasecmp(url, "http://", 7) && strncasecmp(url, "https://", 8))) return;
    int again = !strcmp(url, last);
    if (again && !strcmp(title, last_title)) return;
    snprintf(last, sizeof(last), "%s", url);
    snprintf(last_title, sizeof(last_title), "%s", title);
    if (strchr(url, '\t') || strchr(url, '\n')) return;
    if (!fresh_count) fresh_since = uptime_ms();
    Place *p = place_add(&fresh, &fresh_count, url, title);
    if (!p) return;
    p->when = time_now();
    p->count = !again;
    visit_count(p);
}

/* Bookmark the page, or forget it. */
static void mark_toggle(const char *url, const char *title) {
    marks_read();
    int i = place_find(marks, mark_count, url);
    if (i >= 0) place_remove(marks, &mark_count, i);
    else place_add(&marks, &mark_count, url, title[0] ? title : url);
    marks_write();
}

/* ---- what the address bar offers ---- */

#define OFFER_MAX 8
static struct { char url[URL_MAX], title[128]; int marked; } offer[OFFER_MAX];
static int offer_count, offer_pick = -1;

/* The part of an address a person would type. */
static const char *bare(const char *url) {
    const char *s = strstr(url, "://");
    s = s ? s + 3 : url;
    return strncasecmp(s, "www.", 4) ? s : s + 4;
}

static int has_words(const char *s, const char *words) {
    char low[1200];
    size_t n = 0;
    for (; s[n] && n < sizeof(low) - 1; n++) low[n] = (char)tolower((unsigned char)s[n]);
    low[n] = 0;
    while (*words) { /* each of them somewhere */
        char one[80];
        size_t k = 0;
        while (*words == ' ') words++;
        while (*words && *words != ' ') {
            if (k < sizeof(one) - 1) one[k++] = (char)tolower((unsigned char)*words);
            words++;
        }
        one[k] = 0;
        if (k && !strstr(low, one)) return 0;
    }
    return 1;
}

static i64 offer_worth(const Place *p, int marked, const char *typed) {
    const char *t = bare(typed);
    size_t n = strlen(t);
    char both[1200];
    snprintf(both, sizeof(both), "%s %s", p->url, p->title);
    if (!has_words(both, typed)) return 0;
    i64 days = p->when ? ((i64)time_now() - (i64)p->when) / 86400 : 365;
    i64 worth = 1 + (p->count > 50 ? 50 : p->count) * 4 + (days < 60 ? 60 - days : 0) + (marked ? 100 : 0);
    if (n && !strncasecmp(bare(p->url), t, n)) worth += 1000; /* it begins so */
    if (strlen(bare(p->url)) < 40) worth += 10;
    return worth;
}

static void offers_find(const char *typed) {
    i64 worth[OFFER_MAX];
    offer_count = 0;
    offer_pick = -1;
    for (int pass = 0; pass < 2; pass++) {
        const Place *list = pass ? visited : marks;
        int count = pass ? visited_count : mark_count;
        for (int i = 0; i < count; i++) {
            if (pass && place_find(marks, mark_count, list[i].url) >= 0) continue;
            i64 w = offer_worth(&list[i], !pass, typed);
            int at = offer_count;
            while (at > 0 && worth[at - 1] < w) at--;
            if (!w || at >= OFFER_MAX) continue;
            int last = offer_count < OFFER_MAX ? offer_count++ : OFFER_MAX - 1;
            memmove(&offer[at + 1], &offer[at], (size_t)(last - at) * sizeof(offer[0]));
            memmove(&worth[at + 1], &worth[at], (size_t)(last - at) * sizeof(worth[0]));
            worth[at] = w;
            snprintf(offer[at].url, sizeof(offer[0].url), "%s", list[i].url);
            snprintf(offer[at].title, sizeof(offer[0].title), "%s", list[i].title);
            offer[at].marked = !pass;
        }
    }
}

/* ---- the page with all of them ---- */

typedef struct { char *s; size_t len, room; } PlacesText;

static void put_plain(PlacesText *t, const char *s) {
    size_t n = strlen(s);
    if (t->len + n + 1 > t->room) {
        size_t room = (t->len + n) * 2 + 4096;
        char *more = realloc(t->s, room);
        if (!more) return;
        t->s = more;
        t->room = room;
    }
    memcpy(t->s + t->len, s, n + 1);
    t->len += n;
}

static void put_safe(PlacesText *t, const char *s) { /* (a title or an address may hold anything) */
    char part[8] = "";
    for (; *s; s++) {
        if (*s == '<') put_plain(t, "&lt;");
        else if (*s == '&') put_plain(t, "&amp;");
        else if (*s == '"') put_plain(t, "&quot;");
        else if (*s == '\'') put_plain(t, "&#39;");
        else part[0] = *s, part[1] = 0, put_plain(t, part);
    }
}

static void put_place(PlacesText *t, const Place *p, const char *what, const char *when) {
    put_plain(t, "<div class=p>");
    if (when) put_plain(t, "<span class=w>"), put_plain(t, when), put_plain(t, "</span>");
    put_plain(t, "<a class=x title='Forget it' href='rdx-forget:");
    put_plain(t, what);
    put_safe(t, p->url);
    put_plain(t, "'>&times;</a><a href='");
    put_safe(t, p->url);
    put_plain(t, "'>");
    put_safe(t, p->title[0] ? p->title : p->url);
    put_plain(t, "</a> <span class=u>");
    char shown[90];
    snprintf(shown, sizeof(shown), "%s", bare(p->url));
    if (strlen(bare(p->url)) >= sizeof(shown)) strcpy(shown + sizeof(shown) - 4, "...");
    put_safe(t, shown);
    put_plain(t, "</span></div>");
}

static void put_clearing(PlacesText *t); /* (sites.c) */
static void forget_kept(void);

/* As HTML (malloc'd). */
static char *places_page(void) {
    PlacesText t = {0};
    visits_save(1);
    marks_read();
    visited_read();
    put_plain(&t, "<!DOCTYPE html><html><head><title>Bookmarks and history</title><style>"
                  "body{font-family:sans-serif;margin:20px 28px;font-size:14px}h1{font-size:22px;margin:0 0 12px}h2{font-size:16px;margin:22px 0 6px;border-bottom:1px solid #d3dce7;padding-bottom:4px}"
                  "h3{font-size:14px;margin:14px 0 4px}.p{padding:3px 0}.u{color:#6a7287;font-size:12px}.w{color:#6a7287;display:inline-block;width:48px}"
                  ".x{color:#a33;text-decoration:none;padding:0 8px}a{color:#1d5fa8;text-decoration:none}input{width:300px;padding:4px}"
                  "@media (prefers-color-scheme:dark){body{background:#1f2328;color:#e3e8ee}a{color:#7db8ff}h2{border-color:#3a424d}.x{color:#e08a80}}"
                  "</style></head><body><h1>Bookmarks and history</h1><p><input id=q placeholder='Look for...'></p><h2>Bookmarks</h2>");
    if (!mark_count) put_plain(&t, "<p class=u>None yet. The star in the address bar, or Ctrl+D, keeps a page here.</p>");
    for (int i = 0; i < mark_count; i++) put_place(&t, &marks[i], "bookmark:", NULL);
    put_clearing(&t);
    put_plain(&t, "<h2>Pages visited</h2>");
    if (!visited_count) put_plain(&t, "<p class=u>None.</p>");
    else put_plain(&t, "<p><a href='rdx-forget:all:'>Forget all of them</a> <span class=u>and what was kept of them on the disk</span></p>");
    int zone = time_zone_minutes(), left = visited_count;
    i64 day = -1;
    /* The newest first, a heading for each day; no more than 500. */
    char *done = calloc(1, (size_t)visited_count + 1);
    for (int n = 0; done && left && n < 500; n++, left--) {
        int next = -1;
        for (int i = 0; i < visited_count; i++)
            if (!done[i] && (next < 0 || visited[i].when > visited[next].when)) next = i;
        done[next] = 1;
        i64 here = (i64)visited[next].when + zone * 60;
        char when[20];
        format_time((u64)here, when);
        if (here / 86400 != day) {
            i64 today = ((i64)time_now() + zone * 60) / 86400;
            day = here / 86400;
            when[10] = 0;
            put_plain(&t, "<h3>");
            put_plain(&t, day == today ? "Today" : day == today - 1 ? "Yesterday" : when);
            put_plain(&t, "</h3>");
            when[10] = ' ';
        }
        when[16] = 0;
        put_place(&t, &visited[next], "visit:", when + 11);
    }
    free(done);
    put_plain(&t, "<script>var q=document.getElementById('q'),all=document.querySelectorAll('.p');q.addEventListener('input',function(){var w=q.value.toLowerCase();"
                  "for(var i=0;i<all.length;i++)all[i].style.display=all[i].textContent.toLowerCase().indexOf(w)<0?'none':'';});</script></body></html>");
    return t.s;
}

/* A click on one of its crosses (the address after "rdx-forget:"). */
static void places_forget(const char *what) {
    visits_save(1);
    if (!strncmp(what, "kept:", 5) || !strncmp(what, "everything:", 11)) forget_kept();
    if (!strncmp(what, "kept:", 5)) return;
    if (!strncmp(what, "bookmark:", 9)) {
        marks_read();
        int i = place_find(marks, mark_count, what + 9);
        if (i >= 0) place_remove(marks, &mark_count, i);
        marks_write();
    } else {
        visited_read();
        int i = !strncmp(what, "visit:", 6) ? place_find(visited, visited_count, what + 6) : -1;
        if (i >= 0) {
            cache_forget(what + 6);
            place_remove(visited, &visited_count, i);
        } else if (!strncmp(what, "all:", 4) || !strncmp(what, "everything:", 11)) {
            places_free(&visited, &visited_count);
            cache_forget(NULL);
        }
        visited_write();
    }
}
