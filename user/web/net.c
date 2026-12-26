/* web/net.c - what scripts fetch, in the background: the requests of
   fetch() and XMLHttpRequest (web/prelude_net.js), and <script src>
   elements put into the page by scripts. Each request runs on a thread of
   its own while the page goes on; its outcome is handed over from the
   event loop. Other sites' replies are only given to a page when they
   allow it (CORS). Part of the browser. */

#define NET_THREADS 8

#define MAX_IMAGE_BYTES (12 * 1024 * 1024)

enum { NET_WAITING, NET_RUNNING, NET_DONE, NET_FAILED };
enum { MODE_CORS, MODE_NO_CORS, MODE_SAME_ORIGIN };

typedef struct NetJob {
    struct NetJob *next;
    int id, realm, tid;
    volatile int state;
    int gone;                /* nobody wants it any more */
    int later;               /* pictures: after everything else */
    int page;                /* what a frame is to show (realm.c takes it) */
    int ask;                 /* what fetch() said about kept copies */
    int mode, with_cookies;  /* with_cookies: also to other sites */
    char url[2048], from[1024], method[16], type[200];
    char *headers, *body;
    size_t body_len;
    Fetched f;
    image *img;              /* a picture, decoded already */
    char error[400];
} NetJob;

#pragma clang section bss="" data=""
static NetJob *net_jobs; /* in the order they were asked for; only the main thread changes the list */
static int net_last_id;

/* Preflights that were answered with yes, for a while. */
typedef struct {
    unsigned long long key;
    u64 until;
} Preflight;
static Preflight preflights[32];
static int preflight_next;
static mutex_t preflight_lock;
#pragma clang section bss=".rlmb$m" data=".rlmd$m"

static JsObj *net_callbacks; /* [id, function, id, function...] of this realm's requests */

typedef struct {
    Node *node;
    NetJob *job;
    int ordered; /* script.async = false: in the order they were put in */
} WaitingScript;
static WaitingScript *waiting_scripts;
static int waiting_scripts_n, waiting_scripts_cap;

static int same_origin(const char *a, const char *b) {
    char x[300], y[300];
    origin_of(a, x, sizeof(x));
    origin_of(b, y, sizeof(y));
    return strcmp(x, "null") && !strcmp(x, y);
}

/* ---------------------------------------------------------------- CORS */

/* Does a comma-separated list have `word` (of n letters)? */
static int list_has(const char *list, const char *word, size_t n) {
    for (const char *p = list; *p;) {
        while (*p == ' ' || *p == ',' || *p == '\t') p++;
        const char *e = p;
        while (*e && *e != ',' && *e != ' ') e++;
        if ((size_t)(e - p) == n && !strncasecmp(p, word, n)) return 1;
        p = e;
    }
    return 0;
}

/* Does the reply let the page at `from` read it? */
static int cors_allows(const NetJob *j, const char *head) {
    char allow[300] = "", creds[16] = "", mine[300];
    if (!head || !header_value(head, "Access-Control-Allow-Origin", allow, sizeof(allow))) return 0;
    origin_of(j->from, mine, sizeof(mine));
    if (!strcmp(allow, "*")) return !j->with_cookies;
    if (!same_text_nocase(allow, mine)) return 0;
    if (!j->with_cookies) return 1;
    header_value(head, "Access-Control-Allow-Credentials", creds, sizeof(creds));
    return !strncmp(creds, "true", 4);
}

static int simple_header(const char *name, size_t n) {
    static const char *const simple[] = {"accept", "accept-language", "content-language", "range", NULL};
    for (int i = 0; simple[i]; i++)
        if (strlen(simple[i]) == n && !strncasecmp(simple[i], name, n)) return 1;
    return 0;
}

static int simple_type(const char *type) {
    return !type[0] || !strncasecmp(type, "text/plain", 10) || !strncasecmp(type, "multipart/form-data", 19) ||
           !strncasecmp(type, "application/x-www-form-urlencoded", 33);
}

static int simple_method(const char *m) { return !strcmp(m, "GET") || !strcmp(m, "HEAD") || !strcmp(m, "POST"); }

/* Ask another site first whether it takes a request that a plain form
   could not have made. 1 if it does. */
static int preflight(NetJob *j) {
    char names[1024] = "";
    for (const char *line = j->headers ? j->headers : ""; *line;) {
        const char *colon = strchr(line, ':');
        if (!colon) break;
        size_t n = (size_t)(colon - line);
        if (!simple_header(line, n) && strlen(names) + n + 2 < sizeof(names)) {
            if (names[0]) strcat(names, ",");
            size_t at = strlen(names);
            for (size_t i = 0; i < n; i++) names[at + i] = line[i] >= 'A' && line[i] <= 'Z' ? (char)(line[i] + 32) : line[i];
            names[at + n] = 0;
        }
        line = strchr(line, '\n');
        if (!line) break;
        line++;
    }
    if (j->body && !simple_type(j->type) && strlen(names) + 14 < sizeof(names)) strcat(names, names[0] ? ",content-type" : "content-type");
    if (!names[0] && simple_method(j->method)) return 1;

    unsigned long long key = 14695981039346656037ull;
    const char *parts[] = {j->from, j->url, j->method, names, j->with_cookies ? "c" : ""};
    for (int i = 0; i < 5; i++) {
        for (const char *p = parts[i]; *p && !(i < 2 && (*p == '?' || *p == '#')); p++) key = (key ^ (unsigned char)*p) * 1099511628211ull;
        key = (key ^ 1) * 1099511628211ull;
    }
    u64 now = uptime_ms();
    mutex_lock(&preflight_lock);
    int known = 0;
    for (int i = 0; i < 32; i++) known |= preflights[i].key == key && preflights[i].until > now;
    mutex_unlock(&preflight_lock);
    if (known) return 1;

    char *buf = malloc(2048 + 2048 + 400);
    if (!buf) return 0;
    char *headers = buf + 2048;
    strcpy(buf, j->url);
    strcpy(headers, "Access-Control-Request-Method: ");
    strcat(headers, j->method);
    strcat(headers, "\r\n");
    if (names[0]) {
        strcat(headers, "Access-Control-Request-Headers: ");
        strcat(headers, names);
        strcat(headers, "\r\n");
    }
    Request rq;
    memset(&rq, 0, sizeof(rq));
    rq.method = "OPTIONS";
    rq.headers = headers;
    rq.from = j->from;
    rq.script = 1;
    rq.url_max = 2048;
    Fetched f;
    int ok = fetch_request(buf, &rq, &f, buf + 4096) == 0 && f.status >= 200 && f.status < 300 && cors_allows(j, f.head);
    if (ok && !simple_method(j->method)) {
        char allowed[512] = "";
        header_value(f.head, "Access-Control-Allow-Methods", allowed, sizeof(allowed));
        ok = list_has(allowed, j->method, strlen(j->method)) || (!j->with_cookies && list_has(allowed, "*", 1));
    }
    if (ok && names[0]) {
        char allowed[1024] = "";
        header_value(f.head, "Access-Control-Allow-Headers", allowed, sizeof(allowed));
        int star = !j->with_cookies && list_has(allowed, "*", 1);
        for (const char *p = names; *p && ok;) {
            size_t n = strcspn(p, ",");
            int listed = list_has(allowed, p, n);
            ok = listed || (star && !(n == 13 && !strncmp(p, "authorization", 13)));
            p += n;
            if (*p) p++;
        }
    }
    if (ok) {
        char age[24] = "5";
        header_value(f.head, "Access-Control-Max-Age", age, sizeof(age));
        long s = atoi(age);
        mutex_lock(&preflight_lock);
        preflights[preflight_next] = (Preflight){key, now + (u64)(s < 0 ? 0 : s > 600 ? 600 : s) * 1000};
        preflight_next = (preflight_next + 1) % 32;
        mutex_unlock(&preflight_lock);
    }
    free(f.body);
    free(f.head);
    free(buf);
    return ok;
}

/* ---------------------------------------------------------------- the requests */

/* Make the request (on its thread, or on the main one for those that wait for it). */
static int net_perform(NetJob *j) {
    int web = !strncasecmp(j->url, "http://", 7) || !strncasecmp(j->url, "https://", 8);
    int checked = web && !strncasecmp(j->from, "http", 4) && j->mode != MODE_NO_CORS;
    if (checked && !same_origin(j->from, j->url)) {
        if (j->mode == MODE_SAME_ORIGIN) {
            strcpy(j->error, "the page asked for its own site only");
            return -1;
        }
        if (!preflight(j)) {
            strcpy(j->error, "the site does not allow this request from other sites (CORS)");
            return -1;
        }
    }
    Request rq;
    memset(&rq, 0, sizeof(rq));
    rq.method = j->method;
    rq.body = j->body;
    rq.body_len = j->body_len;
    rq.content_type = j->type[0] ? j->type : NULL;
    rq.headers = j->headers;
    rq.from = j->from;
    rq.script = !j->page;
    rq.navigation = j->page;
    rq.ask = j->ask;
    rq.url_max = j->page ? 1024 : sizeof(j->url);
    rq.cookies_everywhere = j->with_cookies;
    int failed = fetch_request(j->url, &rq, &j->f, j->error) != 0;
    if (failed && j->later) failed = fetch_request(j->url, &rq, &j->f, j->error) != 0; /* (a picture: a connection may break once) */
    if (failed) return -1;
    if (checked && !same_origin(j->from, j->url) && !cors_allows(j, j->f.head)) {
        free(j->f.body);
        free(j->f.head);
        memset(&j->f, 0, sizeof(j->f));
        strcpy(j->error, "the site does not let other sites read its reply (CORS)");
        return -1;
    }
    return 0;
}

static int net_trace; /* (BROWSER_NET, read by the main thread: getenv is not for threads) */

static void net_thread(void *arg) {
    NetJob *j = arg;
    u64 began = uptime_ms();
    int r = net_perform(j);
    if (r == 0 && j->later && j->f.len <= MAX_IMAGE_BYTES && image_sniff((unsigned char *)j->f.body, j->f.len)) { /* decoded here, out of the page's way */
        char why[96];
        j->img = malloc(sizeof(image));
        if (j->img && image_decode((unsigned char *)j->f.body, j->f.len, j->img, why) != 0) {
            free(j->img);
            j->img = NULL;
        }
        if (j->img) {
            free(j->f.body);
            j->f.body = NULL;
        }
    }
    if (net_trace)
        printf("[net] %s %s: %d, %d bytes of %s, %d ms%s%s\n", j->method, j->url, j->f.status, (int)j->f.len, j->f.type, (int)(uptime_ms() - began), r ? " FAILED: " : "", r ? j->error : "");
    j->state = r == 0 ? NET_DONE : NET_FAILED;
    thread_exit();
}

static void net_free(NetJob *j) {
    if (j->img) image_free(j->img);
    free(j->img);
    free(j->f.body);
    free(j->f.head);
    free(j->headers);
    free(j->body);
    free(j);
}

/* Start what is waiting; throw away what nobody wants any more. */
static void net_start(void) {
    int running[2] = {0, 0}; /* (pictures have their own: a request that takes long does not hold them up, nor they it) */
    for (NetJob *j = net_jobs; j; j = j->next) running[j->later] += j->state == NET_RUNNING;
    for (NetJob **at = &net_jobs; *at;) {
        NetJob *j = *at;
        if (j->gone && j->state != NET_RUNNING) {
            if (j->tid >= 0) thread_join(j->tid);
            *at = j->next;
            net_free(j);
            continue;
        }
        if (j->state == NET_WAITING && running[j->later] < NET_THREADS) {
            tls_prepare();
            net_trace = getenv("BROWSER_NET") != NULL;
            j->state = NET_RUNNING;
            j->tid = thread_create(net_thread, j);
            if (j->tid < 0) j->state = net_perform(j) == 0 ? NET_DONE : NET_FAILED; /* (no more threads: now, then) */
            else running[j->later]++;
        }
        at = &j->next;
    }
}

static NetJob *net_new(const char *url, const char *method) {
    NetJob *j = malloc(sizeof(NetJob));
    if (!j) return NULL;
    memset(j, 0, sizeof(*j));
    j->id = ++net_last_id;
    j->realm = my_realm_id();
    j->tid = -1;
    strncpy(j->url, url, sizeof(j->url) - 1);
    strncpy(j->from, current_url, sizeof(j->from) - 1);
    strncpy(j->method, method, sizeof(j->method) - 1);
    return j;
}

static void net_submit(NetJob *j) {
    NetJob **at = &net_jobs;
    while (*at) at = &(*at)->next;
    *at = j;
    if (strncasecmp(j->url, "http://", 7) && strncasecmp(j->url, "https://", 8)) /* (a file or blob: at once) */
        j->state = net_perform(j) == 0 ? NET_DONE : NET_FAILED;
    net_start();
}

/* The page a frame is to show, fetched while everything else goes on. */
static NetJob *net_page(const char *url, int realm) {
    NetJob *j = net_new(url, "GET");
    if (!j) return NULL;
    j->realm = realm;
    j->page = 1;
    j->mode = MODE_NO_CORS;
    j->from[0] = 0; /* (as when a page is opened by its address) */
    net_submit(j);
    return j;
}

static int net_page_ready(const NetJob *j) { return j->state >= NET_DONE; }
static void net_page_drop(NetJob *j) { j->gone = 1; }

/* Take it, as fetch_url gives it: 0, or -1 with the reason in `error`. */
static int net_page_take(NetJob *j, char *url, Fetched *f, char *error) {
    int failed = j->state != NET_DONE; /* (or given up) */
    if (j->state < NET_DONE) {
        memset(f, 0, sizeof(*f));
        strcpy(error, "it was left before it came");
        j->gone = 1;
        return -1;
    }
    strcpy(url, j->url);
    strcpy(error, j->error);
    *f = j->f;
    memset(&j->f, 0, sizeof(j->f));
    j->gone = 1;
    return failed ? -1 : 0;
}

/* ---------------------------------------------------------------- for prelude_net.js */

/* The arguments (url, method, [name, value, ...], body or null, mode, with cookies) */
static int net_from_args(Value *args, int argc, NetJob **out) {
    JsStr *u, *m;
    TRY(to_string(ARG(0), &u));
    TRY(to_string(ARG(1), &m));
    *out = NULL;
    if (u->len >= 2048 || !fetch_allowed(u->s)) return C_NORMAL;
    NetJob *j = net_new(u->s, m->s);
    if (!j) return C_NORMAL;
    j->headers = malloc(8192);
    if (j->headers) {
        j->headers[0] = 0;
        JsObj *list = ARG(2).t == V_OBJ ? ARG(2).u.o : NULL;
        for (int i = 0; list && i + 1 < list->alen; i += 2)
            if (list->arr[i].t == V_STR && list->arr[i + 1].t == V_STR)
                add_request_header(j->headers, 8192, j->type, sizeof(j->type), list->arr[i].u.s, list->arr[i + 1].u.s);
    }
    if (ARG(3).t == V_STR) {
        j->body = malloc((size_t)ARG(3).u.s->len + 1);
        if (j->body) {
            memcpy(j->body, ARG(3).u.s->s, (size_t)ARG(3).u.s->len + 1);
            j->body_len = (size_t)ARG(3).u.s->len;
        }
    }
    int how = ARG(4).t == V_NUM ? (int)ARG(4).u.n : MODE_CORS; /* (the mode, and 16 times what is said about copies) */
    j->mode = how & 15;
    j->ask = how >> 4;
    j->with_cookies = to_boolean(ARG(5));
    *out = j;
    return C_NORMAL;
}

/* [status, address, headers, body, from another site], or the reason it failed */
static Value net_outcome(NetJob *j) {
    if (j->state == NET_FAILED) return v_str(str_c(j->error));
    JsObj *r = new_array(5);
    arr_push(r, v_num(j->f.status));
    arr_push(r, v_str(str_c(j->url)));
    arr_push(r, v_str(str_c(j->f.head ? j->f.head : "")));
    JsObj *b = buffer_new((int)j->f.len);
    if (b->extra_len == (int)j->f.len && j->f.len) memcpy(b->extra, j->f.body, j->f.len);
    arr_push(r, v_obj(b));
    arr_push(r, v_bool(!strncasecmp(j->from, "http", 4) && strncasecmp(j->url, "blob:", 5) && !same_origin(j->from, j->url)));
    return v_obj(r);
}

/* __rdxNet(url, method, headers, body, mode, cookies, callback): the id, or
   0 when the page may not ask that. Without a callback: the outcome, now. */
NATIVE(rdx_net) {
    UNUSED;
    NetJob *j;
    TRY(net_from_args(args, argc, &j));
    *ret = v_num(0);
    if (!j) return C_NORMAL;
    if (!is_callable(ARG(6))) {
        j->state = net_perform(j) == 0 ? NET_DONE : NET_FAILED;
        *ret = net_outcome(j);
        net_free(j);
        return C_NORMAL;
    }
    arr_push(net_callbacks, v_num(j->id));
    arr_push(net_callbacks, ARG(6));
    *ret = v_num(j->id);
    net_submit(j);
    return C_NORMAL;
}

static Value net_take_callback(int id) {
    for (int i = 0; i + 1 < net_callbacks->alen; i += 2) {
        if ((int)net_callbacks->arr[i].u.n != id) continue;
        Value f = net_callbacks->arr[i + 1];
        memmove(net_callbacks->arr + i, net_callbacks->arr + i + 2, sizeof(Value) * (size_t)(net_callbacks->alen - i - 2));
        net_callbacks->alen -= 2;
        return f;
    }
    return v_undef();
}

/* __rdxNetAbort(id) */
NATIVE(rdx_net_abort) {
    UNUSED;
    *ret = v_undef();
    if (ARG(0).t != V_NUM) return C_NORMAL;
    int id = (int)ARG(0).u.n;
    net_take_callback(id);
    for (NetJob *j = net_jobs; j; j = j->next)
        if (j->id == id && j->realm == my_realm_id()) j->gone = 1;
    return C_NORMAL;
}

/* ---------------------------------------------------------------- scripts put in by scripts */

static void script_wait(Node *n, const char *url) {
    if (!grow((void **)&waiting_scripts, &waiting_scripts_cap, waiting_scripts_n + 1, sizeof(WaitingScript))) return;
    NetJob *j = net_new(url, "GET");
    if (!j) return;
    char cross[32];
    int anonymous = attr(n, "crossorigin", cross, sizeof(cross));
    j->mode = anonymous ? MODE_CORS : MODE_NO_CORS;
    j->with_cookies = !anonymous || !strncasecmp(cross, "use-", 4);
    wrap(n); /* (kept while it waits: see net_mark) */
    Prop *p = own_prop((JsObj *)n->js, intern_c("__async"));
    waiting_scripts[waiting_scripts_n++] = (WaitingScript){n, j, p && !to_boolean(p->v) && !attr(n, "async", cross, sizeof(cross))};
    net_submit(j);
}

static int script_ready(int i) {
    if (waiting_scripts[i].job->state < NET_DONE) return 0;
    for (int k = 0; k < i && waiting_scripts[i].ordered; k++)
        if (waiting_scripts[k].ordered) return 0;
    return 1;
}

/* ---------------------------------------------------------------- pictures */

static int image_address(Node *n, char *out, size_t max);   /* (browser.c) */
static void image_arrived(Node *n, const char *url, Fetched *f, image *ready, const char *error);
static void css_picture_arrived(int i, Fetched *f, image *ready);
static void pictures_look(void);
static int web_font_arrived(int i, Fetched *f);
static void sheet_arrived(const char *url, Fetched *f);

/* Pictures, and the other things a page shows as they come. */
enum { FOR_PICTURE, FOR_STYLES, FOR_FONT, FOR_LINK };
typedef struct {
    Node *node;  /* the <img>, or <link> */
    NetJob *job;
    int css;     /* which of css_pictures, or of web_fonts */
    int what;    /* FOR_... */
    char *asked; /* a <link>'s address, as it says it (the job's may be where it was sent on to) */
} WaitingImage;
static WaitingImage *waiting_images;
static int waiting_images_n, waiting_images_cap;

static void image_forget(int i) {
    free(waiting_images[i].asked);
    waiting_images[i].job->gone = 1;
    memmove(waiting_images + i, waiting_images + i + 1, sizeof(WaitingImage) * (size_t)(waiting_images_n - i - 1));
    waiting_images_n--;
}

/* <img> n got a data: address: its picture is there already, but its load
   event comes later, as with any other. */
static char *data_url(const char *url, size_t *len, char *type, int type_max);
static void image_at_hand(Node *n) {
    char start[8];
    if (!attr(n, "src", start, sizeof(start)) || strncasecmp(start, "data:", 5)) return;
    if (!grow((void **)&waiting_images, &waiting_images_cap, waiting_images_n + 1, sizeof(WaitingImage))) return;
    NetJob *j = net_new("data:", "GET");
    char *src = j ? attr_long(n, "src") : NULL;
    if (!j) return;
    j->f.body = src ? data_url(src, &j->f.len, j->f.type, sizeof(j->f.type)) : NULL;
    free(src);
    j->state = j->f.body ? NET_DONE : NET_FAILED;
    wrap(n);
    n->img_state = IMG_LOADING;
    waiting_images[waiting_images_n++] = (WaitingImage){n, j, 0, FOR_PICTURE, NULL};
    NetJob **at = &net_jobs;
    while (*at) at = &(*at)->next;
    *at = j;
}

/* <img> n got an address: fetch its picture in the background. */
static void image_wanted(Node *n) {
    for (int i = waiting_images_n - 1; i >= 0; i--) /* (the one it had is not wanted any more) */
        if (waiting_images[i].node == n) image_forget(i);
    char url[2048];
    if (!global_obj) return;
    if (!image_address(n, url, sizeof(url))) {
        image_at_hand(n);
        return;
    }
    if (!fetch_allowed(url)) return;
    if (!grow((void **)&waiting_images, &waiting_images_cap, waiting_images_n + 1, sizeof(WaitingImage))) return;
    NetJob *j = net_new(url, "GET");
    if (!j) return;
    j->mode = MODE_NO_CORS;
    j->with_cookies = 1;
    j->later = 1;
    wrap(n); /* (kept while it waits: see net_mark) */
    n->img_state = IMG_LOADING;
    waiting_images[waiting_images_n++] = (WaitingImage){n, j, 0, FOR_PICTURE, NULL};
    net_submit(j);
}

/* A picture for styles, or a font: 1 if it is on its way. */
static int css_picture_wanted(const char *url, int css, int what) {
    if (!fetch_allowed(url) || !grow((void **)&waiting_images, &waiting_images_cap, waiting_images_n + 1, sizeof(WaitingImage))) return 0;
    NetJob *j = net_new(url, "GET");
    if (!j) return 0;
    j->mode = MODE_NO_CORS;
    j->with_cookies = 1;
    j->later = 1;
    waiting_images[waiting_images_n++] = (WaitingImage){NULL, j, css, what, NULL};
    net_submit(j);
    return 1;
}

/* The style sheet of <link> n (at_hand: it is there already, and only the
   load event is to come). */
static void link_wanted(Node *n, const char *url, int at_hand) {
    if (!grow((void **)&waiting_images, &waiting_images_cap, waiting_images_n + 1, sizeof(WaitingImage))) return;
    int allowed = fetch_allowed(url);
    NetJob *j = net_new(url, "GET");
    if (!j) return;
    wrap(n); /* (kept while it waits: see net_mark) */
    waiting_images[waiting_images_n++] = (WaitingImage){n, j, 0, FOR_LINK, copy_of(url, (int)strlen(url))};
    if (at_hand || !allowed) {
        j->state = at_hand ? NET_DONE : NET_FAILED;
        NetJob **at = &net_jobs;
        while (*at) at = &(*at)->next;
        *at = j;
        return;
    }
    j->mode = MODE_NO_CORS;
    j->with_cookies = 1;
    net_submit(j);
}

static int script_job(const NetJob *j) {
    for (int i = 0; i < waiting_images_n; i++)
        if (waiting_images[i].job == j) return 1;
    for (int i = 0; i < waiting_scripts_n; i++)
        if (waiting_scripts[i].job == j) return 1;
    return 0;
}

static void net_mark(void) {
    if (net_callbacks) gc_push(&net_callbacks->gc);
    for (int i = 0; i < waiting_scripts_n; i++)
        if (waiting_scripts[i].node->js) gc_push(&((JsObj *)waiting_scripts[i].node->js)->gc);
    for (int i = 0; i < waiting_images_n; i++)
        if (waiting_images[i].node && waiting_images[i].node->js) gc_push(&((JsObj *)waiting_images[i].node->js)->gc);
}

/* ---------------------------------------------------------------- in the event loop */

/* Milliseconds until this realm should look again (-1: it waits for nothing). */
static int net_next(void) {
    int me = my_realm_id(), wait = -1;
    for (NetJob *j = net_jobs; j; j = j->next) {
        if ((j->realm != me && !j->gone) || (j->page && !j->gone)) continue;
        if (j->state >= NET_DONE) {
            int blocked = 0; /* (a script whose turn it is not yet) */
            for (int i = 0; i < waiting_scripts_n; i++)
                if (waiting_scripts[i].job == j) blocked = !script_ready(i);
            if (!blocked) return 0;
        }
        wait = 4;
    }
    return wait;
}

/* Hand over what has arrived for the running realm. */
static void net_deliver(void) {
    if (!net_jobs) return;
    net_start();
    int me = my_realm_id();
    for (int i = 0; i < waiting_scripts_n && !js_navigate;) {
        if (!script_ready(i)) {
            i++;
            continue;
        }
        WaitingScript w = waiting_scripts[i];
        memmove(waiting_scripts + i, waiting_scripts + i + 1, sizeof(WaitingScript) * (size_t)(waiting_scripts_n - i - 1));
        waiting_scripts_n--;
        Fetched f = w.job->f;
        memset(&w.job->f, 0, sizeof(w.job->f));
        free(f.head);
        char url[2048], error[400];
        strcpy(url, w.job->url);
        strcpy(error, w.job->error);
        w.job->gone = 1;
        script_arrived(w.node, url, &f, w.job->state == NET_DONE, error);
        i = 0; /* (it may have put in more, or let an ordered one go) */
    }
    u64 began = uptime_ms();
    int css_came = 0;
    for (int i = 0; i < waiting_images_n && !js_navigate && uptime_ms() - began < 30;) { /* (the others the next time around) */
        if (waiting_images[i].job->state < NET_DONE) {
            i++;
            continue;
        }
        WaitingImage w = waiting_images[i];
        Fetched f = w.job->f;
        memset(&w.job->f, 0, sizeof(w.job->f));
        free(f.head);
        image *ready = w.job->img;
        w.job->img = NULL;
        int ok = w.job->state == NET_DONE;
        if (w.what == FOR_LINK) {
            char url[2048];
            strcpy(url, w.asked ? w.asked : "");
            image_forget(i);
            if (ok && f.status >= 400) ok = 0; /* (what came is a page about the error) */
            if (!ok) {
                free(f.body);
                f.body = NULL;
            }
            if (f.body || !ok) sheet_arrived(url, ok ? &f : NULL); /* (takes the body) */
            js_fire(w.node, ok ? "load" : "error", 0, 0);
            run_microtasks();
            i = 0;
            continue;
        }
        if (w.what == FOR_FONT) {
            if (web_font_arrived(w.css, ok ? &f : NULL)) dom_dirty = 1; /* (takes the body) */
            image_forget(i);
            continue;
        }
        if (w.what == FOR_STYLES) {
            css_picture_arrived(w.css, ok ? &f : NULL, ready);
            free(f.body);
            image_forget(i);
            css_came = 1;
            continue;
        }
        image_arrived(w.node, w.job->url, ok ? &f : NULL, ready, w.job->error);
        free(f.body);
        image_forget(i);
        js_fire(w.node, w.node->img_state == 1 ? "load" : "error", 0, 0);
        run_microtasks();
        i = 0;
    }
    if (css_came) pictures_look();
    /* (the list may change while a callback runs: start over after each) */
    for (int guard = 0; guard < 200; guard++) {
        NetJob *j = net_jobs;
        while (j && !(j->realm == me && !j->gone && !j->page && j->state >= NET_DONE && !script_job(j))) j = j->next;
        if (!j) break;
        Value f = net_take_callback(j->id);
        j->gone = 1;
        if (!is_callable(f)) continue;
        Value outcome = net_outcome(j);
        if (js_call_toplevel(f, v_undef(), &outcome, 1, NULL) != 0) js_errors++;
        run_microtasks();
    }
    net_start();
}

static void net_page_start(JsObj *w) {
    net_callbacks = new_array(0);
    define_method(w, "__rdxNet", rdx_net, 7, 0);
    define_method(w, "__rdxNetAbort", rdx_net_abort, 1, 0);
}

/* The page goes: so does what it waited for. */
static void net_page_end(void) {
    for (NetJob *j = net_jobs; j; j = j->next)
        if (j->realm == my_realm_id()) j->gone = 1;
    while (waiting_images_n) image_forget(waiting_images_n - 1);
    waiting_scripts_n = 0;
    net_callbacks = NULL;
}
