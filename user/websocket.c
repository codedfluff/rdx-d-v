/* websocket.c - see websocket.h */
#include "websocket.h"
#include "tls.h"

/* ---------------------------------------------------------------- the greeting */

static unsigned turn(unsigned v, int by) { return v << by | v >> (32 - by); }
/* SHA-1 of a short text: only to see that the server knows the protocol. */
static void sha1_short(const char *text, unsigned char out[20]) {
    unsigned h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    unsigned char block[128] = {0};
    size_t n = strlen(text), blocks = (n + 8) / 64 + 1;
    if (blocks > 2) n = 0, blocks = 1;
    memcpy(block, text, n);
    block[n] = 0x80;
    for (int i = 0; i < 4; i++) block[blocks * 64 - 1 - (size_t)i] = (unsigned char)(n * 8 >> 8 * i);
    for (size_t b = 0; b < blocks; b++) {
        unsigned w[80], s[5];
        for (int i = 0; i < 16; i++) w[i] = (unsigned)block[b * 64 + (size_t)i * 4] << 24 | (unsigned)block[b * 64 + (size_t)i * 4 + 1] << 16 | (unsigned)block[b * 64 + (size_t)i * 4 + 2] << 8 | block[b * 64 + (size_t)i * 4 + 3];
        for (int i = 16; i < 80; i++) w[i] = turn(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        memcpy(s, h, sizeof(s));
        for (int i = 0; i < 80; i++) {
            unsigned f = i < 20 ? (s[1] & s[2]) | (~s[1] & s[3]) : i < 40 ? s[1] ^ s[2] ^ s[3] : i < 60 ? (s[1] & s[2]) | (s[1] & s[3]) | (s[2] & s[3]) : s[1] ^ s[2] ^ s[3];
            unsigned k = i < 20 ? 0x5A827999 : i < 40 ? 0x6ED9EBA1 : i < 60 ? 0x8F1BBCDC : 0xCA62C1D6, t = turn(s[0], 5) + f + s[4] + k + w[i];
            s[4] = s[3], s[3] = s[2], s[2] = turn(s[1], 30), s[1] = s[0], s[0] = t;
        }
        for (int i = 0; i < 5; i++) h[i] += s[i];
    }
    for (int i = 0; i < 20; i++) out[i] = (unsigned char)(h[i / 4] >> (24 - i % 4 * 8));
}

static void base64_short(const unsigned char *in, int n, char *out) {
    static const char DIGITS[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (int i = 0; i < n; i += 3) {
        unsigned v = (unsigned)in[i] << 16 | (i + 1 < n ? (unsigned)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        *out++ = DIGITS[v >> 18], *out++ = DIGITS[v >> 12 & 63];
        *out++ = i + 1 < n ? DIGITS[v >> 6 & 63] : '=', *out++ = i + 2 < n ? DIGITS[v & 63] : '=';
    }
    *out = 0;
}

void ws_key(char out[25]) {
    unsigned char raw[16];
    getrandom(raw, sizeof(raw));
    base64_short(raw, 16, out);
}

int ws_address(const char *url, int *secure, char host[256], int *port, char *path, size_t path_max) {
    const char *at = strstr(url, "://");
    size_t n = at ? (size_t)(at - url) : 0;
    if ((n == 3 && !strncasecmp(url, "wss", 3)) || (n == 5 && !strncasecmp(url, "https", 5))) *secure = 1;
    else if ((n == 2 && !strncasecmp(url, "ws", 2)) || (n == 4 && !strncasecmp(url, "http", 4))) *secure = 0;
    else return -1;
    at += 3;
    n = strcspn(at, ":/?#");
    if (!n || n > 255) return -1;
    memcpy(host, at, n), host[n] = 0;
    for (const char *p = host; *p; p++) if (*p <= ' ' || *p == '@' || *p == 127) return -1;
    at += n;
    *port = *secure ? 443 : 80;
    if (*at == ':') {
        long long v = 0;
        for (at++; *at >= '0' && *at <= '9'; at++) if (v < 100000) v = v * 10 + (*at - '0');
        if (v < 1 || v > 65535 || (*at && !strchr("/?#", *at))) return -1;
        *port = (int)v;
    }
    size_t k = 0;
    if (*at != '/') path[k++] = '/';
    for (; *at && *at != '#'; at++) {
        unsigned char c = (unsigned char)*at;
        if (k + 4 >= path_max) return -1;
        if (c <= ' ' || c >= 127) snprintf(path + k, 4, "%%%02X", c), k += 3;
        else path[k++] = (char)c;
    }
    path[k] = 0;
    return 0;
}

size_t ws_request(char *out, size_t max, const char *host, int port, int secure, const char *path, const char *key, const char *headers) {
    char named[24] = "";
    if (port != (secure ? 443 : 80)) snprintf(named, sizeof(named), ":%d", port);
    size_t need = strlen(path) + strlen(host) + strlen(headers ? headers : "") + 200;
    if (need > max) return 0;
    snprintf(out, max, "GET %s HTTP/1.1\r\nHost: %s%s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n%s\r\n", path, host, named, key, headers ? headers : "");
    return strlen(out);
}

int ws_head_value(const char *head, const char *name, char *out, size_t max) {
    size_t n = strlen(name);
    for (const char *line = strchr(head, '\n'); line; line = strchr(line, '\n')) {
        line++;
        if (strncasecmp(line, name, n) || line[n] != ':') continue;
        line += n + 1;
        while (*line == ' ' || *line == '\t') line++;
        size_t k = strcspn(line, "\r\n");
        while (k && (line[k - 1] == ' ' || line[k - 1] == '\t')) k--;
        if (k >= max) return 0;
        memcpy(out, line, k), out[k] = 0;
        return 1;
    }
    return 0;
}

static int has_word(const char *list, const char *word) { /* one of a list with commas */
    size_t n = strlen(word);
    for (const char *p = list; *p;) {
        while (*p == ' ' || *p == ',' || *p == '\t') p++;
        size_t k = strcspn(p, ", \t");
        if (k == n && !strncasecmp(p, word, n)) return 1;
        p += k;
    }
    return 0;
}

int ws_accepted(const char *head, const char *key, char why[200]) {
    char v[256], full[80], want[32];
    unsigned char sum[20];
    const char *status = strchr(head, ' ');
    if (strncmp(head, "HTTP/1.", 7) || !status) return snprintf(why, 200, "this is not an answer of a web server"), 0;
    if (atoi(status + 1) != 101) return snprintf(why, 200, "the server answered %d", atoi(status + 1)), 0;
    if (!ws_head_value(head, "Upgrade", v, sizeof(v)) || !has_word(v, "websocket")) return snprintf(why, 200, "the server does not say it speaks WebSocket"), 0;
    if (!ws_head_value(head, "Connection", v, sizeof(v)) || !has_word(v, "upgrade")) return snprintf(why, 200, "the server did not change the connection"), 0;
    snprintf(full, sizeof(full), "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key);
    sha1_short(full, sum);
    base64_short(sum, 20, want);
    if (!ws_head_value(head, "Sec-WebSocket-Accept", v, sizeof(v)) || strcmp(v, want)) return snprintf(why, 200, "the server's proof (Sec-WebSocket-Accept) is wrong"), 0;
    if (ws_head_value(head, "Sec-WebSocket-Extensions", v, sizeof(v)) && v[0]) return snprintf(why, 200, "the server uses an extension nobody asked for"), 0;
    return 1;
}

/* ---------------------------------------------------------------- frames */

size_t ws_frame(unsigned char *out, int kind, const void *data, size_t len) {
    size_t at = 2;
    out[0] = (unsigned char)(0x80 | kind);
    if (len < 126) out[1] = (unsigned char)(0x80 | len);
    else if (len < 65536) out[1] = 0x80 | 126, out[2] = (unsigned char)(len >> 8), out[3] = (unsigned char)len, at = 4;
    else {
        out[1] = 0x80 | 127;
        for (int i = 0; i < 8; i++) out[2 + i] = (unsigned char)((unsigned long long)len >> (56 - 8 * i));
        at = 10;
    }
    unsigned char mask[4];
    getrandom(mask, 4);
    memcpy(out + at, mask, 4), at += 4;
    const unsigned char *in = data;
    for (size_t i = 0; i < len; i++) out[at + i] = in[i] ^ mask[i & 3];
    return at + len;
}

int ws_utf8_ok(const unsigned char *s, size_t len) {
    for (size_t i = 0; i < len;) {
        unsigned c = s[i], more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : 9;
        if (more == 9 || i + more >= len + (more == 0)) return 0;
        for (unsigned k = 1; k <= more; k++) if ((s[i + k] & 0xC0) != 0x80) return 0;
        if ((c == 0xE0 && s[i + 1] < 0xA0) || (c == 0xED && s[i + 1] > 0x9F) || (c == 0xF0 && s[i + 1] < 0x90) || (c == 0xF4 && s[i + 1] > 0x8F)) return 0;
        i += more + 1;
    }
    return 1;
}

static int bad(ws_message *m, int code) { return m->kind = WS_CLOSE, m->code = code, -1; }

int ws_read(ws_reader *r, const unsigned char *data, size_t len, size_t *used, ws_message *m) {
    size_t at = 0;
    *used = 0;
    memset(m, 0, sizeof(*m));
    if (r->done) r->done = 0, r->kind = 0, r->len = 0; /* (the last message was taken) */
    for (;;) {
        if (!r->inside) {
            int need = 2;
            if (r->have >= 2) need = 2 + ((r->head[1] & 127) == 126 ? 2 : (r->head[1] & 127) == 127 ? 8 : 0);
            while (at < len && r->have < need) {
                r->head[r->have++] = data[at++];
                if (r->have == 2) need = 2 + ((r->head[1] & 127) == 126 ? 2 : (r->head[1] & 127) == 127 ? 8 : 0);
            }
            *used = at;
            if (r->have < need) return 0;
            int op = r->head[0] & 15, last = r->head[0] >> 7;
            unsigned long long size = r->head[1] & 127;
            if (size == 126) size = (unsigned long long)r->head[2] << 8 | r->head[3];
            else if (size == 127) for (size = 0, need = 2; need < 10; need++) size = size << 8 | r->head[need];
            if (r->head[0] & 0x70 || r->head[1] & 0x80) return bad(m, 1002); /* (extensions; a server does not mask) */
            if (op >= 8 ? op > 10 || !last || size > 125 : op > 2 || (op == 0) != (r->kind != 0)) return bad(m, 1002);
            if (op < 8 && size > (r->most ? r->most : 64u << 20) - r->len) return bad(m, 1009);
            if (op == 1 || op == 2) r->kind = op;
            if (op < 8 && r->len + size + 1 > r->cap) {
                size_t cap = r->len + (size_t)size + 1;
                if (cap < r->cap * 2) cap = r->cap * 2;
                unsigned char *bigger = realloc(r->data, cap);
                if (!bigger) return bad(m, 1009);
                r->data = bigger, r->cap = cap;
            }
            r->left = size, r->inside = 1, r->control_have = 0;
        }
        int op = r->head[0] & 15;
        size_t n = len - at;
        if (n > r->left) n = (size_t)r->left;
        if (op >= 8) memcpy(r->control + r->control_have, data + at, n), r->control_have += (int)n;
        else if (n) memcpy(r->data + r->len, data + at, n), r->len += n;
        at += n, r->left -= n, *used = at;
        if (r->left) return 0;
        r->inside = r->have = 0;
        if (op >= 8) {
            r->control[r->control_have] = 0;
            m->kind = op, m->data = r->control, m->len = (size_t)r->control_have;
            if (op != WS_CLOSE) return 1;
            if (m->len == 1) return bad(m, 1002);
            m->code = 1005;
            if (m->len >= 2) {
                int code = r->control[0] << 8 | r->control[1];
                if (code < 1000 || code > 4999 || (code > 1003 && code < 1007) || (code > 1014 && code < 3000)) return bad(m, 1002);
                m->code = code, m->data += 2, m->len -= 2;
                if (!ws_utf8_ok(m->data, m->len)) return bad(m, 1007);
            }
            return 1;
        }
        if (!(r->head[0] >> 7)) continue;
        r->data[r->len] = 0;
        if (r->kind == WS_TEXT && !ws_utf8_ok(r->data, r->len)) return bad(m, 1007);
        m->kind = r->kind, m->data = r->data, m->len = r->len;
        r->done = 1;
        return 1;
    }
}
void ws_reader_free(ws_reader *r) { free(r->data), memset(r, 0, sizeof(*r)); }

/* ---------------------------------------------------------------- for programs */

struct websocket {
    int fd, ended;
    tls_session *tls;
    ws_reader reader;
    unsigned char in[16384];
    size_t in_at, in_len;
};

static int put(websocket *w, const void *data, size_t len) { return w->tls ? tls_write(w->tls, data, len) : fd_write(w->fd, data, len) == (i64)len ? 0 : -1; }
/* More bytes: 1; none in time: 0; the end: -1. */
static int more(websocket *w, int timeout_ms) {
    u64 until = uptime_ms() + (u64)(timeout_ms < 0 ? 0 : timeout_ms);
    for (;;) {
        u64 now = uptime_ms();
        pollfd p = {w->fd, POLLIN, 0};
        int ready = w->tls && tls_waiting(w->tls) ? 1 : poll(&p, 1, timeout_ms < 0 ? -1 : now < until ? (int)(until - now) : 0);
        if (ready == EINTR) return 0;
        if (ready < 0) return -1;
        if (!ready) return 0;
        i64 n = w->tls ? tls_read(w->tls, w->in, sizeof(w->in), 15000) : read(w->fd, w->in, sizeof(w->in));
        if (n <= 0) return -1;
        w->in_at = 0, w->in_len = (size_t)n;
        return 1;
    }
}

static void gone(websocket *w) {
    if (w->tls) tls_close(w->tls);
    close(w->fd);
    ws_reader_free(&w->reader);
    free(w);
}

websocket *websocket_open(const char *url, const char *headers, char why[200]) {
    char host[256], key[25], reason[160], *room = malloc(16384);
    unsigned char ip[4];
    int secure, port;
    websocket *w = calloc(1, sizeof(websocket));
    size_t head = 0, n;
    if (!room || !w) { snprintf(why, 200, "out of memory"); goto failed; }
    w->fd = -1;
    if (ws_address(url, &secure, host, &port, room, 8192) != 0) { snprintf(why, 200, "not an address of a WebSocket: %.120s", url); goto failed; }
    if (net_resolve(host, ip) != 0) { snprintf(why, 200, "cannot find the address of %.150s", host); goto failed; }
    if ((w->fd = tcp_connect(ip, port)) < 0) { snprintf(why, 200, "could not connect to %.120s port %d", host, port); goto failed; }
    if (secure && !(w->tls = tls_connect(w->fd, host, reason))) { snprintf(why, 200, "the secure connection failed: %.150s", reason); goto failed; }
    ws_key(key);
    n = ws_request(room + 8192, 8192, host, port, secure, room, key, headers);
    if (!n || put(w, room + 8192, n) != 0) { snprintf(why, 200, "the request could not be sent"); goto failed; }
    for (;;) { /* the answer's lines */
        if (w->in_at == w->in_len && more(w, 15000) != 1) { snprintf(why, 200, "the server did not answer"); goto failed; }
        room[head++] = (char)w->in[w->in_at++];
        if (head >= 4 && !memcmp(room + head - 4, "\r\n\r\n", 4)) break;
        if (head == 16383) { snprintf(why, 200, "the server's answer is too long"); goto failed; }
    }
    room[head] = 0;
    if (!ws_accepted(room, key, why)) goto failed;
    free(room);
    return w;
failed:
    free(room);
    if (w && w->fd >= 0) gone(w);
    else free(w);
    return NULL;
}

int websocket_send(websocket *w, int kind, const void *data, size_t len) {
    unsigned char *frame = w->ended ? NULL : malloc(len + WS_FRAME_HEAD);
    if (!frame) return -1;
    int r = put(w, frame, ws_frame(frame, kind, data, len));
    free(frame);
    if (r) w->ended = 1;
    return r;
}

static void say_close(websocket *w, int code, const char *reason) {
    unsigned char body[125];
    size_t n = strlen(reason);
    if (n > 123) n = 123;
    body[0] = (unsigned char)(code >> 8), body[1] = (unsigned char)code;
    memcpy(body + 2, reason, n);
    websocket_send(w, WS_CLOSE, body, code == 1005 ? 0 : n + 2);
}

int websocket_next(websocket *w, ws_message *m, int timeout_ms) {
    if (w->ended) return -1;
    for (;;) {
        size_t used;
        int r = ws_read(&w->reader, w->in + w->in_at, w->in_len - w->in_at, &used, m);
        w->in_at += used;
        if (r < 0) return say_close(w, m->code, ""), w->ended = 1, -1;
        if (r && m->kind == WS_PING) { if (websocket_send(w, WS_PONG, m->data, m->len)) return -1; continue; }
        if (r && m->kind == WS_PONG) continue;
        if (r && m->kind == WS_CLOSE) say_close(w, m->code, ""), w->ended = 1;
        if (r) return 1;
        r = more(w, timeout_ms);
        if (r < 0) w->ended = 1;
        if (r != 1) return r;
    }
}

int websocket_fd(const websocket *w) { return w->fd; }

void websocket_close(websocket *w, int code, const char *reason) {
    if (!w) return;
    if (!w->ended) {
        ws_message m;
        say_close(w, code, reason);
        for (int i = 0; i < 50 && websocket_next(w, &m, 1000) == 1 && m.kind != WS_CLOSE; i++) (void)0; /* (its goodbye) */
    }
    gone(w);
}
