/* web/video.c - <video> and <audio>. Part of the browser.

   The playing itself is done by media/player.c on threads of its own. Here
   is what connects it to a page: files read from the network a piece at a
   time, the picture in the page, the controls, and the functions that
   prelude_media.js builds HTMLMediaElement and MediaSource from. */

#pragma clang section bss="" data=""

/* ---------------------------------------------------------------- a file, piece by piece */

#define PIECE (512 << 10)
#define PIECES_KEPT 48
#define PIECES_AHEAD 8

typedef struct MediaFile {
    char url[2048], from[URL_MAX];
    mutex_t lock;
    long long size;           /* 0: not known yet */
    char **piece;             /* [size / PIECE], NULL: not here */
    int pieces, here;
    char *whole;              /* (a server that only sends all of it) */
    size_t whole_len;
    int missing;              /* a piece somebody waits for; -1: none */
    int last;                 /* the one read last */
    int failed;
    volatile int quit, done;
    int tid;
    struct MediaFile *next;
} MediaFile;

static MediaFile *old_files;  /* closed: to be freed once their thread has ended */

/* bytes [from, to] of the file: 0, or -1 */
static int media_fetch(MediaFile *m, int number) {
    char headers[128], error[400];
    long long from = (long long)number * PIECE, to = from + PIECE - 1;
    snprintf(headers, sizeof(headers), "Range: bytes=%lld-%lld\r\n", from, to);
    Request rq;
    memset(&rq, 0, sizeof(rq));
    rq.headers = headers;
    rq.from = m->from;
    rq.script = 1;
    rq.cookies_everywhere = 1;
    rq.url_max = sizeof(m->url);
    Fetched f;
    if (fetch_request(m->url, &rq, &f, error) != 0) return -1;
    int bad = 0;
    mutex_lock(&m->lock);
    if (f.status == 206) {
        if (!m->size) {
            const char *h = f.head;
            while (h && strncasecmp(h, "content-range:", 14)) h = strchr(h, '\n') ? strchr(h, '\n') + 1 : NULL;
            const char *slash = h ? strchr(h, '/') : NULL;
            long long size = 0;
            while (slash && slash[1] >= '0' && slash[1] <= '9' && size < 1ll << 44) size = size * 10 + (*++slash - '0');
            if (!size) size = from + (long long)f.len;
            m->pieces = (int)((size + PIECE - 1) / PIECE);
            m->piece = malloc(sizeof(char *) * (size_t)m->pieces);
            if (m->piece) {
                memset(m->piece, 0, sizeof(char *) * (size_t)m->pieces);
                m->size = size;
            } else {
                bad = 1;
            }
        }
        long long want = m->size - from < PIECE ? m->size - from : PIECE;
        if (!bad && number < m->pieces && (long long)f.len >= want && !m->piece[number]) {
            m->piece[number] = f.body;
            m->here++;
            f.body = NULL;
        } else {
            bad = 1;
        }
    } else if (f.status == 200 && !m->size) {
        m->whole = f.body;
        m->whole_len = f.len;
        m->size = (long long)f.len;
        f.body = NULL;
    } else {
        bad = 1;
    }
    mutex_unlock(&m->lock);
    free(f.body);
    free(f.head);
    return bad ? -1 : 0;
}

static void media_loader(void *arg) { /* a thread: gets the pieces, some ahead of where it plays */
    MediaFile *m = arg;
    int errors = 0;
    while (!m->quit) {
        int want = -1;
        mutex_lock(&m->lock);
        if (m->whole) {
            mutex_unlock(&m->lock);
            break;
        }
        if (!m->size) {
            want = 0;
        } else {
            if (m->missing >= 0 && m->missing < m->pieces && !m->piece[m->missing]) want = m->missing;
            else m->missing = -1;
            for (int i = m->last; want < 0 && i < m->pieces && i <= m->last + PIECES_AHEAD; i++)
                if (!m->piece[i]) want = i;
            while (m->here > PIECES_KEPT) { /* the one furthest away goes */
                int far = -1, away = 0;
                for (int i = 0; i < m->pieces; i++) {
                    int d = i < m->last ? (m->last - i) * 2 : i - m->last;
                    if (m->piece[i] && d > away) far = i, away = d;
                }
                if (far < 0) break;
                free(m->piece[far]);
                m->piece[far] = NULL;
                m->here--;
            }
        }
        mutex_unlock(&m->lock);
        if (want < 0) {
            sleep_ms(10);
            continue;
        }
        if (media_fetch(m, want) == 0) {
            errors = 0;
        } else if (++errors > 3) {
            m->failed = 1;
            break;
        } else {
            for (int i = 0; i < 20 * errors && !m->quit; i++) sleep_ms(10);
        }
    }
    m->done = 1;
    thread_exit();
}

static long long media_read(void *ctx, long long at, void *buf, size_t len) { /* (PlayerRead) */
    MediaFile *m = ctx;
    for (;;) {
        if (m->quit) return -1;
        mutex_lock(&m->lock);
        long long n = -2;
        if (m->size) {
            if (at >= m->size) {
                n = 0;
            } else if (m->whole) {
                n = m->size - at < (long long)len ? m->size - at : (long long)len;
                memcpy(buf, m->whole + at, (size_t)n);
            } else {
                int i = (int)(at / PIECE);
                long long in = at % PIECE, have = m->size - (long long)i * PIECE < PIECE ? m->size - (long long)i * PIECE : PIECE;
                if (m->piece[i]) {
                    n = have - in < (long long)len ? have - in : (long long)len;
                    memcpy(buf, m->piece[i] + in, (size_t)n);
                    m->last = i;
                } else if (m->missing < 0) {
                    m->missing = i;
                }
            }
        }
        mutex_unlock(&m->lock);
        if (n != -2) return n;
        if (m->failed) return -1;
        sleep_ms(5);
    }
}

static MediaFile *media_file_open(const char *url) {
    MediaFile *m = malloc(sizeof(MediaFile));
    if (!m) return NULL;
    memset(m, 0, sizeof(*m));
    strncpy(m->url, url, sizeof(m->url) - 1);
    strncpy(m->from, current_url, sizeof(m->from) - 1);
    m->missing = -1;
    m->tid = -1;
    if (strncasecmp(url, "http://", 7) && strncasecmp(url, "https://", 8)) { /* a file or blob: at once, here */
        char error[400];
        Fetched f;
        if (fetch_url(m->url, NULL, &f, error) == 0) {
            m->whole = f.body;
            m->whole_len = f.len;
            m->size = (long long)f.len;
            free(f.head);
        }
        m->failed = !m->whole || !m->size;
        m->done = 1;
        return m;
    }
    tls_prepare();
    m->tid = thread_create(media_loader, m);
    if (m->tid < 0) m->failed = m->done = 1;
    return m;
}

static void media_files_reap(void) {
    for (MediaFile **at = &old_files; *at;) {
        MediaFile *m = *at;
        if (!m->done) {
            at = &m->next;
            continue;
        }
        if (m->tid >= 0) thread_join(m->tid);
        *at = m->next;
        for (int i = 0; i < m->pieces; i++) free(m->piece[i]);
        free(m->piece);
        free(m->whole);
        free(m);
    }
}

/* ---------------------------------------------------------------- players */

typedef struct Media {
    int id, realm;
    Node *node;
    Player *p;
    MediaFile *file;
    PlayerState seen;         /* as the page last heard */
    u64 told;                 /* when that was */
    struct Media *next;
} Media;

static Media *media_list;     /* all realms' */
static int media_last_id;

#pragma clang section bss=".rlmb$m" data=".rlmd$m"
static JsObj *media_handler;  /* prelude_media.js: called with (element, what happened) */
static int media_changed_n;   /* elements whose src changed */
static Node *media_changed[16];
#pragma clang section bss="" data=""

static Media *media_by_id(int id) {
    for (Media *m = media_list; m; m = m->next)
        if (m->id == id && m->realm == my_realm_id()) return m;
    return NULL;
}

static Media *media_of(const Node *n) {
    for (Media *m = media_list; m; m = m->next)
        if (m->node == n) return m;
    return NULL;
}

static void media_close(Media *m) {
    for (Media **at = &media_list; *at; at = &(*at)->next)
        if (*at == m) {
            *at = m->next;
            break;
        }
    if (m->file) m->file->quit = 1; /* (so that its readers come back) */
    player_free(m->p);
    if (m->file) {
        m->file->next = old_files;
        old_files = m->file;
    }
    free(m);
}

static void media_page_end(void) {
    for (Media *m = media_list, *next; m; m = next) {
        next = m->next;
        if (m->realm == my_realm_id()) media_close(m);
    }
    media_handler = NULL;
    media_changed_n = 0;
}

static void media_mark(void) {
    if (media_handler) gc_push(&media_handler->gc);
    for (Media *m = media_list; m; m = m->next)
        if (m->realm == my_realm_id() && m->node->js) gc_push(&((JsObj *)m->node->js)->gc);
    for (int i = 0; i < media_changed_n; i++)
        if (media_changed[i]->js) gc_push(&((JsObj *)media_changed[i]->js)->gc);
}

/* An element's src changed (or it has just come into the page): the page's
   part of this hears of it in the event loop. */
static void media_wanted(Node *n) {
    if (!media_handler || media_changed_n >= 16) return;
    for (int i = 0; i < media_changed_n; i++)
        if (media_changed[i] == n) return;
    wrap(n);
    media_changed[media_changed_n++] = n;
}

/* New <video> and <audio> elements in the page. */
static void media_look(void) {
    if (!media_handler) return;
    for (Node *n = document; n; n = next_in_tree(n, document)) {
        if (n->type != NODE_ELEMENT || n->img_state || (!is(n->tag, "video") && !is(n->tag, "audio"))) continue;
        int has = has_attr(n, "src");
        for (Node *c = n->first; c && !has; c = c->next) has = c->type == NODE_ELEMENT && is(c->tag, "source") && has_attr(c, "src");
        if (!has) continue;
        n->img_state = 2; /* (seen) */
        media_wanted(n);
    }
}

static void media_tell(Node *n, const char *what) {
    Value args[2] = {wrap_v(n), v_str(str_c(what))};
    if (js_call_toplevel(v_obj(media_handler), v_undef(), args, 2, NULL) != 0) js_errors++;
    run_microtasks();
}

/* Is a new picture due? (Then the window is drawn again; `where`: only there.) */
static Node *media_picture_due(int *several) {
    Node *due = NULL;
    *several = 0;
    for (Media *m = media_list; m; m = m->next) {
        if (m->realm != my_realm_id() || !is(m->node->tag, "video") || !m->node->w || !player_new_picture(m->p)) continue;
        if (due) *several = 1;
        due = m->node;
    }
    return due;
}

/* Milliseconds until this realm's players should be looked at again, or -1. */
static int media_next(void) {
    if (media_changed_n) return 0;
    int wait = old_files ? 200 : -1;
    for (Media *m = media_list; m; m = m->next) {
        if (m->realm != my_realm_id()) continue;
        int w = (m->seen.playing && !m->seen.ended) || m->seen.seeking || !m->seen.known ? 8 : 50;
        if (wait < 0 || w < wait) wait = w;
    }
    return wait;
}

static void media_run(void) {
    media_files_reap();
    if (!media_handler) return;
    while (media_changed_n && !js_navigate) {
        Node *n = media_changed[0];
        memmove(media_changed, media_changed + 1, sizeof(Node *) * (size_t)--media_changed_n);
        media_tell(n, "src");
    }
    u64 now = uptime_ms();
    for (int guard = 0; guard < 16 && !js_navigate; guard++) {
        Media *due = NULL;
        for (Media *m = media_list; m && !due; m = m->next) {
            if (m->realm != my_realm_id()) continue;
            PlayerState s, *o = &m->seen;
            player_state(m->p, &s);
            if (s.known != o->known || s.width != o->width || s.height != o->height || s.duration != o->duration || s.waiting != o->waiting ||
                s.seeking != o->seeking || s.ended != o->ended || s.data != o->data || (s.error != NULL) != (o->error != NULL) ||
                (s.playing && now - m->told >= 250))
                due = m;
            if (s.width && (m->node->img_w != s.width || m->node->img_h != s.height)) { /* (its natural size) */
                m->node->img_w = s.width;
                m->node->img_h = s.height;
                dom_dirty = 1;
            }
            m->seen = s;
        }
        if (!due) break;
        due->told = now;
        media_tell(due->node, "tick");
    }
    int several;
    if (realm_now != shown_realm && (media_picture_due(&several) || canvas_due(&several))) frames_changed = 1;
}

/* ---------------------------------------------------------------- on the page */

#define CONTROLS 34

static void media_time_text(long long t, char *out, size_t max) {
    int s = t < 0 || t > 360000000000ll ? 0 : (int)(t / 1000000);
    if (s >= 3600) snprintf(out, max, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else snprintf(out, max, "%d:%02d", s / 60, s % 60);
}

/* The controls' track for a box w wide: where it starts, and its length. */
static int media_track(int w, int *from) {
    *from = 36;
    return w - 36 - 108 > 20 ? w - 36 - 108 : 0;
}

/* The picture of now in its own size, for scripts (0xFFRRGGBB; to be freed); NULL: none. */
static unsigned *video_frame(const Node *n, int *w, int *h) {
    Media *m = media_of(n);
    PlayerState s;
    if (!m) return NULL;
    player_state(m->p, &s);
    if (s.width <= 0 || s.height <= 0) return NULL;
    unsigned *px = malloc((size_t)s.width * (size_t)s.height * 4);
    if (!px) return NULL;
    memset(px, 0, (size_t)s.width * (size_t)s.height * 4);
    player_draw(m->p, px, s.width, 0, 0, s.width, s.height, 0, 0, s.width, s.height);
    for (size_t i = 0; i < (size_t)s.width * (size_t)s.height; i++) px[i] |= 0xFF000000u;
    *w = s.width, *h = s.height;
    return px;
}

static void video_draw(canvas *v, const Node *n, int x, int y, int w, int h) {
    Media *m = media_of(n);
    int video = is(n->tag, "video"), controls = has_attr((Node *)n, "controls");
    PlayerState s;
    memset(&s, 0, sizeof(s));
    if (m) player_state(m->p, &s);
    if (video && s.width > 0 && w > 0 && h > 0) { /* (the whole picture, as big as fits) */
        int px = x, py = y, pw = w, ph = h;
        fit_box(n->style.object_fit ? n->style.object_fit : FIT_CONTAIN, s.width, s.height, &px, &py, &pw, &ph);
        player_size(m->p, pw, ph);
        int l = x > 0 ? x : 0, t = y > 0 ? y : 0, r = x + w < v->width ? x + w : v->width, b = y + h < v->height ? y + h : v->height;
        player_draw(m->p, v->pixels, v->stride, px, py, pw, ph, l, t, r, b);
    } else if (video && m && !s.error) {
        fill_rect(v, x, y, w, h, 0);
    }
    if (video && s.error && h > 40) {
        fill_rect(v, x, y, w, h, 0x202020);
        int len = (int)strlen(s.error), fits = (w - 16) / 8;
        draw_glyphs(v, x + 8, y + h / 2 - 8, s.error, len < fits ? len : fits, 8, 0xE0E0E0, 0);
    }
    if (!controls || h < CONTROLS || w < 60) return;
    int top = video ? y + h - CONTROLS : y + (h - CONTROLS) / 2, from, track = media_track(w, &from);
    if (video) {
        for (int j = top > 0 ? top : 0; j < y + h && j < v->height; j++) /* (darkened, so that the controls can be seen on any picture) */
            for (int i = x > 0 ? x : 0; i < x + w && i < v->width; i++) {
                unsigned *q = &v->pixels[(size_t)j * (size_t)v->stride + (size_t)i];
                *q = (*q >> 2) & 0x3F3F3F;
            }
    } else {
        fill_rect(v, x, y, w, h, 0x3A3F4C);
    }
    if (s.playing) {
        fill_rect(v, x + 12, top + 10, 5, 14, 0xFFFFFF);
        fill_rect(v, x + 20, top + 10, 5, 14, 0xFFFFFF);
    } else {
        for (int i = 0; i < 7; i++) {
            fill_rect(v, x + 12 + i * 2, top + 10 + i, 2, 15 - 2 * i, 0xFFFFFF);
        }
    }
    if (track) {
        fill_rect(v, x + from, top + 15, track, 4, 0x8A8F9C);
        if (s.duration > 0) {
            int at = (int)(s.time * track / s.duration);
            fill_rect(v, x + from, top + 15, at, 4, 0xFFFFFF);
            fill_rect(v, x + from + at - 4, top + 12, 9, 10, 0xFFFFFF);
        }
    }
    char now[24], all[24], text[56];
    media_time_text(s.time, now, sizeof(now));
    media_time_text(s.duration, all, sizeof(all));
    snprintf(text, sizeof(text), "%s / %s", now, all);
    int len = (int)strlen(text), fits = 100 / 8;
    draw_glyphs(v, x + w - 8 - (len < fits ? len : fits) * 8, top + 9, text, len < fits ? len : fits, 8, 0xFFFFFF, 0);
}

/* A click on the controls (px, py: within its box): 1 if it did something. */
static int media_click(Node *n, int px, int py) { /* (in pixels of the screen) */
    if ((!is(n->tag, "video") && !is(n->tag, "audio")) || !has_attr(n, "controls") || !media_handler) return 0;
    Media *m = media_of(n);
    int h = zoomed(n->h - n->style.border[0] - n->style.border[2]), w = zoomed(n->w - n->style.border[1] - n->style.border[3]), from, track = media_track(w, &from);
    if (m && (py >= h - CONTROLS || is(n->tag, "audio")) && track && px >= from - 6 && px <= from + track + 6) {
        char what[48];
        int at = px - from < 0 ? 0 : px - from > track ? track : px - from;
        snprintf(what, sizeof(what), "seek %d", at * 10000 / track);
        media_tell(n, what);
    } else {
        media_tell(n, "toggle");
    }
    return 1;
}

/* ---------------------------------------------------------------- for prelude_media.js */

static long long media_us(Value v) { /* seconds to microseconds */
    double d = v.t == V_NUM ? v.u.n : 0;
    if (!(d > -1e12)) return -1;
    return d > 1e12 ? 1ll << 60 : (long long)(d * 1e6 + (d < 0 ? -0.5 : 0.5));
}

static Value media_secs(long long us) { return v_num(us >= 1ll << 59 ? js_inf() : (double)us / 1e6); }

/* The bytes of a buffer or a view of one, where they are. */
static const unsigned char *media_bytes(Value v, size_t *len) {
    *len = 0;
    if (v.t != V_OBJ) return NULL;
    JsObj *o = v.u.o;
    if (o->cls == CL_BUFFER) {
        *len = (size_t)o->extra_len;
        return (const unsigned char *)o->extra;
    }
    if (is_typed(o)) {
        *len = (size_t)typed_len(o) * (size_t)TYPED_BYTES[o->fn_kind];
        return typed_bytes(o);
    }
    if (o->cls == CL_DATAVIEW) {
        *len = (size_t)o->extra_len;
        return (const unsigned char *)o->target->extra + o->magic;
    }
    return NULL;
}

/* __rdxMedia(what, id, ...) */
NATIVE(rdx_media) {
    UNUSED;
    JsStr *op;
    TRY(to_string(ARG(0), &op));
    *ret = v_undef();
    if (getenv("BROWSER_NET") && strcmp(op->s, "state") && strcmp(op->s, "ranges")) {
        JsStr *more = S_empty;
        if (ARG(2).t != V_UNDEF && ARG(2).t != V_OBJ) TRY(to_string(ARG(2), &more));
        printf("[media] %s %s\n", op->s, more->s);
    }
    if (!strcmp(op->s, "handler")) {
        media_handler = ARG(1).t == V_OBJ ? ARG(1).u.o : NULL;
        return C_NORMAL;
    }
    if (!strcmp(op->s, "open")) { /* (element, address or null): a new player's id, or 0 */
        Node *n;
        TRY(this_node(ARG(1), &n));
        Media *m = media_of(n);
        if (m) media_close(m);
        *ret = v_num(0);
        char url[2048];
        if (ARG(2).t == V_STR) {
            if (ARG(2).u.s->len >= (int)sizeof(url)) return C_NORMAL;
            resolve_url(base_url, ARG(2).u.s->s, url, sizeof(url));
            if (!fetch_allowed(url)) return C_NORMAL;
        }
        m = malloc(sizeof(Media));
        if (!m) return C_NORMAL;
        memset(m, 0, sizeof(*m));
        m->p = player_new();
        if (!m->p) {
            free(m);
            return C_NORMAL;
        }
        m->id = ++media_last_id;
        m->realm = my_realm_id();
        m->node = n;
        n->img_state = 2;
        wrap(n);
        m->next = media_list;
        media_list = m;
        if (ARG(2).t == V_STR) {
            m->file = media_file_open(url);
            if (m->file) player_open(m->p, media_read, m->file);
        }
        *ret = v_num(m->id);
        dom_dirty = 1;
        return C_NORMAL;
    }
    Media *m = media_by_id(ARG(1).t == V_NUM ? (int)ARG(1).u.n : 0);
    if (!m) return C_NORMAL;
    Player *p = m->p;
    int b = ARG(2).t == V_NUM ? (int)ARG(2).u.n : 0;
    if (b < -1 || b > 7) b = 0;
    if (!strcmp(op->s, "close")) {
        media_close(m);
        dom_dirty = 1;
    } else if (!strcmp(op->s, "play")) {
        player_play(p, to_boolean(ARG(2)));
        m->seen.playing = to_boolean(ARG(2));
    } else if (!strcmp(op->s, "seek")) {
        player_seek(p, media_us(ARG(2)));
        m->seen.seeking = 1;
        m->seen.ended = 0;
    } else if (!strcmp(op->s, "rate")) {
        player_speed(p, ARG(2).t == V_NUM ? (int)(ARG(2).u.n * 100 + 0.5) : 100);
    } else if (!strcmp(op->s, "volume")) {
        player_volume(p, ARG(2).t == V_NUM ? (int)(ARG(2).u.n * 100 + 0.5) : 100);
    } else if (!strcmp(op->s, "state")) {
        PlayerState s;
        player_state(p, &s);
        JsObj *r = new_array(14);
        int ints[] = {s.known, s.width, s.height, s.has_sound, s.playing, s.waiting, s.seeking, s.ended, s.data, s.pictures, s.dropped};
        for (int i = 0; i < 11; i++) arr_push(r, v_num(ints[i]));
        arr_push(r, s.duration < 0 ? v_num(js_nan()) : media_secs(s.duration));
        arr_push(r, media_secs(s.time));
        arr_push(r, s.error ? v_str(str_c(s.error)) : v_null());
        *ret = v_obj(r);
    } else if (!strcmp(op->s, "ranges")) {
        long long t[32][2];
        int n = player_ranges(p, b, t, 32);
        JsObj *r = new_array(n * 2);
        for (int i = 0; i < n; i++) {
            arr_push(r, media_secs(t[i][0] < 0 ? 0 : t[i][0]));
            arr_push(r, media_secs(t[i][1]));
        }
        *ret = v_obj(r);
    } else if (!strcmp(op->s, "buffer")) {
        *ret = v_num(player_buffer(p));
    } else if (!strcmp(op->s, "append")) { /* (id, buffer, bytes, offset, from, to) */
        size_t len;
        const unsigned char *data = media_bytes(ARG(3), &len);
        *ret = v_num(data || !len ? player_append(p, b, data, len, media_us(ARG(4)), media_us(ARG(5)), media_us(ARG(6))) : -1);
    } else if (!strcmp(op->s, "remove")) {
        player_remove(p, b, media_us(ARG(3)), media_us(ARG(4)));
    } else if (!strcmp(op->s, "reset")) {
        player_buffer_reset(p, b);
    } else if (!strcmp(op->s, "complete")) {
        player_complete(p, to_boolean(ARG(2)));
    } else if (!strcmp(op->s, "duration")) {
        player_set_duration(p, media_us(ARG(2)));
    }
    return C_NORMAL;
}

static void media_page_start(JsObj *w) {
    define_method(w, "__rdxMedia", rdx_media, 7, 0);
}
