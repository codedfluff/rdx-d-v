/* fetch.c - a file from the web, in one piece (see fetch.h). */
#include "fetch.h"
#include "tls.h"

/* A header's value ("Name:" in any case), cut off at the end of its line; NULL without one. */
static char *header(char *head, const char *name, char *room, size_t max) {
    size_t n = strlen(name);
    for (char *line = strchr(head, '\n'); line; line = strchr(line, '\n')) {
        line++;
        if (strncasecmp(line, name, n) != 0) continue;
        line += n;
        while (*line == ' ' || *line == '\t') line++;
        size_t k = 0;
        for (; line[k] && line[k] != '\r' && line[k] != '\n'; k++)
            if (k + 1 >= max) return NULL;
        memcpy(room, line, k);
        room[k] = 0;
        return room;
    }
    return NULL;
}

/* One request. Where it leads on to is put in `next` (empty: nowhere). */
static int fetch_once(const char *url, fetched *out, char *next, size_t next_max, char why[200]) {
    next[0] = 0;
    int https = strncasecmp(url, "https://", 8) == 0;
    if (!https && strncasecmp(url, "http://", 7) != 0) return snprintf(why, 200, "not an http address: %.120s", url), -1;
    const char *at = url + (https ? 8 : 7);
    char host[256], named[270];
    size_t n = strcspn(at, "/:?#");
    if (!n || n >= sizeof(host)) return snprintf(why, 200, "there is no server in %.120s", url), -1;
    memcpy(host, at, n);
    host[n] = 0;
    at += n;
    int port = https ? 443 : 80;
    if (*at == ':') {
        port = atoi(at + 1);
        at += strcspn(at, "/?#");
    }
    if (port < 1 || port > 65535) return snprintf(why, 200, "a port is a number from 1 to 65535"), -1;
    snprintf(named, sizeof(named), port == (https ? 443 : 80) ? "%s" : "%s:%d", host, port);

    unsigned char ip[4];
    if (net_resolve(host, ip) != 0) return snprintf(why, 200, "cannot find the address of %.150s", host), -1;
    int fd = tcp_connect(ip, port);
    if (fd < 0) return snprintf(why, 200, "could not connect to %.120s (%d.%d.%d.%d) port %d", host, ip[0], ip[1], ip[2], ip[3], port), -1;
    tls_session *tls = NULL;
    if (https) {
        char reason[160];
        tls = tls_connect(fd, host, reason);
        if (!tls) {
            close(fd);
            return snprintf(why, 200, "the secure connection failed: %s", reason), -1;
        }
    }

    /* "Connection: close" makes the server end the connection after the answer. */
    size_t path_len = strcspn(at, "#"), room = path_len + strlen(named) + 160;
    char *request = malloc(room), *reply = NULL;
    size_t len = 0, cap = 0, head = 0;
    i64 length = -1;
    int fine = 0;
    if (!request) {
        snprintf(why, 200, "out of memory");
        goto done;
    }
    snprintf(request, room, "GET %s%.*s HTTP/1.0\r\nHost: %s\r\nUser-Agent: rdx\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n",
             *at == '/' ? "" : "/", (int)path_len, at, named);
    if (tls ? tls_write(tls, request, strlen(request)) != 0 : fd_write(fd, request, strlen(request)) < 0) {
        snprintf(why, 200, "the connection was lost while asking");
        goto done;
    }
    for (;;) {
        if (len + 65537 > cap) {
            char *more = cap > FETCH_MOST ? NULL : realloc(reply, cap = 2 * cap + 131072);
            if (!more) {
                snprintf(why, 200, "it is too large");
                goto done;
            }
            reply = more;
        }
        i64 got = tls ? tls_read(tls, reply + len, 65536, 15000) : read(fd, reply + len, 65536);
        if (got <= 0) break;
        len += (size_t)got;
        reply[len] = 0;
        if (!head) {
            char *end = strstr(reply, "\r\n\r\n");
            if (end) {
                char number[24], *text;
                head = (size_t)(end - reply) + 4;
                end[2] = 0; /* (the headers are text of their own now) */
                text = header(reply, "Content-Length:", number, sizeof(number));
                for (length = text && *text >= '0' && *text <= '9' ? 0 : -1; text && *text >= '0' && *text <= '9' && length < 1ll << 50; text++)
                    length = length * 10 + (*text - '0');
            }
        }
        if (head && length >= 0 && len - head >= (size_t)length) break;
    }
    if (!head || strncmp(reply, "HTTP/", 5) != 0) {
        snprintf(why, 200, "the server did not send a valid HTTP reply (%d bytes received)", (int)len);
        goto done;
    }
    if (length >= 0 && len - head < (size_t)length) {
        snprintf(why, 200, "the connection was lost after %lld of %lld bytes", (i64)(len - head), length);
        goto done;
    }
    out->len = length >= 0 ? (size_t)length : len - head;
    snprintf(out->status, sizeof(out->status), "%.*s", (int)strcspn(reply, "\r\n"), reply);
    const char *code = strchr(out->status, ' ');
    out->code = code ? atoi(code + 1) : 0;
    if (out->code >= 301 && out->code <= 308 && out->code != 304) header(reply, "Location:", next, next_max);
    out->security[0] = 0;
    if (tls) tls_describe(tls, out->security, sizeof(out->security));
    memmove(reply, reply + head, out->len);
    reply[out->len] = 0;
    out->body = (unsigned char *)reply;
    reply = NULL;
    fine = 1;
done:
    if (tls) tls_close(tls);
    close(fd);
    free(request);
    free(reply);
    return fine ? 0 : -1;
}

int fetch(const char *url, fetched *out, char why[200]) {
    char now[2048], next[2048];
    memset(out, 0, sizeof(*out));
    if (strlen(url) >= sizeof(now)) return snprintf(why, 200, "that address is too long"), -1;
    for (const char *p = url; *p; p++)
        if ((unsigned char)*p <= 32) return snprintf(why, 200, "there is a space in that address"), -1;
    strcpy(now, url);
    for (int hops = 0; hops < 8; hops++) {
        if (fetch_once(now, out, next, sizeof(next), why) != 0) return -1;
        if (!next[0]) return 0;
        free(out->body);
        out->body = NULL;
        int https = strncasecmp(now, "https://", 8) == 0;
        for (const char *p = next; *p; p++)
            if ((unsigned char)*p <= 32) return snprintf(why, 200, "the server sent us to an address with a space"), -1;
        if (next[0] == '/' && next[1] != '/') { /* (another place on the same server) */
            char *path = now + (https ? 8 : 7);
            path += strcspn(path, "/?#");
            if ((size_t)(path - now) + strlen(next) >= sizeof(now)) return snprintf(why, 200, "that address is too long"), -1;
            strcpy(path, next);
        } else if (strstr(next, "://")) {
            if (https && strncasecmp(next, "https://", 8) != 0) return snprintf(why, 200, "the server sent us on without encryption"), -1;
            strcpy(now, next);
        } else return snprintf(why, 200, "the server sent us to %.100s, which is not understood", next), -1;
    }
    return snprintf(why, 200, "the server keeps sending us somewhere else"), -1;
}
