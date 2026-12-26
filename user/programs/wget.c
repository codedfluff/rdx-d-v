/* wget - fetch a web page or file over HTTP or HTTPS.
   Usage: wget <url> [file]
     wget http://example.com/              print the page
     wget https://example.com/ page.html   save it as page.html */
#include "fetch.h"

int main(int argc, char **argv) {
    if (argc < 2) {
        eprintf("usage: wget <url> [file]\n");
        return 1;
    }
    fetched got;
    char why[200], url[2100];
    snprintf(url, sizeof(url), "%s%s", strstr(argv[1], "://") ? "" : "http://", argv[1]);
    if (fetch(url, &got, why) != 0) {
        eprintf("wget: %s\n", why);
        if (strstr(why, "untrusted certificate"))
            eprintf("      (to download anyway, without knowing who you are talking to: set TLS_INSECURE=1)\n");
        return 1;
    }
    if (argc > 2) {
        printf("%s\n", got.status);
        if (got.security[0]) printf("connection: %s\n", got.security);
        if (got.code != 200) return 1;
        if (file_write(argv[2], got.body, got.len) != 0) {
            eprintf("wget: could not save %s: %s\n", argv[2], last_error());
            return 1;
        }
        printf("saved %lld bytes as %s\n", (i64)got.len, argv[2]);
    } else {
        flush();
        fd_write(1, got.body, got.len);
    }
    return got.code == 200 ? 0 : 1;
}
