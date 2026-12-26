/* fetch.h - a file from the web, in one piece (wget and pkg; the browser
   has its own way, which keeps connections and caches). */
#pragma once
#include "rdx.h"

typedef struct {
    unsigned char *body; /* malloc'd, with a 0 after it */
    size_t len;
    int code;            /* 200: fine */
    char status[80];     /* "HTTP/1.0 200 OK" */
    char security[256];  /* how it was encrypted; empty for http */
} fetched;

#define FETCH_MOST (256u << 20)
/* Get it, going where the server sends us (but not from https to http).
   0 if a whole answer came, whatever its code; -1 with the reason in why. */
int fetch(const char *url, fetched *out, char why[200]);
