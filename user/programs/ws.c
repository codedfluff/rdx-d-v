/* ws - talk with a web server over a WebSocket.
   Usage: ws [-n COUNT] [-q] <url> [message...]
     ws wss://example.com/chat          what you type is sent, line by line; what comes is shown
     ws -n 1 ws://host:8000/ hello      send "hello", show one answer, and end
     -q                                 only the messages: nothing about the connection */
#include "websocket.h"

int main(int argc, char **argv) {
    int at = 1, quiet = 0, wanted = -1, code = 0;
    for (; at < argc && argv[at][0] == '-' && argv[at][1]; at++) {
        if (!strcmp(argv[at], "-q")) quiet = 1;
        else if (!strcmp(argv[at], "-n") && at + 1 < argc) wanted = atoi(argv[++at]);
        else at = argc;
    }
    if (at >= argc) {
        eprintf("usage: ws [-n count] [-q] <url> [message...]\n");
        return 1;
    }
    char why[200], line[4096];
    websocket *w = websocket_open(argv[at], NULL, why);
    if (!w) {
        eprintf("ws: %s\n", why);
        return 1;
    }
    if (!quiet) eprintf("connected%s\n", at + 1 < argc ? "" : "; Ctrl+D ends it");
    for (int i = at + 1; i < argc; i++) websocket_send(w, WS_TEXT, argv[i], strlen(argv[i]));
    int typing = at + 1 >= argc;
    size_t have = 0;
    while (wanted) {
        ws_message m;
        int r = websocket_next(w, &m, 0);
        if (r < 0) {
            eprintf("ws: the connection broke\n");
            code = 1;
            break;
        }
        if (r && m.kind == WS_CLOSE) {
            if (!quiet) eprintf("closed by the server: %d %s\n", m.code, (char *)m.data);
            break;
        }
        if (r) {
            if (m.kind == WS_TEXT) fd_write(1, m.data, m.len), fd_write(1, "\n", 1);
            else if (quiet) fd_write(1, m.data, m.len);
            else printf("(%lld bytes)\n", (i64)m.len), flush();
            if (wanted > 0) wanted--;
            continue;
        }
        pollfd p[2] = {{websocket_fd(w), POLLIN, 0}, {0, POLLIN, 0}};
        if (poll(p, typing ? 2 : 1, 60000) < 0) break; /* (Ctrl+C) */
        if (!typing || !p[1].revents) continue;
        i64 n = read(0, line + have, sizeof(line) - have);
        if (n <= 0) { /* the end of what is sent; the answers may still come */
            if (have) websocket_send(w, WS_TEXT, line, have);
            typing = 0;
            if (wanted < 0) break;
            continue;
        }
        have += (size_t)n;
        for (;;) {
            char *end = memchr(line, '\n', have);
            if (!end && have < sizeof(line)) break;
            size_t len = end ? (size_t)(end - line) : have;
            websocket_send(w, WS_TEXT, line, len && line[len - 1] == '\r' ? len - 1 : len);
            size_t gone = end ? len + 1 : have;
            memmove(line, line + gone, have - gone);
            have -= gone;
        }
    }
    websocket_close(w, 1000, "");
    return code;
}
