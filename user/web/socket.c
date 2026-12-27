/* web/socket.c - connections that stay: WebSocket, and EventSource (what a
   server tells whenever it likes). Each has a thread that waits for the
   server; what comes is handed to the page from the event loop. The classes
   scripts see are in web/prelude_net.js. Part of the browser (included after
   net.c). */

enum { SOCK_OPENING, SOCK_OPEN, SOCK_OVER };
enum { CAME_OPEN, CAME_TEXT, CAME_BYTES, CAME_CLOSE };
#define SOCK_MOST 200                /* connections of one tab at once */
#define SOCK_WAITING (32u << 20)     /* bytes the page has not taken: no more is read then */

typedef struct SockItem {
    struct SockItem *next;
    int kind, code;                  /* in: CAME_..., out: WS_... */
    size_t len;
    char data[];                     /* a 0 after it */
} SockItem;

typedef struct Socket {
    struct Socket *next;
    int id, realm, events;           /* events: an EventSource */
    volatile int state;              /* over: the thread is done with it */
    volatile int gone;               /* nobody wants it any more */
    mutex_t lock;                    /* for what follows */
    SockItem *in, **in_end, *out, **out_end;
    size_t in_bytes, out_bytes;
    int wake[2], woken;              /* a pipe: something is to be sent */
    int tid;
    char url[2048], from[URL_MAX];
    char *headers;                   /* more lines for the request */
    int with_cookies;
} Socket;

static Socket *sockets;              /* only the main thread changes the list */
static u64 socket_last;              /* when something last came: then others may follow soon */

/* ---------------------------------------------------------------- on its thread */

static void sock_put(Socket *s, int kind, int code, const void *data, size_t len) {
    SockItem *i = malloc(sizeof(SockItem) + len + 1);
    if (!i) return;
    i->next = NULL, i->kind = kind, i->code = code, i->len = len;
    if (len) memcpy(i->data, data, len);
    i->data[len] = 0;
    mutex_lock(&s->lock);
    *s->in_end = i, s->in_end = &i->next;
    s->in_bytes += len;
    mutex_unlock(&s->lock);
}
enum { OVER_FAILED, OVER_CLEAN, OVER_LOST }; /* failed: it never came to be, or the rules were broken; lost: it just ended */
static void sock_over(Socket *s, int code, const char *reason, int how) {
    char text[700];
    snprintf(text, sizeof(text), "%c%s", '0' + how, reason);
    sock_put(s, CAME_CLOSE, code, text, strlen(text));
}

/* Connect, send the request and read the answer's lines into head (16 KB).
   What came after them is left in `rest`. */
static int sock_ask(Socket *s, Conn *c, const char *url, const char *key, char *head, char *rest, size_t *rest_len, char *error) {
    int secure, port, ok = -1;
    char host[256], *room = malloc(4096 + 8192 + 4096 + 16384);
    if (!room) return strcpy(error, "out of memory"), -1;
    char *path = room, *cookie = room + 4096, *more = room + 12288, *request = room + 16384;
    char web[2100], origin[300];
    if (ws_address(url, &secure, host, &port, path, 4096) != 0) { strcpy(error, "not an address"); goto done; }
    if (conn_connect(c, host, port, secure, secure && host_is_insecure(host), error) != 0) goto done;
    snprintf(web, sizeof(web), "%s%s", secure ? "https" : "http", strstr(url, "://")); /* (as cookies and origins know it) */
    origin_of(s->from, origin, sizeof(origin));
    snprintf(more, 4096, "Origin: %s\r\nUser-Agent: Mozilla/5.0 (RDX; x86_64) RDX-Browser/0.4\r\nAccept-Language: en\r\nCache-Control: no-cache\r\n%s", strncasecmp(s->from, "http", 4) ? "null" : origin, s->headers ? s->headers : "");
    cookie[0] = 0;
    if (key || s->with_cookies || same_origin(s->from, web)) {
        mutex_lock(&fetch_lock);
        cookie_header(web, cookie_context(web, s->from, 0, 0), 0, cookie, 8192);
        mutex_unlock(&fetch_lock);
    }
    size_t n;
    if (key) n = ws_request(request, 16384, host, port, secure, path, key, "");
    else {
        char named[24] = "";
        if (port != (secure ? 443 : 80)) snprintf(named, sizeof(named), ":%d", port);
        snprintf(request, 16384, "GET %s HTTP/1.1\r\nHost: %s%s\r\nAccept: text/event-stream\r\n\r\n", path, host, named);
        n = strlen(request);
    }
    if (!n) goto done;
    n -= 2; /* (the empty line comes last) */
    if (n + strlen(more) + strlen(cookie) + 16 > 16384) { strcpy(error, "too long a request"); goto unhappy; }
    snprintf(request + n, 16384 - n, "%s%s%s%s\r\n", more, cookie[0] ? "Cookie: " : "", cookie, cookie[0] ? "\r\n" : "");
    if (conn_write(c, request, strlen(request)) != 0) { strcpy(error, "the request could not be sent"); goto unhappy; }
    size_t have = 0;
    for (;;) {
        i64 got = have < 16383 ? conn_read(c, head + have, 16383 - have) : 0;
        if (got <= 0) { strcpy(error, "the server did not answer"); goto unhappy; }
        have += (size_t)got;
        head[have] = 0;
        char *end = strstr(head, "\r\n\r\n");
        if (!end) continue;
        *rest_len = have - (size_t)(end + 4 - head);
        memcpy(rest, end + 4, *rest_len);
        end[4] = 0;
        break;
    }
    for (const char *line = strchr(head, '\n'); line; line = strchr(line, '\n')) {
        line++;
        if (strncasecmp(line, "Set-Cookie:", 11)) continue;
        size_t k = strcspn(line + 11, "\r\n");
        if (k >= 4096) continue;
        memcpy(more, line + 11, k), more[k] = 0;
        mutex_lock(&fetch_lock);
        cookie_set(web, more + strspn(more, " "), 0);
        mutex_unlock(&fetch_lock);
    }
    ok = 0;
    goto done;
unhappy:
    conn_close(c);
done:
    free(room);
    return ok;
}

static SockItem *sock_to_send(Socket *s) {
    mutex_lock(&s->lock);
    SockItem *i = s->out;
    if (i && !(s->out = i->next)) s->out_end = &s->out;
    mutex_unlock(&s->lock);
    return i;
}

/* Wait for the server or the page: how many bytes came, 0: there may be something to send, -1: the end. */
static i64 sock_wait(Socket *s, Conn *c, char *buf, size_t max, int timeout_ms) {
    mutex_lock(&s->lock);
    int full = s->in_bytes > SOCK_WAITING;
    mutex_unlock(&s->lock);
    pollfd p[2] = {{s->wake[0], POLLIN, 0}, {c->fd, POLLIN, 0}};
    int ready = poll(p, full ? 1 : 2, full ? 50 : timeout_ms);
    if (ready == EINTR || ready == 0) return 0;
    if (ready < 0) return -1;
    if (p[0].revents) {
        char bin[64];
        mutex_lock(&s->lock);
        read(s->wake[0], bin, sizeof(bin));
        s->woken = 0;
        mutex_unlock(&s->lock);
        return 0;
    }
    i64 n = c->tls ? tls_read(c->tls, buf, max, 15000) : read(c->fd, buf, max);
    return n > 0 ? n : -1;
}

static void sock_talk(Socket *s, Conn *c, char *buf, size_t have) { /* WebSocket */
    ws_reader reader = {0};
    unsigned char *frame = NULL;
    int closing = 0, code = 1006, how = OVER_LOST, over = 0;
    char reason[128] = "";
    u64 patience = 0;
    size_t at = 0;
    while (!s->gone && !over) {
        ws_message m;
        size_t used;
        int r = ws_read(&reader, (unsigned char *)buf + at, have - at, &used, &m);
        at += used;
        if (r < 0) { /* the server breaks the rules */
            unsigned char why[2] = {(unsigned char)(m.code >> 8), (unsigned char)m.code}, say[2 + WS_FRAME_HEAD];
            conn_write(c, say, ws_frame(say, WS_CLOSE, why, 2));
            how = OVER_FAILED, strcpy(reason, "the server broke the rules");
            break;
        }
        if (r) {
            unsigned char say[126 + WS_FRAME_HEAD];
            if (m.kind == WS_PING && !closing) over = conn_write(c, say, ws_frame(say, WS_PONG, m.data, m.len)) != 0;
            else if ((m.kind == WS_TEXT || m.kind == WS_BINARY) && closing < 2) sock_put(s, m.kind == WS_TEXT ? CAME_TEXT : CAME_BYTES, 0, m.data, m.len);
            else if (m.kind == WS_CLOSE) {
                if (!closing) { /* the same back */
                    unsigned char back[2] = {(unsigned char)(m.code >> 8), (unsigned char)m.code};
                    conn_write(c, say, ws_frame(say, WS_CLOSE, back, m.code == 1005 ? 0 : 2));
                }
                code = m.code, how = OVER_CLEAN, over = 1;
                snprintf(reason, sizeof(reason), "%s", (char *)m.data);
            }
            continue;
        }
        for (SockItem *i; !closing && !over && (i = sock_to_send(s));) {
            free(frame);
            frame = malloc(i->len + WS_FRAME_HEAD);
            over = !frame || conn_write(c, frame, ws_frame(frame, i->kind, i->data, i->len)) != 0;
            if (i->kind == WS_CLOSE) closing = 1, patience = uptime_ms() + 10000;
            mutex_lock(&s->lock);
            if (i->kind != WS_CLOSE) s->out_bytes -= i->len;
            mutex_unlock(&s->lock);
            free(i);
        }
        if (over || (closing && uptime_ms() > patience)) break;
        i64 n = 0;
        if (c->tls && tls_waiting(c->tls)) n = tls_read(c->tls, buf, 16384, 15000), n = n > 0 ? n : -1;
        else n = sock_wait(s, c, buf, 16384, closing ? 500 : 60000);
        if (n < 0) break;
        at = 0, have = (size_t)n;
    }
    free(frame);
    ws_reader_free(&reader);
    if (!s->gone) sock_over(s, code, reason, how);
}

/* EventSource: the text goes to the page as it comes (its lines are read by the script). */
static void sock_listen(Socket *s, Conn *c, char *buf, size_t have, int chunked) {
    unsigned long long left = 0;
    int stage = 0; /* of a chunk: 0 its length, 1 the rest of that line, 2 its bytes, 3 the line after them */
    int over = 0;
    while (!s->gone && !over) {
        size_t from = 0, out = 0;
        for (size_t i = 0; chunked && i < have && !over; i++) {
            char ch = buf[i];
            int d = hex_digit(ch);
            if (stage == 0 && d >= 0 && left < 1ull << 50) left = left * 16 + (unsigned)d;
            else if (stage < 2) {
                stage = 1;
                if (ch == '\n') over = left == 0, stage = 2;
            } else if (stage == 2) {
                size_t n = have - i < left ? have - i : (size_t)left;
                memmove(buf + out, buf + i, n);
                out += n, i += n - 1, left -= n;
                if (!left) stage = 3;
            } else if (ch == '\n') stage = 0;
        }
        if (!chunked) out = have;
        if (out > from) sock_put(s, CAME_BYTES, 0, buf, out);
        if (over) break;
        i64 n;
        do n = c->tls && tls_waiting(c->tls) ? tls_read(c->tls, buf, 16384, 15000) : sock_wait(s, c, buf, 16384, 60000);
        while (n == 0 && !s->gone);
        if (n <= 0) break;
        have = (size_t)n;
    }
}

static void sock_thread(void *arg) {
    Socket *s = arg;
    char *head = malloc(16384), *buf = malloc(16384 + 4), key[25], error[600] = "", why[200] = "";
    char url[2048];
    size_t have = 0;
    Conn c;
    int open = 0;
    strcpy(url, s->url);
    if (head && buf && !s->events) {
        ws_key(key);
        if (sock_ask(s, &c, url, key, head, buf, &have, error) == 0) {
            if (ws_accepted(head, key, why)) open = 1;
            else conn_close(&c), strcpy(error, why);
        }
        if (open && !s->gone) {
            char chosen[256] = "";
            ws_head_value(head, "Sec-WebSocket-Protocol", chosen, sizeof(chosen));
            s->state = SOCK_OPEN;
            sock_put(s, CAME_OPEN, 101, chosen, strlen(chosen));
            sock_talk(s, &c, buf, have);
        } else if (!open) sock_over(s, 1006, error, 0);
    } else if (head && buf) {
        int status = 0;
        for (int hops = 0; hops < 10; hops++) {
            char place[2048];
            if (sock_ask(s, &c, url, NULL, head, buf, &have, error) != 0) break;
            const char *space = strchr(head, ' ');
            status = space ? atoi(space + 1) : 0;
            open = 1;
            if (status < 301 || status > 308 || status == 304 || !ws_head_value(head, "Location", place, sizeof(place))) break;
            conn_close(&c), open = 0;
            char next[2048];
            resolve_url_part(url, place, next, sizeof(next));
            strcpy(url, next);
            status = 0;
        }
        char type[200] = "", coding[40] = "";
        int fine = 0;
        if (open) {
            NetJob *j = calloc(1, sizeof(NetJob)); /* (what other sites say is only for pages they allow) */
            ws_head_value(head, "Content-Type", type, sizeof(type)), ws_head_value(head, "Transfer-Encoding", coding, sizeof(coding));
            if (j) strcpy(j->from, s->from), j->with_cookies = s->with_cookies;
            fine = status == 200 && !strncasecmp(type, "text/event-stream", 17) && j && (strncasecmp(s->from, "http", 4) || same_origin(s->from, url) || cors_allows(j, head));
            free(j);
        }
        if (fine && !s->gone) {
            s->state = SOCK_OPEN;
            sock_put(s, CAME_OPEN, 200, url, strlen(url));
            sock_listen(s, &c, buf, have, !strncasecmp(coding, "chunked", 7));
        }
        if (!s->gone) sock_over(s, fine || !status ? 1006 : 1000, error, 0); /* (1000: asking again is of no use) */
    }
    if (open) conn_close(&c);
    free(head), free(buf);
    s->state = SOCK_OVER;
    thread_exit();
}

/* ---------------------------------------------------------------- for scripts */

static Socket *sock_of(int id) {
    for (Socket *s = sockets; s; s = s->next) if (s->id == id && s->realm == my_realm_id() && !s->gone) return s;
    return NULL;
}
static void items_free(SockItem *i) {
    while (i) { SockItem *next = i->next; free(i); i = next; }
}
static void sock_wake(Socket *s) { /* (its lock is held) */
    if (!s->woken) s->woken = 1, fd_write(s->wake[1], "x", 1);
}
static void sock_drop(Socket *s) {
    mutex_lock(&s->lock);
    s->gone = 1;
    sock_wake(s);
    mutex_unlock(&s->lock);
}
static void sockets_sweep(void) {
    for (Socket **at = &sockets; *at;) {
        Socket *s = *at;
        if (!s->gone || s->state != SOCK_OVER) { at = &s->next; continue; }
        *at = s->next;
        if (s->tid >= 0) thread_join(s->tid);
        close(s->wake[0]), close(s->wake[1]);
        items_free(s->in), items_free(s->out);
        free(s->headers);
        free(s);
    }
}

/* __rdxSocket(url, header lines, an EventSource, with cookies, function): its number, or 0.
   The function gets (kind, text or bytes, code). */
NATIVE(rdx_socket) {
    UNUSED;
    JsStr *url, *head;
    int n = 0;
    *ret = v_num(0);
    TRY(to_string(ARG(0), &url));
    TRY(to_string(ARG(1), &head));
    sockets_sweep();
    for (Socket *s = sockets; s; s = s->next) n++;
    if (url->len >= 2048 || n >= SOCK_MOST || !is_callable(ARG(4)) || (to_boolean(ARG(2)) ? !fetch_allowed(url->s) : strncasecmp(url->s, "ws", 2) != 0)) return C_NORMAL;
    Socket *s = calloc(1, sizeof(Socket));
    if (!s) return C_NORMAL;
    if (pipe(s->wake) != 0) return free(s), C_NORMAL;
    s->id = ++net_last_id, s->realm = my_realm_id(), s->in_end = &s->in, s->out_end = &s->out;
    s->events = to_boolean(ARG(2)), s->with_cookies = to_boolean(ARG(3));
    strcpy(s->url, url->s);
    strncpy(s->from, current_url, sizeof(s->from) - 1);
    if (head->len) s->headers = copy_of(head->s, head->len);
    s->next = sockets, sockets = s;
    arr_push(net_callbacks, v_num(s->id));
    arr_push(net_callbacks, ARG(4));
    tls_prepare();
    s->tid = thread_create(sock_thread, s);
    if (s->tid < 0) sock_over(s, 1006, "no more threads", 0), s->state = SOCK_OVER;
    *ret = v_num(s->id);
    return C_NORMAL;
}

/* __rdxSocketSend(number, text or bytes, kind): how many bytes wait to be sent.
   Kind 8 closes it (two bytes for the code, then the reason); 0 only asks; -1: forget it. */
NATIVE(rdx_socket_send) {
    UNUSED;
    double id, kind;
    *ret = v_num(0);
    TRY(to_number(ARG(0), &id));
    TRY(to_number(ARG(2), &kind));
    Socket *s = sock_of((int)id);
    if (!s) return C_NORMAL;
    if (kind < 0) {
        net_take_callback(s->id);
        sock_drop(s);
        return C_NORMAL;
    }
    JsStr *b = NULL;
    if (kind > 0) TRY(bytes_of(ARG(1), &b));
    if (b && kind == WS_TEXT) b = utf8_clean(b->s, b->len);
    SockItem *i = b ? malloc(sizeof(SockItem) + (size_t)b->len + 1) : NULL;
    if (i) i->next = NULL, i->kind = (int)kind, i->len = (size_t)b->len, memcpy(i->data, b->s, (size_t)b->len);
    mutex_lock(&s->lock);
    if (i) {
        *s->out_end = i, s->out_end = &i->next;
        if (i->kind != WS_CLOSE) s->out_bytes += i->len;
        sock_wake(s);
    }
    *ret = v_num((double)s->out_bytes);
    mutex_unlock(&s->lock);
    return C_NORMAL;
}

/* ---------------------------------------------------------------- in the event loop */

/* Milliseconds until this realm should look again (-1: it has no connection). */
static int sockets_next(void) {
    int wait = -1, me = my_realm_id();
    for (Socket *s = sockets; s; s = s->next) {
        if (s->realm != me || s->gone) continue;
        if (s->in) return 0;
        if (s->state == SOCK_OPENING) wait = 4;
        else if (wait < 0) wait = uptime_ms() - socket_last < 2000 ? 4 : 20; /* (quiet ones cost little) */
    }
    return wait;
}

static void sockets_deliver(void) {
    int me = my_realm_id();
    if (!sockets) return;
    u64 began = uptime_ms();
    for (int guard = 0; guard < 500 && !js_navigate && uptime_ms() - began < 30; guard++) {
        Socket *s = sockets;
        while (s && !(s->realm == me && !s->gone && s->in)) s = s->next;
        if (!s) break;
        mutex_lock(&s->lock);
        SockItem *i = s->in;
        if (!(s->in = i->next)) s->in_end = &s->in;
        s->in_bytes -= i->len;
        mutex_unlock(&s->lock);
        socket_last = began;
        Value f = v_undef(), a[3] = {v_num(i->kind), v_undef(), v_num(i->code)};
        for (int k = 0; k + 1 < net_callbacks->alen; k += 2) if ((int)net_callbacks->arr[k].u.n == s->id) f = net_callbacks->arr[k + 1];
        if (i->kind == CAME_BYTES) {
            JsObj *b = buffer_new((int)i->len);
            if (b->extra_len == (int)i->len && i->len) memcpy(b->extra, i->data, i->len);
            a[1] = v_obj(b);
        } else {
            JsStr *t = str_new(i->data, (int)i->len);
            a[1] = v_str(i->kind == CAME_TEXT ? t : utf8_clean(t->s, t->len));
        }
        if (i->kind == CAME_CLOSE) net_take_callback(s->id), sock_drop(s);
        free(i);
        if (is_callable(f) && js_call_toplevel(f, v_undef(), a, 3, NULL) != 0) js_errors++;
        run_microtasks();
    }
    sockets_sweep();
}

static void sockets_page_end(void) {
    for (Socket *s = sockets; s; s = s->next) if (s->realm == my_realm_id()) sock_drop(s);
}
static void sockets_page_start(JsObj *w) {
    define_method(w, "__rdxSocket", rdx_socket, 5, 0);
    define_method(w, "__rdxSocketSend", rdx_socket_send, 3, 0);
}
