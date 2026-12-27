/* websocket.h - WebSocket (RFC 6455): a connection to a web server over which
   both sides send messages whenever they like. For programs:

       char why[200];
       websocket *w = websocket_open("wss://example.com/chat", NULL, why);
       websocket_send(w, WS_TEXT, "hello", 5);
       ws_message m;
       while (websocket_next(w, &m, 15000) == 1) ... m.data, m.len ...
       websocket_close(w, 1000, "");

   The parts below it (requests, frames) are for who keeps connections in a
   way of their own, as the browser does. */
#pragma once
#include "rdx.h"

enum { WS_MORE = 0, WS_TEXT = 1, WS_BINARY = 2, WS_CLOSE = 8, WS_PING = 9, WS_PONG = 10 };

typedef struct {
    int kind;            /* WS_... */
    unsigned char *data; /* a 0 comes after it; until the next message is asked for */
    size_t len;
    int code;            /* WS_CLOSE: why (1005: it was not said); data is the reason in words */
} ws_message;

typedef struct websocket websocket;
/* headers: more lines for the request ("Origin: ...\r\n"), or NULL. NULL on
   failure, with the reason. */
websocket *websocket_open(const char *url, const char *headers, char why[200]);
int websocket_send(websocket *w, int kind, const void *data, size_t len); /* 0, or -1: the connection is gone */
/* 1: a message (pings are answered here, and are not told of); 0: none came
   in time; -1: the connection has ended or broken. After WS_CLOSE: -1. */
int websocket_next(websocket *w, ws_message *m, int timeout_ms);
int websocket_fd(const websocket *w); /* for poll(); something may wait here already: ask websocket_next(w, &m, 0) first */
void websocket_close(websocket *w, int code, const char *reason);

/* ---- the parts ---- */

/* ws:// and wss:// (http:// and https:// too): 0, or -1 if it is none. */
int ws_address(const char *url, int *secure, char host[256], int *port, char *path, size_t path_max);
void ws_key(char out[25]);      /* a new one for each request */
/* The request; its length, or 0 if it does not fit. */
size_t ws_request(char *out, size_t max, const char *host, int port, int secure, const char *path, const char *key, const char *headers);
/* Does the server's answer (its lines, ended by an empty one) take us up on it? */
int ws_accepted(const char *head, const char *key, char why[200]);
int ws_head_value(const char *head, const char *name, char *out, size_t max); /* 1 if there is one */

#define WS_FRAME_HEAD 14
/* A message as one masked frame. out has room for len + WS_FRAME_HEAD bytes; the frame's length. */
size_t ws_frame(unsigned char *out, int kind, const void *data, size_t len);

typedef struct { /* what comes in; begins as all zeros */
    unsigned char head[WS_FRAME_HEAD];
    int have, control_have;
    int kind;            /* of the message its parts belong to */
    unsigned char *data;
    size_t len, cap, most; /* most: longer messages are refused (0: 64 MB) */
    unsigned long long left; /* of the frame that is being read */
    int inside, done;
    unsigned char control[126];
} ws_reader;
/* Read on. *used: how many bytes were taken; ask again with the rest.
   1: *m is a message; 0: more bytes are needed; -1: the server breaks the
   rules (m->code: what to close with). */
int ws_read(ws_reader *r, const unsigned char *data, size_t len, size_t *used, ws_message *m);
void ws_reader_free(ws_reader *r);
int ws_utf8_ok(const unsigned char *s, size_t len);
