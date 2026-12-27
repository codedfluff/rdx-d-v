/* browser - a web browser.

   Pages come over HTTP and HTTPS (tls.c; compressed replies are unpacked
   by inflate.c) or from files. They are parsed into a document tree
   (web/dom.c), styled by their CSS (web/css.c, web/cascade.c), laid out
   (web/layout.c: block flow, floats, inline boxes, flexbox, grid, tables,
   positioning) and drawn (web/paint.c), with PNG, JPEG and GIF pictures
   (image.c) and working forms.

   In the window: click the address bar (or Ctrl+L), type an address or what
   to search for, Enter. The buttons beside it go back (Backspace), forward,
   load the page again (Ctrl+R) and go home. Tabs: Ctrl+T or + makes one,
   Ctrl+W, a middle click or its x closes one, Ctrl+Shift+T brings it back,
   Ctrl+Tab and Ctrl+1 to 9 go to another. The star (Ctrl+D) keeps a page
   as a bookmark, shown in a bar under the address (Ctrl+Shift+B: not); the
   button with three lines (Ctrl+Shift+O) lists them and the pages visited; Ctrl or the middle button with a
   link opens it in a tab behind this one. The bar at the bottom says where
   the link under the pointer leads; the padlock is there when the site
   proved who it is over an encrypted connection. Scroll with the arrows, Page Up/Down, Space,
   Home/End or the scroll bar. Click links, buttons, checkboxes; click a
   text field and type; Enter in a field submits its form; Tab moves to the
   next field.

   Usage: browser [address]          open a window (default: home.html)
          browser --dump <address>   print the page as text (for scripts) */
#include "gui.h"
#include "image.h"
#include "inflate.h"
#include "brotli.h"
#include "fileops.h"
#include "tls.h"
#include "ui.h"
char **folder_names(const char *path, int *count); /* (tools.c) */
#include "media/player.h"

/* The page code keeps its statics in the realm sections (web/realm.c):
   every frame and worker has its own copy. The networking is shared. */
#include "web/woff2.c"
#include "web/font.c"
#pragma clang section bss=".rlmb$m" data=".rlmd$m"
#include "web/dom.c"
#include "web/css.c"
#include "web/cascade.c"
#include "web/layout.c"
#include "web/paint.c"
#pragma clang section bss="" data=""
#include "web/cookies.c"
#include "web/fetch.c"
#pragma clang section bss=".rlmb$m" data=".rlmd$m"
#pragma clang section bss="" data=""
/* What is to happen to the tabs, asked for while a page may be running or
   loading; done between tasks (tabs_work). */
enum { TAB_OPEN = 1, TAB_OPEN_BEHIND, TAB_SHOW, TAB_CLOSE, TAB_REOPEN };
static void tab_ask(int what, int tab, const char *url);
static int user_clicking; /* scripts running now do so because of a click */
static u64 user_clicked;  /* when that was */
#pragma clang section bss=".rlmb$m" data=".rlmd$m"
#include "web/js_core.c"
#include "web/js_regex.c"
#include "web/js_parse.c"
#include "web/js_bigint.c"
#include "web/js_eval.c"
#include "web/js_lib.c"
#include "web/js_prelude.c"
#include "web/js_dom.c"
static int my_realm_id(void); /* (realm.c) */
#include "web/js_elements.c"
#include "web/net.c"
#include "web/js_coro.c"
#include "web/svg.c"
#pragma clang section bss="" data=""
#include "web/realm.c"
#pragma clang section bss=".rlmb$m" data=".rlmd$m"
#include "web/js_frames.c"
#pragma clang section bss="" data=""
#include "web/video.c"
#include "web/download.c"
#include "web/places.c"
#pragma clang section bss=".rlmb$m" data=".rlmd$m"

#pragma clang section bss="" data=""
static int win_w = 820, win_h = 628; /* the window's size (it can be resized) */
#pragma clang section bss=".rlmb$m" data=".rlmd$m"
#define W win_w
#define H win_h
#define TABS_H 34
#define MARKS_H 28
#pragma clang section bss="" data=""
static int marks_h; /* the bar of bookmarks: MARKS_H, or 0 (for all tabs) */
#pragma clang section bss=".rlmb$m" data=".rlmd$m"
#define BAR (TABS_H + 44 + marks_h)
#define STATUS_H 24
#define STATUS (STATUS_H + shelf_h) /* (with the strip of downloads above it) */
#define SCROLLBAR 12
#define PAGE_W (W - SCROLLBAR)
#define PAGE_ROOM unzoomed(PAGE_W) /* the same in the page's own pixels (as view_height) */
#define HOME "/home.html"
#define MAX_IMAGES 60

#define C_TEXT 0x1C2030
#define C_DIM 0x6A7287

static char page_title[128];
static char status_text[200];
static char page_security[256];
static int scroll; /* (each frame scrolls on its own) */

/* ================================================================ loading a page */

static char *data_url(const char *url, size_t *len, char *type, int type_max);

/* Fonts the page's layout asked for (@font-face): fetched now. Returns how
   many came (the page is then laid out again). */
static int load_web_fonts(void) {
    int got = 0;
    for (int i = 0; i < web_font_count; i++) {
        WebFont *w = &web_fonts[i];
        if (!w->wanted || w->state) continue;
        w->state = -1;
        unsigned char *bytes = NULL;
        size_t len = 0;
        if (!strncasecmp(w->url, "data:", 5)) {
            char type[64];
            bytes = (unsigned char *)data_url(w->url, &len, type, sizeof(type));
        } else {
            char url[URL_MAX], error[400];
            Fetched f;
            resolve_url(base_url, w->url, url, sizeof(url));
            if (fetch_url(url, NULL, &f, error) == 0) {
                bytes = (unsigned char *)f.body;
                len = f.len;
            } else if (getenv("BROWSER_TIMING")) printf("[font] %s: %s\n", url, error);
        }
        int ok = bytes ? web_font_install(i, bytes, len) : 0;
        got += ok;
        if (getenv("BROWSER_TIMING")) printf("[font] %s (%s%s): %s\n", w->family, w->bold ? "bold " : "", w->italic ? "italic" : "", ok ? "loaded" : "not usable");
    }
    return got;
}

static int web_font_arrived(int i, Fetched *f) {
    int ok = f && i < web_font_count ? web_font_install(i, (unsigned char *)f->body, f->len) : 0;
    if (getenv("BROWSER_TIMING") && i < web_font_count) printf("[font] %s: %s\n", web_fonts[i].family, ok ? "loaded" : "not usable");
    return ok;
}

/* The same, behind the page's back: it shows with other fonts until they come. */
static void web_fonts_look(void) {
    for (int i = 0; i < web_font_count; i++) {
        WebFont *w = &web_fonts[i];
        if (!w->wanted || w->state) continue;
        w->state = -1;
        if (!strncasecmp(w->url, "data:", 5)) {
            char type[64];
            size_t len = 0;
            unsigned char *bytes = (unsigned char *)data_url(w->url, &len, type, sizeof(type));
            if (bytes && web_font_install(i, bytes, len)) dom_dirty = 1;
        } else {
            char url[2048];
            resolve_url(base_url, w->url, url, sizeof(url));
            css_picture_wanted(url, i, FOR_FONT);
        }
    }
}

/* Pictures for styles (backgrounds, masks), by address: many elements share one. */
typedef struct {
    char *url;
    unsigned long long sum;
    image *img;       /* NULL: failed, or still coming */
    int coming;
    int nat_w, nat_h; /* its own size (an SVG is drawn bigger, to stay sharp) */
} CssPicture;
static CssPicture *css_pictures;
static int css_picture_count, css_picture_cap;

static void css_pictures_clear(void) {
    for (int i = 0; i < css_picture_count; i++) {
        if (css_pictures[i].img) {
            scaled_forget(css_pictures[i].img);
            image_free(css_pictures[i].img);
            free(css_pictures[i].img);
        }
        free(css_pictures[i].url);
    }
    css_picture_count = 0;
}

/* data:[type][;base64],payload -> its bytes (malloc'd), or NULL. */
static char *data_url(const char *url, size_t *len, char *type, int type_max) {
    const char *comma = strchr(url, ',');
    if (strncasecmp(url, "data:", 5) || !comma) return NULL;
    int t = 0, base64 = 0;
    for (const char *p = url + 5; p < comma; p++) {
        if (*p == ';') {
            base64 |= !strncasecmp(p, ";base64", 7);
            break;
        }
        if (t < type_max - 1) type[t++] = *p;
    }
    type[t] = 0;
    for (const char *p = url + 5; p < comma; p++) base64 |= !strncasecmp(p, ";base64", 7);
    size_t in = strlen(comma + 1);
    char *out = malloc(in + 1);
    if (!out) return NULL;
    size_t n = 0;
    const char *p = comma + 1;
    if (base64) {
        unsigned bits = 0;
        int have = 0;
        for (; *p; p++) {
            int c = *p, v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
                          : c == '+' || c == '-' ? 62 : c == '/' || c == '_' ? 63 : -1;
            if (c == '%' && p[1] == '3' && (p[2] == 'D' || p[2] == 'd')) break; /* %3D: = */
            if (v < 0) continue;
            bits = bits << 6 | (unsigned)v;
            have += 6;
            if (have >= 8) {
                have -= 8;
                out[n++] = (char)(bits >> have & 255);
            }
        }
    } else {
        for (; *p; p++) {
            if (*p == '%' && hex_digit(p[1]) >= 0 && hex_digit(p[2]) >= 0) {
                out[n++] = (char)(hex_digit(p[1]) * 16 + hex_digit(p[2]));
                p += 2;
            } else out[n++] = *p;
        }
    }
    out[n] = 0;
    *len = n;
    return out;
}

/* The first url(...) in a value, as an address. */
static int css_url(const char *v, char *out, int max) {
    const char *u = strstr(v, "url(");
    if (!u) return 0;
    u += 4;
    while (is_space(*u)) u++;
    char quote = *u == '"' || *u == '\'' ? *u++ : 0;
    int n = 0;
    while (*u && (quote ? *u != quote : (*u != ')' && !is_space(*u))) && n < max - 1) out[n++] = *u++;
    out[n] = 0;
    return n > 0;
}

/* A picture from bytes: SVG drawn at its own size, else PNG / JPEG / GIF. */
static int picture_nat_w, picture_nat_h; /* the last picture_from's own size */

static void picture_natural(const image *img, int *w, int *h) {
    *w = img->width;
    *h = img->height;
    for (int i = 0; i < css_picture_count; i++)
        if (css_pictures[i].img == img && css_pictures[i].nat_w > 0) {
            *w = css_pictures[i].nat_w;
            *h = css_pictures[i].nat_h;
        }
}

static image *picture_from(const char *body, size_t len, const char *type) {
    image *img = malloc(sizeof(image));
    if (!img || len > MAX_IMAGE_BYTES) {
        free(img);
        return NULL;
    }
    char why[96];
    int nw, nh;
    if (looks_like_svg(body, len, type)) {
        if (svg_render_text(body, (int)len, 0, 0, 0x000000, img, &nw, &nh) == 0) {
            picture_nat_w = nw;
            picture_nat_h = nh;
            int big = nw > nh ? nw : nh;
            if (big > 0 && big < 256) { /* a small drawing: again at 256 px, so it stays sharp when enlarged */
                image sharp;
                if (svg_render_text(body, (int)len, nw * 256 / big, nh * 256 / big, 0x000000, &sharp, &nw, &nh) == 0) {
                    image_free(img);
                    *img = sharp;
                }
            }
            return img;
        }
    } else if (image_decode((const unsigned char *)body, len, img, why) == 0) {
        picture_nat_w = img->width;
        picture_nat_h = img->height;
        return img;
    }
    free(img);
    return NULL;
}

static unsigned page_epoch;

/* Fetch a picture (or take it from those already coming): 1 if it came.
   A connection may break once, and a page would then miss the picture for
   good, so a failed one is asked for once more; but not for ever on a page
   whose server does not answer. */
static int fetch_picture(char *url, PrefetchSet *pictures, Fetched *f, char *error) {
    static unsigned page;
    static int gone; /* pictures of this page that failed twice */
    if (page != page_epoch) {
        page = page_epoch;
        gone = 0;
    }
    int taken = prefetch_take(pictures, url, f);
    if (taken == 1 || (taken == 0 && fetch_url(url, NULL, f, error) == 0)) return 1;
    if (gone >= 3) return 0;
    if (fetch_url(url, NULL, f, error) == 0) return 1;
    gone++;
    return 0;
}

static unsigned long long text_sum(unsigned long long h, const char *s, int n);

static int css_picture_find(const char *url) {
    unsigned long long sum = text_sum(0, url, (int)strlen(url));
    for (int i = 0; i < css_picture_count; i++)
        if (css_pictures[i].sum == sum && !strcmp(css_pictures[i].url, url)) return i;
    return -1;
}

static int css_picture_new(const char *url) {
    if (!grow((void **)&css_pictures, &css_picture_cap, css_picture_count + 1, sizeof(CssPicture))) return -1;
    CssPicture *p = &css_pictures[css_picture_count];
    memset(p, 0, sizeof(*p));
    if (!(p->url = copy_of(url, (int)strlen(url)))) return -1;
    p->sum = text_sum(0, url, (int)strlen(url));
    return css_picture_count++;
}

static void css_picture_set(int i, image *img) {
    css_pictures[i].coming = 0;
    css_pictures[i].img = img;
    css_pictures[i].nat_w = img ? picture_nat_w : 0;
    css_pictures[i].nat_h = img ? picture_nat_h : 0;
}

/* It came (f NULL: it did not; ready: decoded already). */
static void css_picture_arrived(int i, Fetched *f, image *ready) {
    if (i < 0 || i >= css_picture_count) return;
    if (ready) {
        picture_nat_w = ready->width;
        picture_nat_h = ready->height;
    }
    css_picture_set(i, ready ? ready : f ? picture_from(f->body, f->len, f->type) : NULL);
}

/* Do pictures come behind the page's back? (Not in a page without scripts,
   which has no event loop, nor when it is only printed.) */
static int dumping, dump_behind;
static int pictures_behind(void) { return js_enabled && global_obj && (!dumping || dump_behind); }

/* The picture for one of n's styles (value: "url(...) ..."): asked for, or
   taken when it is there. `from` is the value it was asked for with. */
static void css_picture_settle(const char *value, const char **from, void **img, signed char *state, PrefetchSet *pictures) {
    if (*from != value) { /* (values are kept once each: the same address, the same text) */
        *from = value;
        *state = 0;
        *img = NULL;
    }
    if (*state == 1 || *state == 2 || !value || !strstr(value, "url(")) return;
    size_t max = strlen(value) + 1;
    char *src = malloc(max), url[2048];
    if (!src) return;
    *state = 2;
    if (css_url(value, src, (int)max)) {
        int data = !strncasecmp(src, "data:", 5);
        if (!data) resolve_url(base_url, src, url, sizeof(url));
        const char *address = data ? src : url;
        int i = css_picture_find(address);
        if (i < 0 && (i = css_picture_new(address)) >= 0) {
            size_t len = 0;
            char type[64], error[400];
            Fetched f;
            if (data) {
                char *body = data_url(src, &len, type, sizeof(type));
                css_picture_set(i, body ? picture_from(body, len, type) : NULL);
                free(body);
            } else if (pictures_behind()) {
                css_pictures[i].coming = css_picture_wanted(url, i, FOR_STYLES);
            } else if (fetch_picture(url, pictures, &f, error)) {
                css_picture_set(i, picture_from(f.body, f.len, f.type));
                free(f.body);
            }
        }
        if (i >= 0 && css_pictures[i].coming) *state = IMG_LOADING;
        else if (i >= 0 && css_pictures[i].img) {
            *img = css_pictures[i].img;
            *state = 1;
        }
    }
    free(src);
}

/* A linked stylesheet's url(...)s made absolute (they are relative to the
   sheet, not the page). Returns a new buffer, or NULL to keep the old. */
static char *css_absolute_urls(const char *css, size_t len, const char *sheet_url, size_t *out_len) {
    int count = 0;
    for (size_t i = 0; i + 4 <= len; i++) count += !strncasecmp(css + i, "url(", 4);
    if (!count) return NULL;
    size_t cap = len + (size_t)count * (URL_MAX + 80) + 1;
    char *out = malloc(cap);
    if (!out) return NULL;
    size_t n = 0;
    for (size_t i = 0; i < len;) {
        if (i + 4 <= len && !strncasecmp(css + i, "url(", 4)) {
            size_t j = i + 4;
            while (j < len && is_space(css[j])) j++;
            char quote = j < len && (css[j] == '"' || css[j] == '\'') ? css[j++] : 0;
            if (j + 5 <= len && !strncasecmp(css + j, "data:", 5)) { /* (already whole, and maybe long: copied as it is) */
                size_t k = i;
                while (k < len && (quote ? !(css[k] == quote && k > j) : css[k] != ')')) k++;
                memcpy(out + n, css + i, k - i);
                n += k - i;
                i = k;
                continue;
            }
            char rel[URL_MAX];
            int k = 0;
            while (j < len && (quote ? css[j] != quote : css[j] != ')') && k < URL_MAX - 1) rel[k++] = css[j++];
            rel[k] = 0;
            while (k > 0 && is_space(rel[k - 1])) rel[--k] = 0;
            if (quote && j < len) j++;
            char abs[URL_MAX];
            if (!k || !strncasecmp(rel, "data:", 5) || rel[0] == '#') strcpy(abs, rel);
            else resolve_url(sheet_url, rel, abs, sizeof(abs));
            memcpy(out + n, "url(\"", 5);
            n += 5;
            for (int q = 0; abs[q]; q++) out[n++] = abs[q] == '"' ? '\'' : abs[q];
            out[n++] = '"';
            i = j; /* (the ")" is copied next) */
            continue;
        }
        out[n++] = css[i++];
    }
    out[n] = 0;
    *out_len = n;
    return out;
}

static void sheet_cache_clear(void);

static void free_page(void) {
    for (int i = 1; i < MAX_REALMS; i++) /* its frames and workers go with it */
        if (realm_list[i].used && realm_list[i].parent == realm_list[realm_now].id) realm_destroy(i);
    js_page_end(); /* scripts' objects first: they point at nodes */
    page_paintable = 0;
    buried_free();
    blobs_clear();
    if (document) free_tree(document);
    document = html_element = body_element = head_element = NULL;
    focused_node = NULL;
    refresh_due = 0;
    free_rules();
    generated_clear();
    css_pictures_clear();
    sheet_cache_clear();
    scaled_forget(NULL);
    indexed_count = -1;
    page_title[0] = 0;
}

/* <meta http-equiv="refresh" content="3; url=..."> (not one inside
   <noscript> when scripts run: that is for browsers without them). */
static void find_meta_refresh(void) {
    char kind[32], content[URL_MAX];
    for (Node *n = document; n; n = next_in_tree(n, document)) {
        if (n->type != NODE_ELEMENT || !is(n->tag, "meta")) continue;
        if (!attr(n, "http-equiv", kind, sizeof(kind)) || strncasecmp(kind, "refresh", 8) || !attr(n, "content", content, sizeof(content))) continue;
        int hidden = 0;
        for (Node *a = n->parent; a; a = a->parent) {
            if (a->type == NODE_ELEMENT && is(a->tag, "noscript")) hidden = js_enabled;
        }
        if (!hidden) {
            schedule_refresh(content, base_url);
            return;
        }
    }
}

/* page_title from the <title> (again after scripts, which may change it).
   Returns whether it changed. */
static int update_page_title(void) {
    char was[sizeof(page_title)];
    strcpy(was, page_title);
    page_title[0] = 0;
    Node *title = document ? find_element(document, "title") : NULL;
    if (title) {
        char raw[256], text[256];
        int raw_len = text_content(title, raw, sizeof(raw));
        ascii_text(raw, raw_len, text, sizeof(text));
        int k = 0, space = 0;
        for (const char *p = text; *p && k < (int)sizeof(page_title) - 2; p++) { /* (room for a space and a letter) */
            if (is_space(*p)) {
                space = k > 0;
                continue;
            }
            if (space) page_title[k++] = ' ';
            space = 0;
            page_title[k++] = *p;
        }
        page_title[k] = 0;
    }
    return strcmp(was, page_title) != 0;
}

/* Linked style sheets as fetched (unparsed), so the sheets can be read
   again when scripts add or change style elements. */
#define SHEETS_MAX 40              /* linked stylesheets */
#define SHEET_BYTES (16 * 1024 * 1024)
static struct {
    char *url, *text;
    size_t len;
} sheet_cache[SHEETS_MAX];
static int sheet_cache_count;
static unsigned sheets_seen; /* what the style elements were when the rules were made */
static int sheets_again;     /* read all of them again */

static void sheet_cache_clear(void) {
    for (int i = 0; i < sheet_cache_count; i++) {
        free(sheet_cache[i].url);
        free(sheet_cache[i].text);
    }
    sheet_cache_count = 0;
}

/* A fingerprint of the page's <style> and <link rel=stylesheet> elements
   and their text (a script setting a style's text makes a new text node). */
static unsigned sheets_signature(void) {
    unsigned h = 2166136261u;
    char rel[64], href[256];
    for (Node *n = document; n; n = next_in_tree(n, document)) {
        if (n->type != NODE_ELEMENT) continue;
        if (is(n->tag, "style")) {
            h = (h ^ (unsigned)(unsigned long long)n) * 16777619u;
            for (Node *t = n->first; t; t = t->next)
                h = (h ^ (unsigned)(unsigned long long)t->text ^ (unsigned)t->text_len) * 16777619u;
        } else if (is(n->tag, "link") && attr(n, "rel", rel, sizeof(rel)) && strstr(rel, "stylesheet")) {
            h = (h ^ (unsigned)(unsigned long long)n) * 16777619u;
            if (attr(n, "href", href, sizeof(href)))
                for (int i = 0; href[i]; i++) h = (h ^ (unsigned char)href[i]) * 16777619u;
            if (attr(n, "media", href, sizeof(href))) /* (media="print", and once it is loaded "all") */
                for (int i = 0; href[i]; i++) h = (h ^ (unsigned char)href[i]) * 16777619u;
            if (has_attr(n, "disabled")) h = (h ^ 1) * 16777619u;
        }
    }
    return h;
}

static unsigned long long text_sum(unsigned long long h, const char *s, int n) {
    for (int i = 0; i < n; i++) h = (h ^ (unsigned char)s[i]) * 1099511628211ull;
    return h;
}
#define SUM_START 14695981039346656037ull

/* The list being put together: the page's sheets as they are now. */
static struct {
    Sheet **list;
    int count, cap, old; /* old: the ones of before are used up to here */
    int whole;           /* read all again */
} fresh_sheets;

/* The sheet of before with this sum, if there is one after those used. */
static Sheet *sheet_before(unsigned long long sum, int len, int origin) {
    for (int i = fresh_sheets.old; i < sheet_count && !fresh_sheets.whole; i++) {
        Sheet *s = sheets[i];
        if (s->sum != sum || s->len != len || s->origin != origin) continue;
        fresh_sheets.old = i + 1;
        return s;
    }
    return NULL;
}

static void sheet_put(Sheet *s) {
    if (!grow((void **)&fresh_sheets.list, &fresh_sheets.cap, fresh_sheets.count + 1, sizeof(Sheet *))) return; /* (it stays where it was, or is lost: no memory) */
    s->kept = 1;
    fresh_sheets.list[fresh_sheets.count++] = s;
}

static void sheet_new(unsigned long long sum, int len, int origin, char *text, int text_len) {
    Sheet *s = calloc(1, sizeof(Sheet));
    if (!s) {
        free(text);
        return;
    }
    s->sum = sum;
    s->len = len;
    s->origin = origin;
    sheet_read(s, text, text_len);
    sheet_put(s);
}

/* A sheet whose text is in the page (or in the browser): `text` is used up. */
static void sheet_of_text(char *text, int len, int origin) {
    Sheet *last = !fresh_sheets.whole && fresh_sheets.old < sheet_count ? sheets[fresh_sheets.old] : NULL;
    int grown = 0;
    unsigned long long sum = SUM_START;
    if (last && last->len < len && last->origin == origin && !last->open && last->len > 0) {
        sum = text_sum(sum, text, last->len);
        grown = sum == last->sum;
        sum = text_sum(sum, text + last->len, len - last->len);
    } else sum = text_sum(sum, text, len);
    Sheet *s = sheet_before(sum, len, origin);
    if (s) {
        free(text);
        sheet_put(s);
    } else if (grown) { /* something was added at its end: only that is read */
        char *more = copy_of(text + last->len, len - last->len);
        free(text);
        if (!more) return;
        int had_faces = last->faces;
        last->faces = 0;
        sheet_read(last, more, len - last->len);
        if (!last->faces) last->faces = (char)had_faces;
        last->sum = sum;
        last->len = len;
        fresh_sheets.old++;
        sheet_put(last);
    } else sheet_new(sum, len, origin, text, len);
}

/* Is this <link> a style sheet that counts now? Its address. */
static int linked_sheet(Node *n, char url[URL_MAX]) {
    char value[URL_MAX], media[128] = "";
    if (!is(n->tag, "link") || !attr(n, "rel", value, sizeof(value)) || !strstr(value, "stylesheet") || strstr(value, "alternate") || has_attr(n, "disabled")) return 0;
    attr(n, "media", media, sizeof(media));
    if (!media_applies(media, (int)strlen(media)) || !attr(n, "href", value, sizeof(value)) || !value[0]) return 0;
    resolve_url(base_url, value, url, URL_MAX);
    return 1;
}

static int sheet_cached(const char *url) {
    for (int i = 0; i < sheet_cache_count; i++)
        if (!strcmp(sheet_cache[i].url, url)) return i;
    return -1;
}

/* What came for a <link> (f NULL: nothing did, which is not asked for again). Takes the body. */
static void sheet_arrived(const char *url, Fetched *f) {
    char *text = f ? f->body : copy_of("", 0);
    if (!text) return;
    if (sheet_cached(url) >= 0 || sheet_cache_count >= SHEETS_MAX) {
        free(text);
        return;
    }
    size_t len = f ? f->len : 0;
    if (len > SHEET_BYTES) len = SHEET_BYTES;
    text[len] = 0;
    sheet_cache[sheet_cache_count].text = text;
    sheet_cache[sheet_cache_count].len = len;
    sheet_cache[sheet_cache_count++].url = copy_of(url, (int)strlen(url));
    sheets_seen = 0; /* (the page's sheets are looked through again) */
    dom_dirty = 1;
}

/* A <link>'s style sheet: asked for, whatever its media and also when it is
   only to be ready (rel=preload), and its load event. Once per address. */
static void link_look(Node *n) {
    char value[URL_MAX], url[URL_MAX];
    n->img_state = 2;
    if (!attr(n, "rel", value, sizeof(value))) return;
    if (!strstr(value, "stylesheet") && !(strstr(value, "preload") && attr(n, "as", value, sizeof(value)) && !strcasecmp_word(value, "style"))) {
        n->img_state = 0; /* (it may become one) */
        return;
    }
    if (!attr(n, "href", value, sizeof(value)) || !value[0]) {
        n->img_state = 0;
        return;
    }
    resolve_url(base_url, value, url, sizeof(url));
    link_wanted(n, url, sheet_cached(url) >= 0);
}

/* The built-in stylesheet, then <style> blocks and linked stylesheets in
   document order. Those there were already are not read again (whole: they are). */
static void load_stylesheets(int whole) {
    int font = root_font64;
    root_font64 = 16 * 64; /* (in @media, rem is the browser's own font size) */
    query_cache_clear();
    memset(&fresh_sheets, 0, sizeof(fresh_sheets));
    fresh_sheets.whole = whole;
    char *text = copy_of(DEFAULT_CSS, (int)sizeof(DEFAULT_CSS) - 1);
    if (text) sheet_of_text(text, (int)sizeof(DEFAULT_CSS) - 1, 0);
    if (!js_enabled) { /* without scripts, <noscript> content shows */
        static const char show[] = "noscript{display:block}";
        text = copy_of(show, (int)sizeof(show) - 1);
        if (text) sheet_of_text(text, (int)sizeof(show) - 1, 0);
    }
    int fetched = 0;
    char url[URL_MAX];
    /* the linked ones, fetched all at once */
    int later = pictures_behind(); /* (those not there yet come in their own time: link_look) */
    PrefetchSet *coming = later ? NULL : prefetch_begin(SHEETS_MAX);
    for (Node *n = document; n && coming; n = next_in_tree(n, document))
        if (n->type == NODE_ELEMENT && linked_sheet(n, url) && sheet_cached(url) < 0) prefetch_add(coming, url);
    prefetch_go(coming);
    for (Node *n = document; n; n = next_in_tree(n, document)) {
        if (n->type != NODE_ELEMENT) continue;
        char media[128] = "", value[URL_MAX];
        if (is(n->tag, "style")) {
            attr(n, "media", media, sizeof(media));
            int len = 0;
            for (Node *t = n->first; t; t = t->next) len += t->type == NODE_TEXT ? t->text_len : 0;
            if (!len || !media_applies(media, (int)strlen(media)) || !(text = malloc((size_t)len + 1))) continue;
            len = 0;
            for (Node *t = n->first; t; t = t->next) {
                if (t->type != NODE_TEXT) continue;
                memcpy(text + len, t->text, (size_t)t->text_len);
                len += t->text_len;
            }
            text[len] = 0;
            sheet_of_text(text, len, 1);
        } else if (fetched < SHEETS_MAX && linked_sheet(n, url)) {
            fetched++;
            int cached = sheet_cached(url);
            if (cached < 0 && later) continue;
            if (cached < 0) {
                char error[400];
                Fetched f;
                int taken = prefetch_take(coming, url, &f);
                int ok = taken == 1 || (taken == 0 && fetch_url(url, NULL, &f, error) == 0);
                if (ok && f.status >= 400) { /* (what came is a page about the error) */
                    free(f.body);
                    ok = 0;
                }
                /* (one that failed is not asked for again with every change) */
                if (!ok && !(f.body = copy_of("", 0))) continue;
                if (!ok) f.len = 0;
                if (f.len > SHEET_BYTES) f.len = SHEET_BYTES;
                f.body[f.len] = 0;
                if (sheet_cache_count >= SHEETS_MAX) {
                    free(f.body);
                    continue;
                }
                cached = sheet_cache_count++;
                sheet_cache[cached].text = f.body;
                sheet_cache[cached].len = f.len;
                sheet_cache[cached].url = copy_of(url, (int)strlen(url));
            }
            size_t len = sheet_cache[cached].len;
            unsigned long long sum = text_sum(SUM_START, url, (int)strlen(url));
            Sheet *s = sheet_before(sum, (int)len, 1);
            if (s) {
                sheet_put(s);
                continue;
            }
            size_t abs_len = len;
            text = css_absolute_urls(sheet_cache[cached].text, len, url, &abs_len);
            if (!text) { /* (nothing to change: a copy, as reading changes it) */
                text = copy_of(sheet_cache[cached].text, (int)len);
                abs_len = len;
            }
            if (text) sheet_new(sum, (int)len, 1, text, (int)abs_len);
        } else if (is(n->tag, "base") && attr(n, "href", value, sizeof(value)) && value[0]) {
            char full[URL_MAX];
            resolve_url(base_url, value, full, sizeof(full));
            strcpy(base_url, full);
        }
    }
    prefetch_end(coming);
    sheets_use(fresh_sheets.list, fresh_sheets.count, whole);
    root_font64 = font; /* (compute_styles starts it anew if it has to) */
    sheets_seen = sheets_signature();
}

/* Form controls start out as their attributes say. only_new: just those
   not set up yet (made by scripts). */
static void init_controls_mode(int only_new) {
    static char value[1024];
    for (Node *n = document; n; n = next_in_tree(n, document)) {
        if (n->type != NODE_ELEMENT) continue;
        if (only_new && (n->value || is(n->tag, "select"))) continue;
        if (is(n->tag, "input")) {
            if (!attr(n, "value", value, sizeof(value))) value[0] = 0;
            free(n->value);
            n->value = copy_of(value, (int)strlen(value));
            n->checked = has_attr(n, "checked");
        } else if (is(n->tag, "textarea")) {
            int len = text_content(n, value, sizeof(value));
            free(n->value);
            n->value = copy_of(value, len);
        } else if (is(n->tag, "select")) {
            int index = 0;
            n->selected_index = 0;
            for (Node *o = n; o; o = next_in_tree(o, n)) {
                if (o->type == NODE_ELEMENT && is(o->tag, "option")) {
                    if (has_attr(o, "selected")) n->selected_index = index;
                    index++;
                }
            }
        }
    }
}

static void init_controls(void) { init_controls_mode(0); }

static u64 cascade_ms, layout_ms;

static void media_look(void); /* (video.c) */
static int media_click(Node *n, int px, int py);
static Node *media_picture_due(int *several);
static void relayout(void) {
    render_due = 1; /* (the page's observers look again) */
    u64 t0 = uptime_ms();
    if (document && (sheets_again || sheets_signature() != sheets_seen)) { /* scripts added or changed style sheets */
        load_stylesheets(sheets_again);
        sheets_again = 0;
    }
    media_look();
    generated_clear(); /* (the last layout's ::before / ::after boxes; until here it could still be drawn) */
    page_paintable = 0;
    u64 ts = uptime_ms();
    compute_styles();
    u64 t1 = uptime_ms();
    if (ts - t0 > 20 && getenv("BROWSER_TIMING")) printf("[layout] style sheets read again: %d ms\n", (int)(ts - t0));
    layout_page(layout_viewport_w ? layout_viewport_w : PAGE_ROOM);
    generated_detach();
    buried_free();
    page_paintable = 1;
    cascade_ms = t1 - t0;
    layout_ms = uptime_ms() - t1;
    if (getenv("BROWSER_TIMING") && cascade_ms + layout_ms > 20)
        printf("[layout] styles %d ms (%d worked out%s), layout %d ms, %d nodes, %d items\n", (int)cascade_ms, styles_worked_out, styles_why, (int)layout_ms, node_count, item_count);
    frames_update();
    pictures_look(); /* (new boxes, changed styles) */
}

static int page_failed; /* what is shown is an error, not the page */

/* Add text to a page being made (`max`: how long it may get): what it says is
   shown, not read as HTML. */
static void html_text(char *page, const char *text, size_t max) {
    size_t at = strlen(page);
    for (; *text && at + 8 < max; text++) {
        const char *as = *text == '<' ? "&lt;" : *text == '>' ? "&gt;" : *text == '&' ? "&amp;" : *text == '"' ? "&quot;" : *text == '\'' ? "&#39;" : NULL;
        if (as) strcpy(page + at, as), at += strlen(as);
        else page[at++] = *text;
    }
    page[at] = 0;
}

static void error_page(const char *message, const char *url) {
    page_failed = 1;
    static char page[8 * URL_MAX];
    strcpy(page, "<html><head><title>Can't open this page</title></head><body style='margin:24px'>"
                 "<h1>Can't open this page</h1><p>");
    html_text(page, message, 2000);
    strncat_safe(page, "</p><p>Address: <code>", 40);
    html_text(page, url, strlen(page) + 1000);
    strncat_safe(page, "</code></p>", 30);
    if (strstr(message, "untrusted certificate")) {
        strncat_safe(page,
                     "<p style='background:#fdecea;padding:8px'>This site could not prove it is the site you asked for. "
                     "Someone between you and it could be reading or changing what you send and see. "
                     "Do not type passwords or other private things into it.</p><p><a href='rdx-proceed:",
                     400);
        html_text(page, url, strlen(page) + 5 * URL_MAX);
        strncat_safe(page, "'>Go on anyway (not safe)</a></p>", 40);
    }
    strncat_safe(page, "</body></html>", 20);
    parse_html(page, (int)strlen(page));
}

static void number_text(char *out, unsigned long long v) {
    char digits[24];
    int k = 0, m = 0;
    do digits[k++] = (char)('0' + v % 10);
    while (v /= 10);
    while (k) out[m++] = digits[--k];
    out[m] = 0;
}

static unsigned page_epoch; /* changes with every page loaded */
static int dumping;

/* What came is a file, not a page: it goes into the downloads. */
static void show_kept(const char *url, const Fetched *f) {
    static char page[1200];
    Download *d = download_keep(url, f);
    int ok = d && d->state == DOWNLOAD_DONE;
    snprintf(page, sizeof(page), "<html><head><title>%s</title></head><body style='margin:24px'><h1>%s</h1><p id=n></p><p>%s</p></body></html>",
             ok ? "Downloaded" : "Not downloaded", ok ? "This is a file, and it was saved" : "This is a file, but it could not be saved",
             ok ? "It is in the Downloads folder: click it below to open it. Back goes to the page you came from." : d ? d->error : "Not enough memory.");
    parse_html(page, (int)strlen(page));
    Node *p = d ? find_element(document, "p") : NULL;
    Node *name = d ? make_text(d->name, (int)strlen(d->name), 0) : NULL;
    if (p && name) append_child(p, name);
}

/* Load `address` (GET, or POST with `post`) and lay it out. */
static char *reader_text(void); /* (reader.c) */
static int win_there(void);
static void window_size(void);
static void load(const char *address, const char *post) {
    page_epoch++;
    static char url[URL_MAX];
    if (strlen(address) >= sizeof(url)) address = "about:too-long"; /* (nobody asks for one that is: resolve_url) */
    strcpy(url, address);
    static char error[400], fragment[512];
    error[0] = 0;
    fragment[0] = 0;
    const char *hash = strchr(address, '#');
    if (hash) strncat_safe(fragment, hash, sizeof(fragment) - 1);
    if (getenv("BROWSER_TIMING")) printf("[heap] start: %d KiB\n", heap_kib());
    Fetched f;
    u64 t0 = uptime_ms();
    fetch_navigating = 1;
    struct NetJob *here = load_from; /* (a frame's page, fetched already) */
    load_from = NULL;
    int own_page = !here && !strcmp(url, PLACES_PAGE) && realm_list[realm_now].kind == REALM_PAGE;
    page_failed = 0;
    int simple = !own_page && !here && !strcmp(url, "rdx:reader") && realm_list[realm_now].kind == REALM_PAGE;
    if (simple) {
        memset(&f, 0, sizeof(f));
        f.body = reader_text();
        f.len = f.body ? strlen(f.body) : 0;
        strcpy(f.type, "text/html");
        strcpy(f.security, "made simple to read");
        own_page = 1;
    } else if (own_page) {
        memset(&f, 0, sizeof(f));
        f.body = places_page();
        f.len = f.body ? strlen(f.body) : 0;
        strcpy(f.type, "text/html");
        strcpy(f.security, "kept on this computer");
    }
    if (!own_page && !here && !post && !dumping && (!strncasecmp(url, "http://", 7) || !strncasecmp(url, "https://", 8))) {
        /* in the background, so that the window can be used while it comes */
        here = net_page(url, my_realm_id());
        while (here && !net_page_ready(here) && !page_left()) {
            net_start();
            page_breathe();
            sleep_ms(2);
        }
    }
    int failed = own_page ? !f.body : (here ? net_page_take(here, url, &f, error) : fetch_url(url, post, &f, error)) != 0; /* (url loses the fragment, may follow redirects) */
    fetch_navigating = 0;
    free_page(); /* (the last one was there to be looked at until now) */
    u64 t1 = uptime_ms();
    strcpy(base_url, url);
    if (getenv("BROWSER_TIMING")) printf("[heap] fetched: %d KiB\n", heap_kib());
    strcpy(current_url, url);
    if (fragment[0] && strlen(current_url) + strlen(fragment) < sizeof(current_url)) strcat(current_url, fragment);
    if (win_there() && realm_now == shown_realm) window_size(); /* (each site has its zoom) */
    if (failed) {
        error_page(error, url);
        strcpy(status_text, "Failed");
        page_security[0] = 0;
    } else {
        strcpy(page_security, f.security);
        if (!dumping && !strncasecmp(f.disposition, "attachment", 10)) {
            show_kept(url, &f);
        } else if (!strncasecmp(f.type, "text/html", 9) || !strncasecmp(f.type, "application/xhtml", 17)) {
            parse_html(f.body, (int)f.len);
        } else if (!strncasecmp(f.type, "image/", 6) || image_sniff((unsigned char *)f.body, f.len)) {
            static char page[4 * URL_MAX];
            strcpy(page, "<html><body style='margin:0;background:#2b2f3a;text-align:center'><img style='max-width:100%' src='");
            html_text(page, url, sizeof(page) - 40);
            strncat_safe(page, "'></body></html>", 20);
            parse_html(page, (int)strlen(page));
        } else if (!strncasecmp(f.type, "text/", 5) || !strncasecmp(f.type, "application/json", 16) ||
                   !strncasecmp(f.type, "application/javascript", 22)) {
            /* Plain text: in a <pre>. */
            static const char shell[] = "<html><body><pre></pre></body></html>";
            parse_html(shell, (int)sizeof(shell) - 1);
            Node *pre = find_element(document, "pre");
            Node *t = make_text(f.body, (int)f.len, 0);
            if (pre && t) append_child(pre, t);
        } else if (!dumping) {
            show_kept(url, &f);
        } else {
            char message[200] = "This is not a page but a file of type ";
            strncat_safe(message, f.type, 80);
            strncat_safe(message, ". Use wget to save it.", 30);
            error_page(message, url);
        }
        if (f.refresh[0]) schedule_refresh(f.refresh, url);
        free(f.body);
        char kib[24];
        number_text(kib, (f.len + 1023) / 1024);
        strcpy(status_text, "Done: ");
        strncat_safe(status_text, kib, 16);
        strncat_safe(status_text, " KiB, ", 8);
        strncat_safe(status_text, page_security, 180);
    }
    update_page_title();
    if (getenv("BROWSER_TIMING")) printf("[heap] parsed: %d KiB\n", heap_kib());
    find_meta_refresh();
    load_stylesheets(1);
    init_controls();
    u64 t2 = uptime_ms();
    if (js_enabled && document) {
    if (getenv("BROWSER_TIMING")) printf("[heap] stylesheets: %d KiB\n", heap_kib());
        js_page_start();
        dom_dirty = 1; /* the first question about layout lays the page out */
        js_run_page_scripts();
        page_interactive();
        init_controls_mode(1);
        dom_dirty = 0;
        if (js_errors) {
            char n[16];
            number_text(n, (unsigned long long)js_errors);
            strncat_safe(status_text, " - ", 4);
            strncat_safe(status_text, n, 10);
            strncat_safe(status_text, js_errors == 1 ? " script error" : " script errors", 16);
        }
    }
    update_page_title();
    collect_links();
    strncpy(realm_list[realm_now].url, current_url, sizeof(realm_list[realm_now].url) - 1);
    u64 t3 = uptime_ms();
    relayout();
    if (!pictures_behind() && load_web_fonts()) relayout(); /* (the page's own fonts, as its layout asked for them) */
    if (getenv("BROWSER_TIMING")) printf("[timing] scripts %llu ms\n", t3 - t2);
    if (getenv("BROWSER_TIMING"))
        printf("[timing] fetch %llu ms, stylesheets %llu ms, cascade %llu ms, layout %llu ms, %d rules, %d nodes, %d items\n",
               t1 - t0, t2 - t1, cascade_ms, layout_ms, rule_count, node_count, item_count);
    if (getenv("BROWSER_TIMING"))
        printf("[timing] %ld compound tests, %ld keyless tries, %ld rules applied\n", stat_compound, stat_keyless, stat_applied);
    mutex_lock(&fetch_lock);
    cookies_save();
    mutex_unlock(&fetch_lock);
}

/* Fetch and decode the page's pictures. `each` is called after every one
   (to redraw); it returns nonzero to stop early. */
static int load_images_from(int (*each)(void), PrefetchSet *pictures, unsigned page, unsigned dom, int *loaded_count);
static u64 image_wait_ms, image_decode_ms;
static int pictures_new;   /* pictures came that change the layout */
static int repaint_wanted; /* some came that do not */
static int view_height(void);

/* A picture type this browser can show, by its MIME type? */
static int shows_type(const char *t) {
    return !strncasecmp(t, "image/jpeg", 10) || !strncasecmp(t, "image/jpg", 9) || !strncasecmp(t, "image/png", 9) || !strncasecmp(t, "image/gif", 9) ||
           !strncasecmp(t, "image/svg", 9) || !strncasecmp(t, "image/webp", 10);
}

/* The best of a srcset ("a.jpg 1x, b.jpg 2x" or "a.jpg 320w, ...") for a
   box `want` pixels wide: the smallest that is wide enough, else the widest. */
static int srcset_pick(const char *set, int want, char *out, size_t max) {
    int best = -1;
    for (const char *p = set; *p;) {
        while (is_space(*p) || *p == ',') p++;
        const char *u = p;
        while (*p && !is_space(*p)) p++;
        const char *end = p;
        while (end > u && end[-1] == ',') end--; /* (an address alone: 1x) */
        int size = want;
        if (end == p) {
            while (is_space(*p)) p++;
            int used, n = number100(p, &used);
            if (used) size = p[used] == 'w' ? n / 100 : (int)((long long)want * n / 100);
            int depth = 0;
            while (*p && (*p != ',' || depth)) depth += *p == '(' ? 1 : *p == ')' ? -1 : 0, p++;
        }
        int n = (int)(end - u);
        if (!n || (size_t)n >= max) continue;
        if (best < 0 || (size >= want ? best < want || size < best : size > best)) {
            best = size;
            memcpy(out, u, (size_t)n);
            out[n] = 0;
        }
    }
    return best >= 0;
}

/* The address of <img> n's picture: from its <picture>'s <source>s, its
   srcset or src (data-src, for pages that fill it in later). 0: none. */
static int image_address(Node *n, char *out, size_t max) {
    static char set[8192], pick[2048], t[256];
    int want = zoomed(n->w > 0 ? n->w : VIEW_W);
    pick[0] = 0;
    if (n->parent && n->parent->type == NODE_ELEMENT && is(n->parent->tag, "picture"))
        for (Node *s = n->parent->first; s && s != n && !pick[0]; s = s->next) {
            if (s->type != NODE_ELEMENT || !is(s->tag, "source") || !attr(s, "srcset", set, sizeof(set))) continue;
            if (attr(s, "type", t, sizeof(t)) && t[0] && !shows_type(t)) continue;
            if (attr(s, "media", t, sizeof(t)) && t[0] && !media_applies(t, (int)strlen(t))) continue;
            srcset_pick(set, want, pick, sizeof(pick));
        }
    if (!pick[0] && attr(n, "srcset", set, sizeof(set))) srcset_pick(set, want, pick, sizeof(pick));
    if (!pick[0] && (!attr(n, "src", pick, sizeof(pick)) || !pick[0] || (!strncasecmp(pick, "data:", 5) && has_attr(n, "data-src")))) {
        char later[2048];
        if (attr(n, "data-src", later, sizeof(later)) && later[0]) strcpy(pick, later);
    }
    if (!pick[0] || !strncasecmp(pick, "data:", 5)) return 0;
    resolve_url(base_url, pick, out, max);
    return 1;
}

/* Picture n's data is there (or not: f NULL, or not a picture): show it. */
static void image_arrived(Node *n, const char *url, Fetched *f, image *ready, const char *error) {
    n->img_state = 2;
    u64 t0 = uptime_ms();
    if (ready) { /* (decoded already) */
        n->img = ready;
        n->img_w = ready->width;
        n->img_h = ready->height;
        n->img_state = 1;
    } else if (f) {
        image *img = malloc(sizeof(image));
        char why[96] = "not a picture RDX can show";
        int nw = 0, nh = 0, cw = n->w - frame_h(n, 0), ch = n->h - frame_v(n, 0);
        if (img && f->len <= MAX_IMAGE_BYTES && looks_like_svg(f->body, f->len, f->type) &&
            svg_render_text(f->body, (int)f->len, cw > 0 ? cw : 0, ch > 0 ? ch : 0, n->style.color & 0xFFFFFF, img, &nw, &nh) == 0) {
            n->img = img; /* drawn at its laid-out size (or its own), sized for layout by what it asks for */
            n->img_w = nw;
            n->img_h = nh;
            n->img_state = 1;
        } else if (img && f->len <= MAX_IMAGE_BYTES && image_decode((unsigned char *)f->body, f->len, img, why) == 0) {
            n->img = img;
            n->img_w = img->width;
            n->img_h = img->height;
            n->img_state = 1;
        } else {
            if (getenv("BROWSER_TIMING")) printf("[image] %s: %s\n", url, img ? why : "no memory");
            free(img);
        }
    } else if (getenv("BROWSER_TIMING")) {
        printf("[image] %s: %s\n", url, error);
    }
    image_decode_ms += uptime_ms() - t0;
    /* one whose box has its size already changes nothing else */
    const Style *s = &n->style;
    int set = n->w > 0 && (s->width.unit == 'p' || s->width.unit == '%') && s->height.unit == 'p';
    if (set) repaint_wanted = 1;
    else dom_dirty = pictures_new = 1;
}

/* A drawing in the page: drawn at the size it was laid out. */
static void drawing_make(Node *n) {
    n->img_state = 2;
    if (n->style.display == D_NONE) return;
    image *img = malloc(sizeof(image));
    int cw = n->w - frame_h(n, 0), ch = n->h - frame_v(n, 0);
    if (img && svg_render_node(n, cw > 0 ? cw : 0, ch > 0 ? ch : 0, n->style.color & 0xFFFFFF, img) == 0) {
        n->img = img;
        svg_natural_size(n, &n->img_w, &n->img_h);
        n->img_state = 1;
    } else {
        free(img);
    }
}

static int lazy_left; /* pictures with loading=lazy wait until they are nearly seen */

static void pictures_look_at(Node *n) {
    if (n->type != NODE_ELEMENT || (n->style.display == D_NONE && !is(n->tag, "link"))) return;
    css_picture_settle(n->style.bg_image, &n->bg_from, &n->bg_img, &n->bg_state, NULL);
    css_picture_settle(n->style.mask_image, &n->mask_from, &n->mask_img, &n->mask_state, NULL);
    if (n->img_state) return;
    if (is(n->tag, "svg")) drawing_make(n);
    else if (is(n->tag, "link")) link_look(n);
    else if (is(n->tag, "img")) {
        char lazy[8];
        if (attr(n, "loading", lazy, sizeof(lazy)) && !strcasecmp_word(lazy, "lazy")) {
            int view = view_height();
            if (n->y > page_scroll_y + 3 * view || n->y + n->h < page_scroll_y - 2 * view) {
                lazy_left = 1;
                return;
            }
        }
        image_wanted(n);
        if (!n->img_state && !has_attr(n, "src")) n->img_state = 2; /* (no picture, and no events) */
    }
}

/* Ask for the pictures the page shows now, and take those that are there.
   Quick: nothing is waited for (see pictures_behind). */
static void pictures_look(void) {
    if (!pictures_behind() || !document) return;
    lazy_left = 0;
    for (Node *n = document; n; n = next_in_tree(n, document)) pictures_look_at(n);
    for (int i = 0; i < generated_count; i++)
        for (Node *n = generated[i]; n; n = next_in_tree(n, generated[i])) pictures_look_at(n);
    web_fonts_look();
    repaint_wanted = 1;
}

/* It scrolled: some of those that waited may be near now. */
static int window_looking;
static void lazy_look(void) {
    if (lazy_left && !window_looking) pictures_look();
}

static int load_images(int (*each)(void)) {
    if (pictures_behind()) {
        pictures_look();
        return 0;
    }
    int loaded = 0;
    unsigned page = page_epoch, dom = dom_epoch;
    static char src[URL_MAX], url[2048];
    /* the pictures still to get, fetched several at once */
    int wanted = 0;
    for (Node *n = document; n; n = next_in_tree(n, document)) {
        wanted += n->type == NODE_ELEMENT && !n->img_state && is(n->tag, "img");
        wanted += n->type == NODE_ELEMENT && !n->bg_state && n->style.bg_image && strstr(n->style.bg_image, "url(") != NULL;
        wanted += n->type == NODE_ELEMENT && !n->mask_state && n->style.mask_image != NULL;
    }
    PrefetchSet *pictures = wanted > 1 ? prefetch_begin(wanted < MAX_IMAGES ? wanted : MAX_IMAGES) : NULL;
    for (Node *n = document; n && pictures; n = next_in_tree(n, document)) {
        if (n->type != NODE_ELEMENT || n->img_state || !is(n->tag, "img") || n->style.display == D_NONE) continue;
        if (image_address(n, url, sizeof(url))) prefetch_add(pictures, url);
    }
    for (Node *n = document; n && pictures; n = next_in_tree(n, document)) {
        if (n->type != NODE_ELEMENT || n->bg_state || !n->style.bg_image || n->style.display == D_NONE) continue;
        if (!css_url(n->style.bg_image, src, sizeof(src)) || !strncasecmp(src, "data:", 5)) continue;
        resolve_url(base_url, src, url, sizeof(url));
        if (css_picture_find(url) < 0) prefetch_add(pictures, url);
    }
    u64 t0 = uptime_ms();
    image_wait_ms = image_decode_ms = 0;
    prefetch_go(pictures);
    int stopped = load_images_from(each, pictures, page, dom, &loaded);
    prefetch_end(pictures);
    if (getenv("BROWSER_TIMING") && wanted)
        printf("[timing] %d pictures in %d ms: waiting for them %d ms, decoding %d ms\n", wanted, (int)(uptime_ms() - t0), (int)image_wait_ms, (int)image_decode_ms);
    return stopped;
}

static int load_images_from(int (*each)(void), PrefetchSet *pictures, unsigned page, unsigned dom, int *loaded_count) {
    int loaded = *loaded_count;
    static char src[URL_MAX], url[2048], error[400];
    for (Node *n = document; n && loaded < MAX_IMAGES; n = next_in_tree(n, document)) {
        if (n->type == NODE_ELEMENT && n->style.display != D_NONE && ((!n->bg_state && n->style.bg_image) || (!n->mask_state && n->style.mask_image))) {
            int had = css_picture_count;
            css_picture_settle(n->style.bg_image, &n->bg_from, &n->bg_img, &n->bg_state, pictures);
            css_picture_settle(n->style.mask_image, &n->mask_from, &n->mask_img, &n->mask_state, pictures);
            if (css_picture_count > had) {
                loaded++;
                if (each && each()) return 1;
                if (page != page_epoch) return 1;
                if (dom != dom_epoch) {
                    dom = dom_epoch;
                    n = document;
                    continue;
                }
            }
        }
        if (n->type != NODE_ELEMENT || n->img_state) continue;
        if (is(n->tag, "svg")) {
            drawing_make(n);
            continue;
        }
        if (!is(n->tag, "img")) continue;
        if (n->style.display == D_NONE) continue;
        int other = image_address(n, url, sizeof(url));
        if (!other && attr(n, "src", src, sizeof(src)) && !strncasecmp(src, "data:", 5)) {
            char *data = attr_long(n, "src"); /* a picture written into the page */
            n->img_state = 2;
            if (data) {
                size_t len;
                char type[64];
                char *body = data_url(data, &len, type, sizeof(type));
                image *img = body ? picture_from(body, len, type) : NULL;
                free(body);
                free(data);
                if (img) {
                    n->img = img;
                    n->img_w = img->width;
                    n->img_h = img->height;
                    n->img_state = 1;
                }
            }
            n->img_event = 1;
            images_due = pictures_new = 1;
            continue;
        }
        if (!other) { /* (no picture, and no events) */
            n->img_state = 2;
            continue;
        }
        Fetched f;
        u64 wait_t0 = uptime_ms();
        int got = fetch_picture(url, pictures, &f, error);
        image_wait_ms += uptime_ms() - wait_t0;
        image_arrived(n, url, got ? &f : NULL, NULL, error);
        dom_dirty = 0; /* (laid out by the caller) */
        if (got) free(f.body);
        n->img_event = 1;
        images_due = 1;
        loaded++;
        if (each && each()) return 1;
        /* `each` handles the user's input, which may load another page or
           let a script remove nodes (perhaps n): never walk on from a freed one. */
        if (page != page_epoch) return 1;
        if (dom != dom_epoch) {
            dom = dom_epoch;
            n = document; /* start again: pictures already tried are skipped */
        }
    }
    return 0;
}

/* ================================================================ forms */

static Node *form_of(Node *n) {
    for (Node *a = n; a && a != document; a = a->parent) {
        if (a->type == NODE_ELEMENT && is(a->tag, "form")) return a;
    }
    return NULL;
}

static void url_encode(char *out, size_t max, const char *text) {
    size_t at = strlen(out);
    static const char *hexdigits = "0123456789ABCDEF";
    for (const unsigned char *p = (const unsigned char *)text; *p && at + 4 < max; p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' ||
            *p == '.' || *p == '~') {
            out[at++] = (char)*p;
        } else if (*p == ' ') {
            out[at++] = '+';
        } else {
            out[at++] = '%';
            out[at++] = hexdigits[*p >> 4];
            out[at++] = hexdigits[*p & 15];
        }
    }
    out[at] = 0;
}

static void add_field(char *out, size_t max, const char *name, const char *value) {
    if (out[0]) strncat_safe(out, "&", 2);
    url_encode(out, max, name);
    strncat_safe(out, "=", 2);
    url_encode(out, max, value);
}

static void go(const char *url, int remember, const char *post);

/* Submit the form `form`, pressed by `submitter` (or NULL). */
static void submit(Node *form, Node *submitter) {
    if (js_fire(form, "submit", 1, 1)) return; /* a script handled it */
    static char data[8192];
    data[0] = 0;
    static char name[128], value[1024];
    char type[16];
    for (Node *n = form; n; n = next_in_tree(n, form)) {
        if (n->type != NODE_ELEMENT || !attr(n, "name", name, sizeof(name)) || !name[0] || has_attr(n, "disabled")) continue;
        if (is(n->tag, "input")) {
            strcpy(type, "text");
            attr(n, "type", type, sizeof(type));
            if (!strcasecmp_word(type, "checkbox") || !strcasecmp_word(type, "radio")) {
                if (!n->checked) continue;
                add_field(data, sizeof(data), name, attr(n, "value", value, sizeof(value)) ? value : "on");
            } else if (!strcasecmp_word(type, "submit") || !strcasecmp_word(type, "button") || !strcasecmp_word(type, "image") ||
                       !strcasecmp_word(type, "reset")) {
                if (n == submitter && attr(n, "value", value, sizeof(value))) add_field(data, sizeof(data), name, value);
            } else if (strcasecmp_word(type, "file")) {
                add_field(data, sizeof(data), name, n->value ? n->value : "");
            }
        } else if (is(n->tag, "textarea")) {
            add_field(data, sizeof(data), name, n->value ? n->value : "");
        } else if (is(n->tag, "select")) {
            int index = 0;
            for (Node *o = n; o; o = next_in_tree(o, n)) {
                if (o->type == NODE_ELEMENT && is(o->tag, "option")) {
                    if (index == n->selected_index) {
                        if (!attr(o, "value", value, sizeof(value))) text_content(o, value, sizeof(value));
                        add_field(data, sizeof(data), name, value);
                        break;
                    }
                    index++;
                }
            }
        } else if (is(n->tag, "button") && n == submitter && attr(n, "value", value, sizeof(value))) {
            add_field(data, sizeof(data), name, value);
        }
    }
    static char action[URL_MAX];
    char method[16] = "get";
    action[0] = 0;
    attr(form, "action", action, sizeof(action));
    attr(form, "method", method, sizeof(method));
    if (submitter) {
        attr(submitter, "formaction", action, sizeof(action));
        attr(submitter, "formmethod", method, sizeof(method));
    }
    static char target[2048];
    resolve_url(base_url, action[0] ? action : current_url, target, sizeof(target));
    if (!strcasecmp_word(method, "post")) {
        go(target, 1, data);
    } else {
        char *q = strchr(target, '?');
        if (q) *q = 0;
        strncat_safe(target, "?", 2);
        strncat_safe(target, data, sizeof(target) - strlen(target) - 1);
        go(target, 1, NULL);
    }
}

static int navigate_requested;

/* Activate a control (clicked, or Enter / Space while it has focus).
   Returns 1 if anything changed. */
static int activate(Node *n) {
    char type[16] = "text";
    attr(n, "type", type, sizeof(type));
    if (has_attr(n, "disabled")) return 0;
    if (is(n->tag, "input") && !strcasecmp_word(type, "checkbox")) {
        n->checked = !n->checked;
        js_fire(n, "input", 1, 0);
        js_fire(n, "change", 1, 0);
        return 1;
    }
    if (is(n->tag, "input") && !strcasecmp_word(type, "radio")) {
        char name[128], other[128];
        name[0] = 0;
        attr(n, "name", name, sizeof(name));
        Node *scope = form_of(n) ? form_of(n) : document;
        for (Node *o = scope; o; o = next_in_tree(o, scope)) {
            if (o->type == NODE_ELEMENT && is(o->tag, "input") && attr(o, "name", other, sizeof(other)) && !strcmp(name, other))
                o->checked = 0;
        }
        n->checked = 1;
        js_fire(n, "input", 1, 0);
        js_fire(n, "change", 1, 0);
        return 1;
    }
    if (is(n->tag, "select")) {
        int count = 0;
        for (Node *o = n; o; o = next_in_tree(o, n)) count += o->type == NODE_ELEMENT && is(o->tag, "option");
        if (count) n->selected_index = (n->selected_index + 1) % count;
        js_fire(n, "input", 1, 0);
        js_fire(n, "change", 1, 0);
        return 1;
    }
    int submit_button = (is(n->tag, "input") && (!strcasecmp_word(type, "submit") || !strcasecmp_word(type, "image"))) ||
                        (is(n->tag, "button") && (!attr(n, "type", type, sizeof(type)) || !strcasecmp_word(type, "submit")));
    if (submit_button && form_of(n)) {
        submit(form_of(n), n);
        return 1;
    }
    if (is(n->tag, "input") && !strcasecmp_word(type, "reset") && form_of(n)) {
        init_controls();
        return 1;
    }
    return 0;
}

#pragma clang section bss="" data=""
static int dumping;
#pragma clang section bss=".rlmb$m" data=".rlmd$m"

/* ================================================================ --dump: the page as text */

typedef struct {
    int y, x, index;
} Placed;

static void print_page_text(void);

static int dump(const char *address) {
    cache_open();
    dumping = 1;
    dump_behind = getenv("BROWSER_IMAGES") && !strcmp(getenv("BROWSER_IMAGES"), "2"); /* (pictures come as in the window) */
    realm_dumping = 1;
    if (getenv("BROWSER_CONSOLE")) console_echo = 1;
    if (getenv("BROWSER_TRACE")) js_trace_throws = 1;
    if (getenv("BROWSER_WIDTH")) layout_viewport_w = atoi(getenv("BROWSER_WIDTH")); /* (to compare with other browsers) */
    if (getenv("BROWSER_HEIGHT")) layout_viewport_h = atoi(getenv("BROWSER_HEIGHT"));
    load(address, NULL);
    /* Let the page's timers run for a moment, and follow script redirects. */
    for (int hops = 0; hops < 4; hops++) {
        u64 start = uptime_ms();
        page_finish();
        int wait = getenv("BROWSER_WAIT") ? atoi(getenv("BROWSER_WAIT")) : 4000;
        for (int i = 0; i < 4000 && !js_navigate; i++) {
            int t = realms_next_timer();
            if (t < 0 || uptime_ms() - start + (u64)t > (u64)wait) break;
            if (t > 0) sleep_ms((u64)t);
            js_run_timers();
            if (dom_dirty || script_laid_out) { /* (new frames start when the page is laid out) */
                init_controls_mode(1);
                collect_links();
                relayout();
                dom_dirty = script_laid_out = 0;
            }
            if (js_scroll_to >= 0) { /* (nothing scrolls here, but a page may count on it) */
                page_scroll_y = js_scroll_to;
                js_scroll_to = -1;
            }
            lazy_look();
            realms_run_others();
            js_maybe_gc();
        }
        if (!js_navigate) break;
        static char next[2048];
        strcpy(next, strncmp(js_navigate, "rdx-back:", 9) ? js_navigate : current_url);
        free(js_navigate);
        js_navigate = NULL;
        load(next, NULL);
    }
    if (getenv("BROWSER_IMAGES") && !dump_behind) load_images(NULL);
    page_finish();
    if (dom_dirty || getenv("BROWSER_IMAGES")) {
        init_controls_mode(1);
        collect_links();
        relayout();
        dom_dirty = 0;
    }
    update_page_title();
    if (getenv("BROWSER_DOM") && html_element) { /* the page as it is now, scripts' changes included */
        Buf b = {0};
        serialize(html_element, &b, 0);
        printf("[dom] %s\n", b.p ? b.p : "");
        free(b.p);
    }
    if (page_title[0]) printf("Title: %s\n", page_title);
    printf("Connection: %s\n\n", page_security[0] ? page_security : "none");
    print_page_text();
    if (getenv("BROWSER_BOXES") && body_element) { /* every element's box, to compare layouts (tools/layoutdiff.py) */
        int k = 0;
        if (body_element->parent && body_element->parent->type == NODE_ELEMENT) { /* (and the classes scripts gave <html>) */
            static char html_cls[2048];
            html_cls[0] = 0;
            attr(body_element->parent, "class", html_cls, sizeof(html_cls));
            printf("[html] class=%s\n", html_cls);
        }
        for (Node *n = body_element; n; n = next_in_tree(n, body_element)) {
            if (n->type != NODE_ELEMENT || n->tag[0] == '#') continue;
            int shown = 1;
            for (Node *a = n; a && a != document; a = a->parent)
                if (a->type == NODE_ELEMENT && a->style.display == D_NONE) shown = 0;
            char id[40] = "", cls[40] = "";
            attr(n, "id", id, sizeof(id));
            attr(n, "class", cls, sizeof(cls));
            for (char *c = cls; *c; c++)
                if (*c == ' ') *c = 0;
            printf("[box] %d %s %d %d %d %d %s %s\n", k++, n->tag, shown ? n->x : 0, shown ? n->y : 0, shown ? n->w : 0,
                   shown ? n->h : 0, id[0] ? id : "-", cls[0] ? cls : "-");
        }
        for (int i = 0; i < generated_count; i++) { /* (::before / ::after: not in the tree now; listed apart) */
            Node *g = generated[i];
            char cls[40] = "";
            attr(g->parent, "class", cls, sizeof(cls));
            for (char *c = cls; *c; c++)
                if (*c == ' ') *c = 0;
            printf("[generated] %s of .%s: %d %d %d %d, %s, %d bytes of text\n", g->tag, cls, g->x, g->y, g->w, g->h,
                   g->style.display == D_NONE ? "not shown" : "shown", g->first ? g->first->text_len : 0);
        }
    }
    for (int i = 1; i < MAX_REALMS; i++) { /* and what the frames show */
        if (!realm_list[i].used || realm_list[i].kind != REALM_FRAME) continue;
        printf("\n--- frame %s (%dx%d) ---\n", realm_list[i].url, realm_list[i].width, realm_list[i].height);
        realm_switch(i);
        if (getenv("BROWSER_DOM") && html_element) {
            Buf b = {0};
            serialize(html_element, &b, 0);
            printf("[dom] %s\n", b.p ? b.p : "");
            free(b.p);
        }
        print_page_text();
        realm_switch(0);
    }
    return strcmp(status_text, "Failed") == 0;
}

/* The page's text items, in reading order. */
static void print_page_text(void) {
    /* Text items, in reading order: by line (rows of 12 pixels), then left
       to right. */
    Placed *order = malloc(sizeof(Placed) * (size_t)(item_count + 1));
    if (!order) return;
    int n = 0;
    for (int i = 0; i < item_count; i++) {
        Item *it = &items[i];
        if (it->clipped && (it->clip[2] - it->clip[0] < 4 || it->clip[3] - it->clip[1] < 4 || it->x >= it->clip[2] ||
                            it->x + it->w <= it->clip[0] || it->y >= it->clip[3] || it->y + it->h <= it->clip[1]))
            continue;
        if (it->kind == IT_TEXT || it->kind == IT_MARKER || (it->kind == IT_IMAGE && it->w > 0) || it->kind == IT_CONTROL)
            order[n++] = (Placed){it->y + it->h / 2, it->x, i};
    }
    for (int i = 1; i < n; i++) { /* insertion sort by height: nearly sorted already */
        Placed p = order[i];
        int j = i;
        while (j > 0 && order[j - 1].y > p.y) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = p;
    }
    /* Rows: items whose middles are within 8 pixels of the row's first
       (text of different sizes on one line). Then left to right in each. */
    int row_id = 0, first_y = n ? order[0].y : 0;
    for (int i = 0; i < n; i++) {
        if (order[i].y - first_y > 8) {
            first_y = order[i].y;
            row_id++;
        }
        order[i].y = row_id * 12;
    }
    for (int i = 1; i < n; i++) {
        Placed p = order[i];
        int j = i;
        while (j > 0 && order[j - 1].y == p.y && order[j - 1].x > p.x) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = p;
    }
    static char line[600];
    int used = 0, row = -1000, prev_end = -1, prev_bottom = 0;
    for (int k = 0; k <= n; k++) {
        if (k == n || order[k].y / 12 != row) {
            if (used) {
                while (used > 0 && line[used - 1] == ' ') used--;
                line[used] = 0;
                printf("%s\n", line);
            }
            if (k == n) break;
            if (row != -1000 && items[order[k].index].y - prev_bottom > 12) printf("\n");
            row = order[k].y / 12;
            used = 0;
            prev_end = -1;
        }
        Item *it = &items[order[k].index];
        char label[160];
        const char *text;
        int len;
        if (it->kind == IT_IMAGE) {
            char alt[120] = "";
            attr(it->node, "alt", alt, sizeof(alt));
            strcpy(label, "[image");
            if (alt[0]) {
                strncat_safe(label, ": ", 3);
                strncat_safe(label, alt, 100);
            }
            strncat_safe(label, "]", 2);
            text = label;
            len = (int)strlen(label);
        } else if (it->kind == IT_CONTROL && is(it->node->tag, "svg")) {
            continue; /* icons */
        } else if (it->kind == IT_CONTROL) {
            char inner[160];
            control_label(it->node, inner, sizeof(inner));
            if (!inner[0] && is_text_control(it->node)) {
                strcpy(label, "[");
                strncat_safe(label, it->node->value && it->node->value[0] ? it->node->value : "________", 60);
                strncat_safe(label, "]", 2);
            } else if (inner[0]) {
                strcpy(label, "[");
                strncat_safe(label, inner, 150);
                strncat_safe(label, "]", 2);
            } else {
                char type[16] = "";
                attr(it->node, "type", type, sizeof(type));
                strcpy(label, !strcasecmp_word(type, "checkbox") ? (it->node->checked ? "[x]" : "[ ]")
                              : !strcasecmp_word(type, "radio") ? (it->node->checked ? "(*)" : "( )")
                                                                : "[ ]");
            }
            text = label;
            len = (int)strlen(label);
        } else {
            static char plain[600];
            len = ascii_text(pool + it->text, it->len, plain, sizeof(plain));
            text = plain;
        }
        int col = it->x / 8;
        if (prev_end >= 0) {
            /* Words a space apart (in any font size) are one space apart in
               the text; only wide gaps (table columns) keep their position. */
            int gap = it->x - prev_end, cell = it->kind == IT_TEXT && it->size ? it->size / 128 : 8;
            int space = gap > 0 ? 1 : 0;
            if (gap <= 2 * cell || col < used + space) col = used + space;
        }
        if (col > 500) col = 500;
        while (used < col && used < 590) line[used++] = ' ';
        for (int q = 0; q < len && used < 590; q++) line[used++] = text[q];
        /* (a link's word may be stretched over the space after it: measure the word) */
        prev_end = it->x + (it->kind == IT_TEXT ? font_width(it->face, it->bold, it->italic, it->size, pool + it->text, it->len) : it->w);
        if (it->y + it->h > prev_bottom || k == 0) prev_bottom = it->y + it->h;
        /* A link's last word gets [number] after it. */
        int link = it->kind == IT_TEXT || it->kind == IT_IMAGE ? it->link : -1;
        int next_link = -1;
        if (k + 1 < n && order[k + 1].y / 12 == row) {
            Item *next = &items[order[k + 1].index];
            next_link = next->kind == IT_TEXT || next->kind == IT_IMAGE ? next->link : -1;
        }
        if (link >= 0 && next_link != link) {
            char mark[16] = "[";
            number_text(mark + 1, (unsigned long long)link + 1);
            strncat_safe(mark, "]", 2);
            for (int q = 0; mark[q] && used < 590; q++) line[used++] = mark[q];
        }
    }
    free(order);
    if (link_count) {
        printf("\nLinks:\n");
        for (int i = 0; i < link_count; i++) {
            static char full[URL_MAX];
            resolve_url(base_url, links[i], full, sizeof(full));
            printf("%4d. %s\n", i + 1, full);
        }
    }
}

/* ================================================================ the window */

#pragma clang section bss="" data=""
static gui_window *win;
static void draw(void);
static void draw_status(void);
static void fit_page(void);
static int max_scroll(void);
static int view_height(void);
static void find_draw(void);
static char address[URL_MAX];
static int editing, selected_all, caret; /* the address bar: typing in it, at byte `caret` */
#define HISTORY_MAX 100
#pragma clang section bss=".rlmb$m" data=".rlmd$m" /* (each tab has these) */
static char *history[HISTORY_MAX], *ahead[HISTORY_MAX]; /* pages to go back to, and forward to; the nearest last */
static int history_count, ahead_count;
static int page_verified;       /* the site proved who it is */
static int unfinished;          /* loading its pictures was broken off, or has yet to begin */
static int asleep;              /* a tab of last time: its page is got when it is shown */
#pragma clang section bss="" data=""
static char hover_link[2048];   /* where the link under the pointer leads */
static int hot;                 /* what the pointer is over: a button, 1 to 4, HOT_NEW, or a tab */
enum { HOT_NEW = 10, HOT_TAB = 100, HOT_CLOSE = 200 };
static int bar_grab = -1;       /* the scroll bar is held, this far below its top */

/* Put the page showing now on one of the lists; the oldest goes when it is full. */
static void remember_page(char **list, int *count) {
    if (!current_url[0]) return;
    char *url = copy_of(current_url, (int)strlen(current_url));
    if (!url) return;
    if (*count == HISTORY_MAX) {
        free(list[0]);
        memmove(list, list + 1, (HISTORY_MAX - 1) * sizeof(list[0]));
        (*count)--;
    }
    list[(*count)++] = url;
}

static void forget_ahead(void) {
    while (ahead_count) free(ahead[--ahead_count]);
}

static int view_px(void) { return H - BAR - STATUS; } /* on the screen */
static int view_height(void) { return unzoomed(view_px()); } /* in the page's pixels */

static int max_scroll(void) {
    int m = page_height - view_height();
    return m > 0 ? m : 0;
}

static void start_editing(void) {
    editing = 1;
    selected_all = 1;
    snprintf(address, sizeof(address) - 20, "%s", current_url);
    offer_count = 0;
    offer_pick = -1;
    visits_save(1);
    marks_read();
    visited_read();
    caret = (int)strlen(address);
}

#define TABS_MAX 16
static int tabs[TABS_MAX], tab_count; /* their realms, left to right */
static struct { int what, realm; char *url; } tab_work[8];
static int tab_work_count, closing;   /* closing: the window is to go */
static char *closed_tabs[10];         /* addresses, the last one closed last */
static int closed_count;

static void tab_ask(int what, int tab, const char *url) {
    if (tab_work_count == 8 || dumping) return;
    tab_work[tab_work_count].what = what;
    tab_work[tab_work_count].realm = tab;
    tab_work[tab_work_count++].url = url ? copy_of(url, (int)strlen(url)) : NULL;
}

static int tab_of(int realm) {
    for (int i = 0; i < tab_count; i++)
        if (tabs[i] == realm) return i;
    return 0;
}

/* One of a tab's statics: where it is now, running or put away. */
static char *in_realm(int realm, char *what) { return realm == realm_now ? what : realm_list[realm].bss + (what - realm_bss_begin); }

static const char *tab_title(int i) {
    const char *title = in_realm(tabs[i], page_title);
    if (!title[0]) title = in_realm(tabs[i], current_url);
    return title[0] ? title : "New tab";
}

static int tab_width(void) {
    int w = (W - 46) / (tab_count ? tab_count : 1);
    return w > 210 ? 210 : w;
}

static void draw_tabs(void) {
    canvas *c = &win->pixels;
    int w = tab_width();
    ui_surface(c, 0, 0, W, TABS_H, 0, 0xBFD3E9, 0xA9C2DE);
    for (int i = 0; i < tab_count; i++) {
        int x = 6 + i * w, on = tabs[i] == shown_realm, lit = hot == HOT_TAB + i || hot == HOT_CLOSE + i, tw = w - 3;
        canvas part = {c->pixels, W, TABS_H, c->stride}; /* (the round corners at the bottom are cut off) */
        if (on) ui_shadow(&part, x, 5, tw, TABS_H + 6, 4, 60);
        ui_surface(&part, x, 5, tw, TABS_H + 6, 5, on ? 0xFFFFFF : lit ? 0xE3EDF8 : 0xD0DFF0, on ? 0xF8FBFE : lit ? 0xD3E2F3 : 0xBACFE6);
        ui_edge(&part, x, 5, tw, TABS_H + 6, 5, on ? 0x8FA9C6 : 0x9DB5D0);
        int cross = on || w > 90, left = x + 8;
        if (w > 60) {
            ui_icon(c, left, 11, 16, ICON_WEB);
            left += 22;
        }
        ui_text_fit(c, left, 11, x + tw - left - (cross ? 26 : 6), tab_title(i), UI_SIZE, 0, on ? UI_INK : ui_theme(0x3A4C63));
        if (cross) {
            if (hot == HOT_CLOSE + i) ui_box(c, x + tw - 22, 11, 17, 17, 3, 0xD9685C, 0xC04A3E);
            ui_text(c, x + tw - 18, 11, "\xC3\x97", 15, 0, hot == HOT_CLOSE + i ? 0xFFFFFF : UI_FAINT);
        }
    }
    int x = 6 + tab_count * w + 3;
    if (hot == HOT_NEW) ui_surface(c, x, 8, 26, 20, 4, 0xE3EDF8, 0xD3E2F3);
    ui_text(c, x + 8, 8, "+", 17, 0, tab_count < TABS_MAX ? UI_BLUE : ui_theme(0x8FA3BB));
}

#define ADDRESS_X 182
#define STAR_W 28

/* The button with three lines, and the star in the address bar. */
#define ZOOM_W 52
enum { HOT_PLACES = 5, HOT_STAR = 6, HOT_ZOOM = 7, HOT_MARK = 300 };

static int web_page(void) { return !strncasecmp(current_url, "http://", 7) || !strncasecmp(current_url, "https://", 8); }

static int mark_left(int i) { /* where a bookmark in the bar begins; -1: it does not fit */
    int x = 8;
    for (int k = 0; k <= i; k++) {
        int w = ui_text_width(marks[k].title, 12, 0);
        w = (w > 130 ? 130 : w) + 34;
        if (x + w > W - 8) return -1;
        if (k < i) x += w;
    }
    return x;
}

static int mark_at(int x, int y) {
    if (!marks_h || y < TABS_H + 44 || y >= BAR) return -1;
    for (int i = 0; i < mark_count; i++) {
        int left = mark_left(i), w = ui_text_width(marks[i].title, 12, 0);
        if (left < 0) break;
        if (x >= left && x < left + (w > 130 ? 130 : w) + 30) return i;
    }
    return -1;
}

static void draw_marks(canvas *c) {
    for (int i = 0; marks_h && i < mark_count; i++) {
        int x = mark_left(i), w = ui_text_width(marks[i].title, 12, 0);
        if (x < 0) break;
        if (w > 130) w = 130;
        if (hot == HOT_MARK + i) ui_pick(c, x, BAR - MARKS_H + 1, w + 30, MARKS_H - 5, 0);
        ui_icon(c, x + 5, BAR - MARKS_H + 4, 16, ICON_WEB);
        ui_text_fit(c, x + 25, BAR - MARKS_H + 5, w + 1, marks[i].title, 12, 0, UI_INK);
    }
}

#include "web/find.c"
#include "web/reader.c"
static int find_wanted(void) {
    if (!find_open || realm_now != shown_realm) return 0;
    find_fresh();
    return find_count > 0;
}

/* What is offered hangs under the address bar, over the page. */
#define OFFER_ROW 26
static int offer_at(int x, int y) {
    int top = TABS_H + 38;
    if (!editing || !offer_count || x < ADDRESS_X || x >= W - 8 || y < top + 3 || y >= top + 3 + offer_count * OFFER_ROW) return -1;
    return (y - top - 3) / OFFER_ROW;
}

static void draw_offers(void) {
    if (!editing || !offer_count) return;
    canvas *c = &win->pixels;
    int x = ADDRESS_X, y = TABS_H + 38, w = W - ADDRESS_X - 8;
    ui_card(c, x, y, w, offer_count * OFFER_ROW + 6);
    for (int i = 0; i < offer_count; i++) {
        int row = y + 3 + i * OFFER_ROW, half = w * 9 / 20;
        if (i == offer_pick) ui_pick(c, x + 3, row, w - 6, OFFER_ROW - 1, 1);
        if (offer[i].marked) ui_text(c, x + 10, row + 4, "\xE2\x98\x85", 14, 0, 0xE0A020);
        else ui_icon(c, x + 9, row + 5, 16, ICON_WEB);
        ui_text_fit(c, x + 34, row + 5, w - half - 44, bare(offer[i].url), UI_SIZE, 0, UI_BLUE);
        ui_text_fit(c, x + w - half, row + 5, half - 10, offer[i].title, UI_SIZE, 0, UI_FAINT);
    }
}

/* The keys changed the address: what fits now. */
static void show_offers(void);

static void draw_bar(void) {
    static const char *const SIGNS[4] = {"\xE2\x97\x84", "\xE2\x96\xBA", "\xE2\x86\xBB", "\xE2\x8C\x82"}; /* back, forward, again, home */
    canvas *c = &win->pixels;
    ui_toolbar(c, 0, TABS_H, W, BAR - TABS_H);
    draw_tabs();
    for (int i = 0; i < 4; i++) {
        int off = (i == 0 && !history_count) || (i == 1 && !ahead_count), size = i < 2 ? 13 : 18, x = 8 + i * 34;
        ui_button(c, x, TABS_H + 8, 30, 28, "", off ? UI_OFF : hot == i + 1 ? UI_LIT : 0);
        ui_text(c, x + (30 - ui_text_width(SIGNS[i], size, 0)) / 2, TABS_H + 8 + (28 - size * 5 / 4) / 2, SIGNS[i], size, 0, off ? ui_theme(0xA3AEBD) : UI_BLUE);
    }
    ui_button(c, 8 + 4 * 34, TABS_H + 8, 30, 28, "", hot == HOT_PLACES ? UI_LIT : 0);
    for (int i = 0; i < 3; i++) ui_box(c, 8 + 4 * 34 + 8, TABS_H + 16 + i * 5, 14, 2, 0, UI_BLUE, UI_BLUE);
    draw_marks(c);
    int x = ADDRESS_X, w = W - ADDRESS_X - 8, lock = page_verified && !editing ? 22 : 0;
    ui_field(c, x, TABS_H + 8, w, 28, editing ? address : "", editing && !selected_all ? caret : -1, "Type an address, or what to search for");
    if (editing && selected_all) {
        ui_edge(c, x, TABS_H + 8, w, 28, 3, 0x3C7FB1);
        int tw = ui_text_width(address, UI_SIZE, 0);
        if (tw) ui_box(c, x + 7, TABS_H + 13, tw < w - 14 ? tw + 2 : w - 12, 18, 0, ui_accent(0x3F7FC0), ui_accent(0x3F7FC0));
        ui_text_fit(c, x + 8, TABS_H + 14, w - 14, address, UI_SIZE, 0, 0xFFFFFF);
    } else if (!editing && current_url[0]) {
        ui_surface(c, x + 1, TABS_H + 9, w - 2, 26, 2, 0xFFFFFF, 0xFFFFFF);
        if (lock) ui_icon(c, x + 6, TABS_H + 14, 16, ICON_LOCK);
        ui_text_fit(c, x + 8 + lock, TABS_H + 14, w - 14 - lock - STAR_W - (page_zoom != 100 ? ZOOM_W : 0), !strcmp(current_url, PLACES_PAGE) ? "Bookmarks and history" : !strcmp(current_url, READER_PAGE) ? "Made simple to read (F9: back to the page)" : current_url, UI_SIZE, 0, UI_INK);
        if (page_zoom != 100) { /* how big the page is shown; a click: as it was */
            char text[12];
            snprintf(text, sizeof(text), "%d %%", page_zoom);
            ui_surface(c, x + w - STAR_W - ZOOM_W, TABS_H + 12, ZOOM_W - 4, 20, 4, hot == HOT_ZOOM ? 0xD3E2F3 : 0xEAF1F9, hot == HOT_ZOOM ? 0xC3D6EC : 0xDFE9F5);
            ui_text(c, x + w - STAR_W - ZOOM_W + (ZOOM_W - 4 - ui_text_width(text, 12, 0)) / 2, TABS_H + 15, text, 12, 0, UI_BLUE);
        }
        if (web_page()) {
            int kept = place_find(marks, mark_count, current_url) >= 0;
            ui_text(c, x + w - 23, TABS_H + 12, kept ? "\xE2\x98\x85" : "\xE2\x98\x86", 16, 0, kept ? 0xE0A020 : hot == HOT_STAR ? UI_BLUE : UI_FAINT);
        }
    }
}

static int shelf_hot = -1; /* what the pointer is over in the downloads */

static void draw_status(void) {
    canvas *c = &win->pixels;
    if (shelf_h) shelf_draw(c, H - STATUS, W, shelf_hot);
    ui_surface(c, 0, H - STATUS_H, W, STATUS_H, 0, 0xF8FBFE, 0xE4EDF6);
    ui_surface(c, 0, H - STATUS_H, W, 1, 0, 0xB4C5D8, 0xB4C5D8);
    ui_text_fit(c, 10, H - STATUS_H + 5, W - 40, hover_link[0] ? hover_link : status_text, 12, 0, UI_FAINT);
}

static void draw(void) {
    if (realm_now != shown_realm) { /* in a frame, or a tab behind: the window is drawn again soon */
        frames_changed = 1;
        return;
    }
    canvas *c = &win->pixels;
    draw_bar();

    canvas view = {c->pixels + (size_t)BAR * (size_t)c->stride, PAGE_W, view_px(), c->stride};
    if (page_paintable) paint_page(&view, scroll, 0, 0);
    int track = view_px();
    fill_rect(c, PAGE_W, BAR, SCROLLBAR, track, ui_theme(0xEFF3F8));
    ui_scrollbar(c, PAGE_W, BAR, SCROLLBAR, track, scroll, view_height(), page_height);
    draw_status();
    find_draw();
    draw_offers();
    gui_update(win, 0, 0, W, H);
}

static void show_offers(void) {
    static int had;
    if (!editing) had = 0;
    else if (had > offer_count) { /* (the page is seen again where some were) */
        had = offer_count;
        draw();
        return;
    }
    had = offer_count;
    draw_bar();
    draw_offers();
    gui_update(win, 0, 0, W, offer_count ? BAR + offer_count * OFFER_ROW + 20 : BAR);
}

/* A video has a new picture: draw that part of the page again. */
static void draw_videos(void) {
    int several;
    Node *n = media_picture_due(&several);
    if (!n || (editing && offer_count)) return;
    int down = zoomed(seen_moved(n, scroll)) - zoomed(scroll), x = zoomed(n->x), y = zoomed(n->y) + down, r = zoomed(n->x + n->w), b = zoomed(n->y + n->h) + down;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (r > PAGE_W) r = PAGE_W;
    if (b > view_px()) b = view_px();
    if (several) x = y = 0, r = PAGE_W, b = view_px();
    if (x >= r || y >= b) return;
    canvas *c = &win->pixels;
    canvas part = {c->pixels + (size_t)(BAR + y) * (size_t)c->stride + (size_t)x, r - x, b - y, c->stride};
    paint_page(&part, scroll, y, -x);
    if (find_open) { /* (it may be over it) */
        find_draw();
        gui_update(win, 0, BAR, PAGE_W, view_px());
        return;
    }
    gui_update(win, x, BAR + y, r - x, b - y);
}

static void set_window_title(void) {
    char title[40] = "Browser";
    if (page_title[0]) {
        strcpy(title, "Browser - ");
        size_t n = strlen(title);
        for (int i = 0; page_title[i] && n < sizeof(title) - 1; i++) title[n++] = page_title[i];
        title[n] = 0;
    }
    gui_set_title(win, title);
}

static void handle(gui_message *m);
static void after_js(void);
static void back(void);

/* Between pictures: redraw, and deal with anything the user did. */
static int image_progress(void) {
    relayout();
    if (scroll > max_scroll()) scroll = max_scroll();
    draw();
    gui_message m;
    unsigned page = page_epoch;
    while (gui_poll(&m) > 0) {
        handle(&m);
        if (m.type == MSG_CLOSE) closing = 1;
        if (navigate_requested || page != page_epoch) return 1; /* another page is showing now */
        if (closing || tab_work_count) return 1;                /* (the rest comes later: `unfinished`) */
    }
    return 0;
}

/* The element a #fragment names (id, or <a name>). */
static Node *fragment_target(const char *frag) {
    char want[512];
    int k = 0;
    for (const char *p = frag; *p && k < 511; p++) { /* %xx escapes */
        if (*p == '%' && hex_digit(p[1]) >= 0 && hex_digit(p[2]) >= 0) {
            want[k++] = (char)(hex_digit(p[1]) * 16 + hex_digit(p[2]));
            p += 2;
        } else {
            want[k++] = *p;
        }
    }
    want[k] = 0;
    if (!want[0]) return NULL;
    char v[512];
    for (Node *n = document; n; n = next_in_tree(n, document)) {
        if (n->type != NODE_ELEMENT) continue;
        if (attr(n, "id", v, sizeof(v)) && !strcmp(v, want)) return n;
        if (is(n->tag, "a") && attr(n, "name", v, sizeof(v)) && !strcmp(v, want)) return n;
    }
    return NULL;
}

static int max_scroll(void);

/* Scroll so that the #fragment's element is at the top. */
static void scroll_to_fragment(const char *url) {
    const char *hash = strchr(url, '#');
    Node *n = hash ? fragment_target(hash + 1) : NULL;
    if (!n) return;
    /* an element with no box of its own (an empty anchor): the next one with a box */
    for (Node *m = n; m && !(n->w || n->h); m = next_in_tree(m, document)) {
        if (m->type == NODE_ELEMENT && (m->w || m->h)) {
            n = m;
            break;
        }
    }
    scroll = n->y > 4 ? n->y - 4 : 0;
    if (scroll > max_scroll()) scroll = max_scroll();
    page_scroll_y = scroll;
}

/* Is `url` the page already showing (apart from its #fragment)? */
static int same_page(const char *url) {
    const char *a = strchr(url, '#'), *b = strchr(current_url, '#');
    size_t la = a ? (size_t)(a - url) : strlen(url), lb = b ? (size_t)(b - current_url) : strlen(current_url);
    return la == lb && !strncmp(url, current_url, la) && document;
}

/* A frame goes to another page. */
static void frame_go(const char *url, const char *post) {
    static char target[2048], body[8192];
    strncpy(target, url, sizeof(target) - 1);
    if (post) strncpy(body, post, sizeof(body) - 1);
    load(target, post ? body : NULL);
    load_images(NULL);
    page_finish();
    relayout();
    frames_changed = 1;
}

static void finish_page(int fresh);

static void note_verified(void) { page_verified = !strncmp(current_url, "https://", 8) && strstr(status_text, "identity verified") != NULL; }

static int typing_next; /* a new tab: what is typed from now on is its address */

static void go(const char *url, int remember, const char *post);
static int asking; /* load_again is at work */

/* The same page again: whatever was kept, the servers are asked. */
static void load_again(void) {
    asking = 1;
    go(current_url, 0, NULL);
    asking = 0;
}

static void go(const char *url, int remember, const char *post) {
    if (realm_now != shown_realm) {
        frame_go(url, post);
        return;
    }
    if (!post && !dumping && strchr(url, '#') && same_page(url)) { /* a place in this page: just scroll there */
        if (remember) {
            remember_page(history, &history_count);
            forget_ahead();
        }
        editing = 0;
        strncpy(current_url, url, sizeof(current_url) - 1);
        current_url[sizeof(current_url) - 1] = 0;
        scroll_to_fragment(url);
        draw();
        return;
    }
    navigate_requested = 1;
    cache_ask = asking;
    if (remember && !dumping) {
        remember_page(history, &history_count);
        forget_ahead();
    }
    hover_link[0] = 0;
    strcpy(status_text, "Loading ");
    strncat_safe(status_text, url, sizeof(status_text) - 10);
    editing = 0;
    if (!dumping) draw();
    static char target[2048];
    strcpy(target, url);
    static char body[8192];
    if (post) strcpy(body, post);
    load(target, post ? body : NULL);
    scroll = 0;
    navigate_requested = 0;
    if (dumping) return;
    note_verified();
    scroll_to_fragment(current_url);
    set_window_title();
    if (typing_next) {
        typing_next = 0;
        start_editing();
        address[0] = 0;
        caret = selected_all = 0;
    }
    draw();
    finish_page(1);
}

/* The shown tab's page is there: get its pictures, and tell its scripts
   (not `fresh`: going on with that). */
static void finish_page(int fresh) {
    int fragment_scroll = scroll;
    char saved_status[200];
    strcpy(saved_status, status_text);
    unfinished = 0;
    if (load_images(image_progress)) {
        if (closing || tab_work_count) {
            unfinished = 1;
            strcpy(status_text, saved_status);
        }
    } else {
        strcpy(status_text, saved_status);
        page_finish();
        relayout();
        /* pictures moved things down: the #place again, unless the user scrolled meanwhile */
        if (fresh && scroll == fragment_scroll) scroll_to_fragment(current_url);
        draw();
        after_js();
    }
}

static int tabs_changed; /* a title in the strip */

/* The same in a frame, a worker, or a tab behind the shown one. */
static void frame_after_js(void) {
    run_microtasks();
    if (js_navigate) {
        char *url = js_navigate;
        js_navigate = NULL;
        if (strncmp(url, "rdx-back:", 9) && document) frame_go(url, NULL);
        free(url);
        return;
    }
    if ((dom_dirty || script_laid_out) && document) {
        script_laid_out = 0;
        if (realm_list[realm_now].kind == REALM_PAGE && update_page_title()) tabs_changed = 1; /* (a tab behind) */
        init_controls_mode(1);
        collect_links();
        relayout();
        dom_dirty = 0;
        pictures_new = 0;
        load_images(NULL);
        if (pictures_new || dom_dirty) relayout();
        frames_changed = 1;
    }
    if (repaint_wanted) {
        repaint_wanted = 0;
        frames_changed = 1;
    }
    js_maybe_gc();
}

/* After scripts ran (an event, a timer): do what they asked for. */
static void after_js(void) {
    if (realm_now != shown_realm) {
        frame_after_js();
        return;
    }
    if (js_navigate) {
        char *url = js_navigate;
        js_navigate = NULL;
        if (!strncmp(url, "rdx-back:", 9)) back();
        else go(url, 1, NULL);
        free(url);
        return;
    }
    page_breathe(); /* (between a script and the layout, and before collecting: each may take long) */
    int redraw = 0;
    u64 t[5];
    t[0] = t[1] = t[2] = uptime_ms();
    if (js_alert[0]) {
        strcpy(status_text, js_alert);
        js_alert[0] = 0;
        redraw = 1;
    }
    if (dom_dirty || script_laid_out) {
        script_laid_out = 0;
        if (update_page_title()) set_window_title();
        init_controls_mode(1);
        collect_links();
        t[1] = uptime_ms();
        relayout();
        dom_dirty = 0;
        pictures_new = 0;
        if (!pictures_behind()) load_images(NULL);
        if (pictures_new || dom_dirty) relayout();
        t[2] = uptime_ms();
        redraw = 1;
    }
    if (repaint_wanted) {
        repaint_wanted = 0;
        redraw = 1;
    }
    if (js_scroll_to >= 0) {
        scroll = js_scroll_to;
        if (scroll > max_scroll()) scroll = max_scroll();
        js_scroll_to = -1;
        redraw = 1;
    }
    page_scroll_y = scroll;
    lazy_look();
    t[3] = uptime_ms();
    if (redraw) draw();
    t[4] = uptime_ms();
    page_breathe();
    js_maybe_gc();
    if (uptime_ms() - t[0] > 60 && getenv("BROWSER_TIMING"))
        printf("[page] controls and links %d ms, layout %d, scrolling %d, drawing %d, collecting %d\n", (int)(t[1] - t[0]), (int)(t[2] - t[1]), (int)(t[3] - t[2]), (int)(t[4] - t[3]), (int)(uptime_ms() - t[4]));
}

static void forward(void) {
    if (!ahead_count) return;
    char *url = ahead[--ahead_count];
    remember_page(history, &history_count);
    go(url, 0, NULL);
    free(url);
}

static void back(void) {
    if (!history_count) return;
    remember_page(ahead, &ahead_count);
    char *url = history[--history_count];
    go(url, 0, NULL);
    free(url);
}

static JsObj *mouse_event(const char *type, int bubbles, Node *t, int x, int vy, int buttons);

static void scroll_by(int dy) {
    int was = scroll;
    scroll += dy;
    if (scroll > max_scroll()) scroll = max_scroll();
    if (scroll < 0) scroll = 0;
    if (scroll != was) {
        page_scroll_y = scroll;
        page_scrolled = 1; /* (the event comes from the event loop) */
        render_due = 1;
        lazy_look();
    }
    draw();
}

/* The wheel turned over (x, vy) of the page's view: scroll what is there. */
static void wheel(int x, int vy, int dy) {
    if (!document || vy < 0 || x >= PAGE_ROOM) {
        scroll_by(dy);
        return;
    }
    Node *over = node_at(x, vy + scroll, scroll);
    if (js_enabled && global_obj && over) {
        JsObj *e = mouse_event("wheel", 1, over, x, vy, 0);
        prop_set_raw(e, intern_c("deltaX"), v_num(0), 0);
        prop_set_raw(e, intern_c("deltaY"), v_num(dy), 0);
        prop_set_raw(e, intern_c("deltaMode"), v_num(0), 0);
        int prevented = js_dispatch(over, e);
        run_microtasks();
        if (dom_dirty || js_navigate) after_js();
        if (prevented || navigate_requested) return;
    }
    Node *n = scroller_at(x, vy + scroll, scroll, dy);
    if (n && scroll_element(n, n->scroll_left, n->scroll_top + dy)) {
        relayout();
        dom_dirty = 0;
        draw();
        return;
    }
    scroll_by(dy);
}

/* Move the keyboard to the next (or previous) form field. */
static void focus_next(int backwards) {
    static Node *list[512];
    int count = 0, at = -1;
    for (Node *n = document; n && count < 512; n = next_in_tree(n, document)) {
        if (n->type == NODE_ELEMENT && (is(n->tag, "input") || is(n->tag, "textarea") || is(n->tag, "select") || is(n->tag, "button")) &&
            n->style.display != D_NONE && n->w > 0) {
            char type[16] = "";
            attr(n, "type", type, sizeof(type));
            if (!strcasecmp_word(type, "hidden")) continue;
            if (n == focused_node) at = count;
            list[count++] = n;
        }
    }
    if (!count) return;
    at = backwards ? (at <= 0 ? count - 1 : at - 1) : (at + 1) % count;
    focused_node = list[at];
    /* Bring it into view. */
    if (focused_node->y < scroll || focused_node->y + focused_node->h > scroll + view_height())
        scroll = focused_node->y - view_height() / 3;
    if (scroll > max_scroll()) scroll = max_scroll();
    if (scroll < 0) scroll = 0;
    draw();
}

static const char *page_base(void) { return base_url; }

static int page_mods; /* Shift, Ctrl... held with the last key or click */

/* 0: not a key for a field. */
static int type_into(Node *n, int k) {
    int did = field_key(n, k, page_mods);
    if (did == 2) js_fire(n, "input", 1, 0);
    if (did) draw();
    return did;
}

/* A key for scripts: keydown at the focused element (or the page).
   Returns 1 if a script prevented the browser's own handling. */
static int key_event(int k) {
    if (!js_enabled || !global_obj) return 0;
    const char *name = NULL;
    int code = k;
    switch (k) {
    case '\n': name = "Enter"; code = 13; break;
    case 8: name = "Backspace"; break;
    case '\t': name = "Tab"; code = 9; break;
    case KEY_ESCAPE: name = "Escape"; code = 27; break;
    case KEY_UP: name = "ArrowUp"; code = 38; break;
    case KEY_DOWN: name = "ArrowDown"; code = 40; break;
    case KEY_LEFT: name = "ArrowLeft"; code = 37; break;
    case KEY_RIGHT: name = "ArrowRight"; code = 39; break;
    case KEY_PAGE_UP: name = "PageUp"; code = 33; break;
    case KEY_PAGE_DOWN: name = "PageDown"; code = 34; break;
    case KEY_HOME: name = "Home"; code = 36; break;
    case KEY_END: name = "End"; code = 35; break;
    case KEY_DELETE: name = "Delete"; code = 46; break;
    }
    char ch[5];
    if (!name) {
        if (!key_text(k, ch)) return 0;
        name = ch;
        code = k >= 'a' && k <= 'z' ? k - 32 : k;
    }
    JsObj *e = new_event("keydown", 1, 1);
    prop_set_raw(e, intern_c("key"), v_str(str_c(name)), 0);
    prop_set_raw(e, intern_c("code"), v_str(str_c(name)), 0);
    prop_set_raw(e, intern_c("keyCode"), v_num(code), 0);
    prop_set_raw(e, intern_c("which"), v_num(code), 0);
    Node *target = focused_node ? focused_node : body_element;
    int prevented = js_dispatch(target, e);
    JsObj *up = new_event("keyup", 1, 1);
    prop_set_raw(up, intern_c("key"), v_str(str_c(name)), 0);
    prop_set_raw(up, intern_c("keyCode"), v_num(code), 0);
    js_dispatch(target, up);
    return prevented;
}

static void key(int k) {
    if (editing) {
        int n = (int)strlen(address);
        if (k == CTRL('C') || k == CTRL('X')) { /* (what is chosen is all of it) */
            gui_clipboard_set(address, n);
            if (k == CTRL('C')) return;
        }
        if (selected_all && (key_types(k) || k == 8 || k == KEY_DELETE || k == CTRL('V') || k == CTRL('X'))) {
            address[0] = 0;
            n = caret = 0;
            if (k == 8 || k == KEY_DELETE || k == CTRL('X')) k = 0;
        }
        if ((k == KEY_DOWN || k == KEY_UP) && !offer_count) offers_find(selected_all ? "" : address);
        if ((k == KEY_DOWN || k == KEY_UP) && offer_count) {
            offer_pick = k == KEY_DOWN ? (offer_pick + 1) % offer_count : offer_pick <= 0 ? offer_count - 1 : offer_pick - 1;
            snprintf(address, sizeof(address) - 20, "%s", offer[offer_pick].url);
            caret = (int)strlen(address);
            selected_all = 0;
            show_offers();
            return;
        }
        if (k == '\n') {
            static char url[URL_MAX + 10];
            if (!strstr(address, "://") && address[0] != '/' && address[0] != '.' && strchr(address, '.') && !strstr(address, ".htm") &&
                !strchr(address, ' ')) {
                strcpy(url, "https://");
                strncat_safe(url, address, URL_MAX - 10);
            } else if (strchr(address, ' ') || (!strchr(address, '.') && address[0] != '/' && !strstr(address, "://"))) {
                /* Words, not an address: search for them. */
                strcpy(url, "https://html.duckduckgo.com/html/?q=");
                url_encode(url, sizeof(url), address);
            } else {
                strcpy(url, address);
            }
            go(url, 1, NULL);
        } else if (k == KEY_ESCAPE) {
            editing = 0;
            draw();
            return;
        } else if (k == CTRL('A')) {
            selected_all = 1;
            caret = n;
            show_offers();
            return;
        } else if (k == KEY_LEFT) {
            if (selected_all) caret = 0;
            else text_edit(address, 1001, &caret, k);
        } else if (k == CTRL('U') || k == CTRL('X')) {
            address[0] = 0;
            caret = 0;
        } else if (k == CTRL('V')) {
            char clip[1000];
            int got = gui_clipboard_get(clip, sizeof(clip)), kept = 0;
            for (int i = 0; i < got; i++) /* (the ends of lines are left out) */
                if ((unsigned char)clip[i] >= 32) clip[kept++] = clip[i];
            if (n + kept < 1000) {
                memmove(address + caret + kept, address + caret, (size_t)(n - caret + 1));
                memcpy(address + caret, clip, (size_t)kept);
                caret += kept;
            }
        } else {
            text_edit(address, 1001, &caret, k);
        }
        selected_all = 0;
        if (!editing) return; /* (it went there) */
        int typed = k == 0 || k == 8 || k == KEY_DELETE || key_types(k) || k == CTRL('V') || k == CTRL('X') || k == CTRL('U');
        if (typed) {
            if (address[0]) offers_find(address);
            else offer_count = 0;
        }
        show_offers(); /* (not the page, which may be slow to draw) */
        return;
    }
    if (key_event(k) || js_navigate) {
        after_js();
        return;
    }
    if (k == '\t') {
        focus_next(0);
        return;
    }
    Node *f = focused_node;
    if (f && is_text_control(f)) {
        if (k == '\n' && !is(f->tag, "textarea")) {
            if (form_of(f)) submit(form_of(f), NULL);
            return;
        }
        if (k == KEY_ESCAPE) {
            focused_node = NULL;
            draw();
            return;
        }
        if (type_into(f, k)) return;
    } else if (f && (k == '\n' || k == ' ')) {
        if (activate(f) && !navigate_requested) {
            relayout();
            draw();
        }
        return;
    }
    int page = view_height() - 40;
    switch (k) {
    case KEY_DOWN: scroll_by(54); break;
    case KEY_UP: scroll_by(-54); break;
    case KEY_PAGE_DOWN: case ' ': scroll_by(page); break;
    case KEY_PAGE_UP: scroll_by(-page); break;
    case KEY_HOME: scroll_by(-scroll); break;
    case KEY_END: scroll_by(max_scroll()); break;
    case 8: back(); break;
    case CTRL('L'):
        start_editing();
        draw();
        break;
    case CTRL('R'): load_again(); break;
    case CTRL('C'): sel_copy(); break;
    case CTRL('A'):
        sel_all();
        draw();
        break;
    }
}

static int is_checkbox(Node *n) {
    char type[16] = "";
    return n && n->type == NODE_ELEMENT && is(n->tag, "input") && attr(n, "type", type, sizeof(type)) && !strcasecmp_word(type, "checkbox");
}

/* A checkbox clicked (directly, or through its label): as in browsers, it
   changes before the click event, back again if a script cancels it,
   and input and change follow. */
static void checkbox_clicked(Node *box, int already_toggled, int prevented) {
    if (!already_toggled) box->checked = !box->checked;
    if (prevented) {
        box->checked = !box->checked;
        return;
    }
    js_fire(box, "input", 1, 0);
    js_fire(box, "change", 1, 0);
}

static JsObj *mouse_event(const char *type, int bubbles, Node *t, int x, int vy, int buttons);

static Node *control_for_label(Node *label) {
    char id[64], other[64];
    if (attr(label, "for", id, sizeof(id))) {
        for (Node *o = document; o; o = next_in_tree(o, document)) {
            if (o->type == NODE_ELEMENT && attr(o, "id", other, sizeof(other)) && !strcmp(id, other)) return o;
        }
        return NULL;
    }
    for (Node *o = label; o; o = next_in_tree(o, label)) {
        if (o->type == NODE_ELEMENT && (is(o->tag, "input") || is(o->tag, "select") || is(o->tag, "textarea"))) return o;
    }
    return NULL;
}

/* The toolbar button at a place: 1 to 6, or 0. */
static int button_at(int x, int y) {
    if (y >= TABS_H + 8 && y < TABS_H + 36 && x >= 8 + 4 * 34 && x < 8 + 4 * 34 + 30) return HOT_PLACES;
    if (y >= TABS_H + 8 && y < TABS_H + 36 && x >= W - 8 - STAR_W && x < W - 8 && !editing && web_page()) return HOT_STAR;
    if (y >= TABS_H + 8 && y < TABS_H + 36 && x >= W - 8 - STAR_W - ZOOM_W && x < W - 8 - STAR_W && !editing && page_zoom != 100) return HOT_ZOOM;
    if (mark_at(x, y) >= 0) return HOT_MARK + mark_at(x, y);
    return y >= TABS_H + 8 && y < TABS_H + 36 && x >= 8 && x < 8 + 4 * 34 && (x - 8) % 34 < 30 ? 1 + (x - 8) / 34 : 0;
}

/* What is in the strip of tabs at a place. */
static int tab_at(int x, int y) {
    int w = tab_width();
    if (x < 6 || y < 5 || y >= TABS_H) return 0;
    int i = (x - 6) / w, in = (x - 6) % w;
    if (i >= tab_count) return x >= 6 + tab_count * w && x < 6 + tab_count * w + 30 ? HOT_NEW : 0;
    return (tabs[i] == shown_realm || w > 90) && in >= w - 26 && in < w - 5 ? HOT_CLOSE + i : HOT_TAB + i;
}

/* Where the link at (x, vy) of the page's view (on the screen) leads, or "". */
static void link_at(int x, int vy, char *out, size_t max) {
    out[0] = 0;
    if (!document) return;
    x = unzoomed(x), vy = unzoomed(vy);
    int i = item_at(x, vy + scroll, scroll), link = i >= 0 ? items[i].link : -1;
    if (i >= 0 && link < 0 && items[i].node) link = link_of(real_node(items[i].node));
    if (link >= 0 && link < link_count) resolve_url(base_url, links[link], out, max);
}

/* How long the scroll bar's handle is, and where (as ui_scrollbar draws it). */
static int thumb_size(void) {
    int track = view_px(), seen = view_height(), size = page_height > seen ? (int)((long long)track * seen / page_height) : track;
    return size < 28 ? 28 : size;
}
static int thumb_top(void) { return max_scroll() ? (int)((long long)(view_px() - thumb_size()) * scroll / max_scroll()) : 0; }

/* The scroll bar's handle follows the pointer. */
static void drag_bar(int vy) {
    int room = view_px() - thumb_size();
    if (room > 0) scroll_by((int)((long long)(vy - bar_grab) * max_scroll() / room) - scroll);
}

/* The pointer moved with no button held: light the buttons, and say where a
   link leads. */
static void hover(int x, int y) {
    if (editing && offer_count) {
        int row = offer_at(x, y);
        if (row >= 0 && row != offer_pick) offer_pick = row, show_offers();
        if (row >= 0) return;
    }
    int over_shelf = shelf_h && y >= H - STATUS && y < H - STATUS_H ? shelf_at(x, W) : -1;
    if (over_shelf != shelf_hot) {
        shelf_hot = over_shelf;
        draw_status();
        gui_update(win, 0, H - STATUS, W, STATUS);
    }
    int on_find = find_at(x, y);
    if (on_find != find_hot && find_open) {
        find_hot = on_find;
        find_draw();
        gui_update(win, find_x(), BAR, FIND_W + 14, FIND_H + 14);
    }
    int on = y < TABS_H ? tab_at(x, y) : button_at(x, y);
    if (on != hot) {
        hot = on;
        draw_bar();
        gui_update(win, 0, 0, W, BAR);
    }
    static char leads[2048];
    leads[0] = 0;
    if (!on_find && x >= 0 && x < PAGE_W && y >= BAR && y < H - STATUS) link_at(x, y - BAR, leads, sizeof(leads));
    if (on == HOT_PLACES) strcpy(leads, "Bookmarks and history (Ctrl+Shift+O)");
    if (on == HOT_ZOOM) strcpy(leads, "Show this site at 100 % again (Ctrl+0)");
    if (on == HOT_STAR) strcpy(leads, place_find(marks, mark_count, current_url) >= 0 ? "Forget this bookmark (Ctrl+D)" : "Keep this page as a bookmark (Ctrl+D)");
    if (on >= HOT_MARK) snprintf(leads, sizeof(leads), "%s", marks[on - HOT_MARK].url);
    else if (on >= HOT_TAB) snprintf(leads, sizeof(leads), "%s", tab_title(on % 100));
    if (on == HOT_NEW) strcpy(leads, "A new tab (Ctrl+T)");
    if (page_verified && x >= ADDRESS_X && x < ADDRESS_X + 26 && y >= TABS_H + 8 && y < TABS_H + 36) strcpy(leads, "The connection is encrypted, and the site proved who it is");
    if (strcmp(leads, hover_link)) {
        strcpy(hover_link, leads);
        draw_status();
        gui_update(win, 0, H - STATUS, W, STATUS);
    }
}

static void fit_page(void);
static void mark_this(void);
static void click(int x, int y) {
    if (find_at(x, y) && !(editing && offer_count)) {
        editing = 0;
        find_press(x, y);
        return;
    }
    if (find_typing) {
        find_typing = 0;
        find_draw();
        gui_update(win, find_x(), BAR, FIND_W + 14, FIND_H + 14);
    }
    if (offer_at(x, y) >= 0) {
        static char url[URL_MAX];
        strcpy(url, offer[offer_at(x, y)].url);
        go(url, 1, NULL);
        return;
    }
    if (y < TABS_H) {
        int on = tab_at(x, y);
        if (on == HOT_NEW) tab_ask(TAB_OPEN, 0, NULL);
        else if (on >= HOT_CLOSE) tab_ask(TAB_CLOSE, tabs[on - HOT_CLOSE], NULL);
        else if (on >= HOT_TAB) tab_ask(TAB_SHOW, tabs[on - HOT_TAB], NULL);
        return;
    }
    if (y < BAR) {
        int on = button_at(x, y);
        if (on == 1) back();
        else if (on == 2) forward();
        else if (on == 3) load_again();
        else if (on == 4) go(HOME, 1, NULL);
        else if (on == HOT_PLACES) go(PLACES_PAGE, 1, NULL);
        else if (on == HOT_STAR) mark_this();
        else if (on == HOT_ZOOM) zoom_set(100);
        else if (on >= HOT_MARK) {
            static char url[URL_MAX];
            snprintf(url, sizeof(url), "%s", marks[on - HOT_MARK].url);
            go(url, 1, NULL);
        }
        else if (x >= ADDRESS_X && !editing) {
            start_editing();
            draw_bar();
            gui_update(win, 0, 0, W, BAR);
        } else if (x >= ADDRESS_X) { /* the caret goes where the click was */
            int n = (int)strlen(address);
            selected_all = 0;
            caret = n;
            if (ui_text_width(address, UI_SIZE, 0) < W - ADDRESS_X - 26) {
                char part[sizeof(address)];
                strcpy(part, address);
                while (caret > 0 && ui_text_width(part, UI_SIZE, 0) > x - ADDRESS_X - 5) part[--caret] = 0;
            }
            draw_bar();
            gui_update(win, 0, 0, W, BAR);
        }
        return;
    }
    if (editing) {
        editing = 0;
        draw();
    }
    if (y >= H - STATUS) {
        if (y < H - STATUS_H && shelf_click(x, W)) {
            fit_page();
            draw();
        }
        return;
    }
    int vy = y - BAR;
    if (x >= PAGE_W) {
        int top = thumb_top(), size = thumb_size();
        if (!max_scroll()) return;
        bar_grab = vy >= top && vy < top + size ? vy - top : size / 2;
        drag_bar(vy);
        return;
    }
    static char leads[2048];
    leads[0] = 0;
    link_at(x, vy, leads, sizeof(leads));
    field_drag = 0;
    x = unzoomed(x), vy = unzoomed(vy); /* (from here on in the page's pixels) */
    if (!leads[0] && sel_press(x, vy + scroll, scroll, page_mods & MOD_SHIFT)) draw();
    if (leads[0]) sel_drag = 0;
    user_clicking = 1;
    user_clicked = uptime_ms();
    click_page(x, vy);
    user_clicking = 0;
    if (frames_changed) {
        frames_changed = 0;
        draw();
    }
}

/* A click at (x, vy) in the page's view (in the running realm). */
static void marks_changed(void);
static int click_page(int x, int vy) {
    for (Node *f = node_at(x, vy + scroll, scroll); f; f = f->parent) { /* in a frame: its page's */
        if (f->type == NODE_ELEMENT && is(f->tag, "iframe") && frame_click(f, x, vy + scroll - seen_moved(f, scroll))) return 1;
    }
    int i = item_at(x, vy + scroll, scroll);
    Node *target = i >= 0 ? real_node(items[i].node) : NULL;
    if (i < 0 || items[i].kind == IT_RECT) { /* not on text: the innermost box there */
        Node *box = node_at(x, vy + scroll, scroll);
        if (box) target = box;
    } else { /* (something see-through may be in front of the text) */
        Node *box = node_at(x, vy + scroll, scroll);
        if (box && layers[node_layer(box)].rank > layers[node_layer(items[i].node)].rank) {
            target = box;
            i = -1;
        }
    }
    static char href[2048];
    href[0] = 0;
    Node *toggled = NULL;
    int link = i >= 0 ? items[i].link : target ? link_of(target) : -1;
    if (link >= 0 && link < link_count) resolve_url(base_url, links[link], href, sizeof(href));
    /* Scripts first: they may handle the click themselves. */
    if (js_enabled && global_obj) {
        Node *t = target ? target : body_element;
        if (is_checkbox(t)) { /* (changed before the click is seen) */
            t->checked = !t->checked;
            toggled = t;
        }
        static const char *const before[] = {"pointerover", "pointerenter", "mouseover", "mouseenter", "pointermove", "mousemove",
                                             "pointerdown", "mousedown", "focus", "pointerup", "mouseup"};
        int prevented = 0;
        for (int k = 0; k < 12; k++) { /* the events a real click makes, then the click */
            JsObj *e = new_event(k < 11 ? before[k] : "click", k < 11 ? strcmp(before[k], "mouseenter") && strcmp(before[k], "pointerenter") && strcmp(before[k], "focus") : 1, 1);
            prop_set_raw(e, intern_c("clientX"), v_num(x), 0);
            prop_set_raw(e, intern_c("clientY"), v_num(vy), 0);
            prop_set_raw(e, intern_c("pageX"), v_num(x), 0);
            prop_set_raw(e, intern_c("pageY"), v_num(vy + scroll), 0);
            prop_set_raw(e, intern_c("screenX"), v_num(x + 112), 0);
            prop_set_raw(e, intern_c("screenY"), v_num(vy + 112 + BAR), 0);
            prop_set_raw(e, intern_c("offsetX"), v_num(t && t->w ? x - t->x : 0), 0);
            prop_set_raw(e, intern_c("offsetY"), v_num(t && t->h ? vy + scroll - t->y - seen_moved(t, scroll) : 0), 0);
            prop_set_raw(e, intern_c("button"), v_num(0), 0);
            prop_set_raw(e, intern_c("buttons"), v_num(k >= 6 && k < 9 ? 1 : 0), 0);
            prop_set_raw(e, intern_c("which"), v_num(1), 0);
            prop_set_raw(e, intern_c("detail"), v_num(1), 0);
            prop_set_raw(e, intern_c("pointerId"), v_num(1), 0);
            prop_set_raw(e, intern_c("pointerType"), v_str(intern_c("mouse")), 0);
            prop_set_raw(e, intern_c("isPrimary"), v_bool(1), 0);
            int p = js_dispatch(t, e);
            if (k == 11) prevented = p;
            if (js_navigate) break;
        }
        if (toggled) {
            focused_node = toggled;
            checkbox_clicked(toggled, 1, prevented);
            after_js();
            relayout();
            draw();
            return 1;
        }
        if (prevented || js_navigate) {
            after_js();
            return 1;
        }
        if (dom_dirty) after_js(); /* (the clicked node is still there: scripts hold it) */
    }
    /* Form controls and labels. */
    for (Node *n = target; n && n != document; n = n->parent) {
        if (n->type != NODE_ELEMENT) continue;
        if (media_click(n, zoomed(x - n->x - n->style.border[3]), zoomed(vy + scroll - n->y - seen_moved(n, scroll) - n->style.border[0]))) {
            after_js();
            draw();
            return 1;
        }
        if (is(n->tag, "input") || is(n->tag, "select") || is(n->tag, "textarea") || is(n->tag, "button")) {
            int again = focused_node == n;
            focused_node = n;
            if (is_text_control(n)) {
                field_click(n, x, vy + scroll - seen_moved(n, scroll), again && (page_mods & MOD_SHIFT));
                field_drag = 1;
                sel_drag = sel_on = 0;
            } else if (activate(n)) {
                if (navigate_requested) return 1;
                relayout();
            }
            draw();
            return 1;
        }
        if (is(n->tag, "label")) {
            Node *control = control_for_label(n);
            if (control && is_checkbox(control) && js_enabled && global_obj) { /* the label clicks its checkbox */
                focused_node = control;
                control->checked = !control->checked;
                int p = js_dispatch(control, mouse_event("click", 1, control, x, vy, 0));
                checkbox_clicked(control, 1, p);
                after_js();
                relayout();
                draw();
                return 1;
            }
            if (control) {
                focused_node = control;
                if (!is_text_control(control)) activate(control);
                if (navigate_requested) return 1;
                relayout();
                draw();
                return 1;
            }
        }
    }
    if (href[0]) {
        char *url = href;
        if (!strncasecmp(url, "javascript:", 11)) { /* run it */
            if (js_enabled && global_obj) {
                js_run_script(url + 11, (int)strlen(url + 11), "link");
                run_microtasks();
                after_js();
            }
            return 1;
        }
        if (!strncasecmp(url, "mailto:", 7)) return 1;
        if (!strncasecmp(url, "rdx-proceed:", 12)) { /* the user chose to open an unverified site */
            allow_insecure(url + 12);
            go(url + 12, 0, NULL);
            return 1;
        }
        if (!strncasecmp(url, "rdx-forget:", 11)) { /* (only on the page that has them) */
            if (!strcmp(current_url, PLACES_PAGE)) {
                int was = scroll;
                places_forget(url + 11);
                marks_changed();
                go(PLACES_PAGE, 0, NULL);
                scroll_by(was);
            }
            return 1;
        }
        char named[120] = "";
        for (Node *a = target; a && a != document; a = a->parent)
            if (a->type == NODE_ELEMENT && is(a->tag, "a") && has_attr(a, "download")) {
                attr(a, "download", named, sizeof(named));
                if (strncasecmp(url, "http", 4) && strncasecmp(url, "blob:", 5)) break;
                download_start(url, named[0] ? named : NULL);
                fit_page();
                draw();
                return 1;
            }
        if (download_wanted(url)) {
            download_start(url, NULL);
            fit_page();
            draw();
            return 1;
        }
        char where[32] = ""; /* (a link that asks for a window of its own gets a tab) */
        for (Node *a = target; a && a != document && !where[0]; a = a->parent)
            if (a->type == NODE_ELEMENT && is(a->tag, "a")) attr(a, "target", where, sizeof(where));
        if (!strncasecmp(where, "_blank", 7)) tab_ask(TAB_OPEN, 0, url);
        else go(url, 1, NULL);
        return 1;
    }
    if (focused_node) {
        focused_node = NULL;
        draw();
    }
    return 1;
}

static JsObj *mouse_event(const char *type, int bubbles, Node *t, int x, int vy, int buttons) {
    JsObj *e = new_event(type, bubbles, 1);
    prop_set_raw(e, intern_c("clientX"), v_num(x), 0);
    prop_set_raw(e, intern_c("clientY"), v_num(vy), 0);
    prop_set_raw(e, intern_c("pageX"), v_num(x), 0);
    prop_set_raw(e, intern_c("pageY"), v_num(vy + scroll), 0);
    prop_set_raw(e, intern_c("offsetX"), v_num(t && t->w ? x - t->x : 0), 0);
    prop_set_raw(e, intern_c("offsetY"), v_num(t && t->h ? vy + scroll - t->y - seen_moved(t, scroll) : 0), 0);
    prop_set_raw(e, intern_c("button"), v_num(0), 0);
    prop_set_raw(e, intern_c("buttons"), v_num(buttons), 0);
    prop_set_raw(e, intern_c("which"), v_num(1), 0);
    prop_set_raw(e, intern_c("detail"), v_num(1), 0);
    return e;
}

static int last_buttons;

static int win_there(void) { return win && !dumping; }
static void window_size(void) {
    win_w = win->width;
    win_h = win->height;
    zoom_look();
    window_view_w = PAGE_ROOM;
    window_view_h = view_height();
    css_dark = ui_theme_dark();
}

static int page_dark; /* the page was laid out for a dark theme */

/* Lay the page out for the window's size, if it was for another. */
static void fit_page(void) {
    window_size();
    page_dark = css_dark;
    if (document) {
        sheets_again = 1; /* (the style sheets' @media rules: read them again) */
        relayout();
        if (js_enabled && global_obj) {
            define_hidden(global_obj, "devicePixelRatio", v_num(page_zoom / 100.0));
            js_fire(NULL, "resize", 0, 0);
            after_js();
        }
    }
    if (scroll > max_scroll()) scroll = max_scroll();
}

/* The bar of bookmarks is there when there are some (and it is wanted). */
static void marks_changed(void) {
    char text[8];
    int want = mark_count && !(gui_setting("browser_marks", text, sizeof(text)) == 0 && text[0] == '0') ? MARKS_H : 0;
    if (want == marks_h) return;
    marks_h = want;
    if (win) fit_page();
}

static void mark_this(void) {
    if (!web_page()) return;
    mark_toggle(current_url, page_title);
    marks_changed();
    draw();
}

/* ---------------------------------------------------------------- tabs */

/* What is open is kept in a file, so that it can come back: after a restart
   (the desktop starts the browser with it again), or with Ctrl+Shift+T. */
static char tabs_file[48];
static int tabs_due; /* something may have changed since they were saved */

static void tabs_save(int now) {
    static unsigned saved;
    static u64 last;
    static char out[TABS_MAX * 1200];
    if (!now && uptime_ms() - last < 400) {
        tabs_due = 1;
        return;
    }
    last = uptime_ms();
    tabs_due = 0;
    size_t at = 0;
    unsigned sum = 2166136261u;
    for (int i = 0; i < tab_count; i++) {
        const char *url = in_realm(tabs[i], current_url), *title = in_realm(tabs[i], page_title);
        if (!url[0] || strchr(url, '\t') || strchr(url, '\n')) continue;
        at += (size_t)snprintf(out + at, sizeof(out) - at, "%s%.1000s\t%.120s\n", tabs[i] == shown_realm ? "*" : "", url, title);
    }
    for (size_t i = 0; i < at; i++) sum = (sum ^ (unsigned char)out[i]) * 16777619u;
    if (sum == saved || !at) return;
    saved = sum;
    place_write(tabs_file, out, at);
    char what[80];
    snprintf(what, sizeof(what), "--tabs=%s/%s", PLACES_FOLDER, tabs_file);
    gui_session(tab_count > 1 ? what : current_url);
}

/* The lines of such a file; the last browser's are what Ctrl+Shift+T opens. */
static void tabs_reopen(const char *path) {
    char *text = read_all(path, NULL), *part[2], *shown_url = NULL;
    int first = realm_now, before = 1;
    file_delete(path);
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        int star = *line == '*';
        if (parts_of(line + star, part, 2) == 2 && strlen(part[0]) < sizeof(current_url)) {
            if (star && !shown_url) shown_url = part[0], before = 0;
            else if (tab_count < TABS_MAX) {
                int realm = realm_new(REALM_PAGE);
                if (realm < 0) break;
                realm_list[realm].parent = -1;
                int at = before ? tab_count - 1 : tab_count;
                memmove(tabs + at + 1, tabs + at, (size_t)(tab_count - at) * sizeof(tabs[0]));
                tabs[at] = realm;
                tab_count++;
                realm_switch(realm);
                realm_settings();
                strcpy(current_url, part[0]);
                snprintf(page_title, sizeof(page_title), "%s", part[1]);
                asleep = 1;
                realm_switch(first);
            }
        }
        line = end ? end + 1 : NULL;
    }
    go(shown_url ? shown_url : HOME, 0, NULL);
    free(text);
}

/* What the last browser had open; also one that crashed. */
static void tabs_of_last_time(void) {
    int count;
    char **names = folder_names(PLACES_FOLDER, &count);
    for (int i = 0; names && i < count; i++) {
        char from[120];
        if (!strncmp(names[i], "tabs-", 5) && proc_memory(atoi(names[i] + 5)) < 0) {
            snprintf(from, sizeof(from), "%s/%s", PLACES_FOLDER, names[i]);
            file_replace(from, home_path(".browser/tabs"));
        }
        free(names[i]);
    }
    free(names);
    char *text = read_all(home_path(".browser/tabs"), NULL), *part[2];
    for (char *line = text; line && *line && closed_count < 10;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        line += *line == '*';
        if (parts_of(line, part, 2) == 2 && (closed_tabs[closed_count] = copy_of(part[0], (int)strlen(part[0])))) closed_count++;
        line = end ? end + 1 : NULL;
    }
    free(text);
}

static void tab_show(int realm) {
    if (realm == shown_realm) return;
    realm_switch(realm);
    if (realm_now != realm) return;
    shown_realm = realm;
    editing = 0;
    hover_link[0] = 0;
    zoom_look();
    if (window_view_w != PAGE_ROOM || window_view_h != view_height() || page_dark != css_dark) fit_page(); /* (the window changed meanwhile) */
    set_window_title();
    if (asleep) {
        static char url[URL_MAX];
        asleep = 0;
        strcpy(url, current_url);
        window_size();
        go(url, 0, NULL);
        return;
    }
    draw();
}

/* A new tab beside the shown one; behind it, its page is got at once and
   its pictures when there is time (tabs_finish). */
static void tab_open(const char *url, int behind) {
    int realm = tab_count < TABS_MAX ? realm_new(REALM_PAGE) : -1, back = realm_now;
    if (realm < 0) {
        strcpy(status_text, tab_count < TABS_MAX ? "There is no memory for another tab" : "No more tabs fit");
        draw();
        return;
    }
    realm_list[realm].parent = -1;
    int at = tab_of(shown_realm) + 1;
    memmove(tabs + at + 1, tabs + at, (size_t)(tab_count - at) * sizeof(tabs[0]));
    tabs[at] = realm;
    tab_count++;
    if (behind) {
        draw_bar();
        gui_update(win, 0, 0, W, BAR);
    }
    realm_switch(realm);
    realm_settings();
    window_size();
    if (!behind) {
        shown_realm = realm;
        typing_next = !url;
        go(url ? url : HOME, 0, NULL);
        return;
    }
    load(url, NULL);
    note_verified();
    unfinished = 1;
    realm_switch(back);
    frames_changed = 0;
    draw();
}

static void tab_close(int realm) {
    if (tab_count < 2) {
        closing = 1;
        return;
    }
    int at = tab_of(realm);
    if (realm == shown_realm) tab_show(tabs[at + 1 < tab_count ? at + 1 : at - 1]);
    if (realm == shown_realm) return; /* (it could not) */
    int back = realm_now;
    realm_switch(realm);
    if (closed_count == 10) {
        free(closed_tabs[0]);
        memmove(closed_tabs, closed_tabs + 1, 9 * sizeof(closed_tabs[0]));
        closed_count--;
    }
    if ((closed_tabs[closed_count] = copy_of(current_url, (int)strlen(current_url)))) closed_count++;
    forget_ahead();
    while (history_count) free(history[--history_count]);
    realm_switch(back);
    realm_destroy(realm);
    tab_count--;
    memmove(tabs + at, tabs + at + 1, (size_t)(tab_count - at) * sizeof(tabs[0]));
    hot = 0;
    draw();
}

/* Do what was asked of the tabs (no page is in the middle of anything). */
static void tabs_work(void) {
    while (tab_work_count && !closing) {
        int what = tab_work[0].what, realm = tab_work[0].realm;
        char *url = tab_work[0].url;
        memmove(tab_work, tab_work + 1, (size_t)--tab_work_count * sizeof(tab_work[0]));
        int there = 0;
        for (int i = 0; i < tab_count; i++) there |= tabs[i] == realm;
        if (what == TAB_OPEN || what == TAB_OPEN_BEHIND) tab_open(url, what == TAB_OPEN_BEHIND);
        if (what == TAB_SHOW && there) tab_show(realm);
        if (what == TAB_CLOSE && there) tab_close(realm);
        if (what == TAB_REOPEN && closed_count) {
            char *old = closed_tabs[--closed_count];
            tab_open(old, 0);
            free(old);
        }
        free(url);
    }
}

static int is_unfinished(int realm) { return *(int *)in_realm(realm, (char *)&unfinished); }

static int tabs_unfinished(void) {
    for (int i = 0; i < tab_count; i++)
        if (is_unfinished(tabs[i])) return 1;
    return 0;
}

/* Go on with pages whose pictures are not there yet: the shown one first,
   the others for as long as the user does nothing. */
static void tabs_finish(void) {
    if (unfinished) {
        finish_page(0);
        return;
    }
    for (int i = 0; i < tab_count; i++) {
        if (!is_unfinished(tabs[i])) continue;
        realm_switch(tabs[i]);
        if (!load_images(gui_waiting)) {
            unfinished = 0;
            page_finish();
            relayout();
        }
        realm_switch(shown_realm);
        frames_changed = 0;
        return;
    }
}

/* The keys for tabs. Returns 0 for any other. */
static void reader_toggle(void) {
    if (!strcmp(current_url, READER_PAGE)) {
        back();
        return;
    }
    if (web_page() || strncmp(current_url, "rdx:", 4)) {
        if (reader_make()) go(READER_PAGE, 1, NULL);
    }
}

static int tab_key(int k, int mods) {
    int at = tab_of(shown_realm), to = -1;
    if (k == KEY_F1 + 2) { /* F3 */
        if (find_open || find_words[0]) {
            if (!find_open) find_begin();
            else find_step(mods & MOD_SHIFT ? -1 : 1);
        } else find_begin();
        return 1;
    }
    if (k == KEY_F1 + 8) { /* F9 */
        reader_toggle();
        return 1;
    }
    if (!(mods & MOD_CTRL) || (mods & MOD_ALT)) return 0;
    if (k == CTRL('T')) tab_ask(mods & MOD_SHIFT ? TAB_REOPEN : TAB_OPEN, 0, NULL);
    else if (k == CTRL('W')) tab_ask(TAB_CLOSE, shown_realm, NULL);
    else if (k == CTRL('D')) mark_this();
    else if (k == CTRL('F')) find_begin();
    else if (k == CTRL('G')) find_open ? find_step(mods & MOD_SHIFT ? -1 : 1) : find_begin();
    else if (k == CTRL('S')) page_save();
    else if (k == '+' || k == '=') zoom_step(1);
    else if (k == '-' || k == '_') zoom_step(-1);
    else if (k == '0') zoom_set(100);
    else if (k == CTRL('O') && (mods & MOD_SHIFT)) go(PLACES_PAGE, 1, NULL);
    else if (k == CTRL('B') && (mods & MOD_SHIFT)) {
        gui_setting_set("browser_marks", marks_h ? "0" : NULL);
        marks_changed();
        draw();
    }
    else if (k == KEY_PAGE_DOWN || (k == '\t' && !(mods & MOD_SHIFT))) to = (at + 1) % tab_count;
    else if (k == KEY_PAGE_UP || k == '\t') to = (at + tab_count - 1) % tab_count;
    else if (k >= '1' && k <= '8') to = k - '1';
    else if (k == '9') to = tab_count - 1;
    else return 0;
    if (to >= 0 && to < tab_count) tab_ask(TAB_SHOW, tabs[to], NULL);
    return 1;
}

/* The right click's menu: what can be done with what is there. */
static void page_menu(int x, int y) {
    char link[2048] = "", picture[2048] = "";
    const image *shown = NULL;
    link_at(x, y - BAR, link, sizeof(link));
    int px = unzoomed(x), vy = unzoomed(y - BAR);
    for (Node *n = node_at(px, vy + scroll, scroll); n && n != document; n = n->parent)
        if (n->type == NODE_ELEMENT && is(n->tag, "img")) {
            char src[2048];
            if (image_address(n, src, sizeof(src))) resolve_url(base_url, src, picture, sizeof(picture));
            if (n->img_state == 1) shown = n->img;
            break;
        }
    if (js_enabled && global_obj) { /* (a page may have a menu of its own) */
        Node *t = node_at(px, vy + scroll, scroll);
        int own = js_dispatch(t ? t : body_element, mouse_event("contextmenu", 1, t ? t : body_element, px, vy, 2));
        after_js();
        if (own) return;
    }
    int web_link = !strncasecmp(link, "http", 4), web_picture = !strncasecmp(picture, "http", 4);
    enum { M_TAB, M_SAVE, M_COPY, M_PICTURE, M_COPY_PICTURE, M_BACK, M_FORWARD, M_AGAIN, M_COPY_PAGE, M_COPY_TEXT, M_ALL, M_CUT, M_PASTE, M_COPY_IMAGE, M_FIND, M_READER, M_SAVE_PAGE, M_BIGGER, M_SMALLER };
    gui_menu_item items[26];
    int what[26], n = 0;
    SelEnd sel_from, sel_to;
    char some[2];
    Node *field = node_at(px, vy + scroll, scroll);
    if (field && is_text_control(field)) {
        int a, b;
        focused_node = field;
        field_look(field);
        draw();
        int chosen = field_chosen(&a, &b);
        const gui_menu_item in_field[] = {{"Cut", "Ctrl+X", 0, !chosen}, {"Copy", "Ctrl+C", 0, !chosen}, {"Paste", "Ctrl+V", 0, !gui_clipboard_get(some, 2)}, {NULL, NULL, 0, 0}, {"Select all", "Ctrl+A", 0, 0}};
        static const int KEYS[] = {CTRL('X'), CTRL('C'), CTRL('V'), 0, CTRL('A')};
        int pick = gui_menu(win, x, y, in_field, 5);
        if (pick >= 0) type_into(field, KEYS[pick]);
        return;
    }
#define ADD(text, key, picture_of, is_off, action) (items[n] = (gui_menu_item){text, key, picture_of, is_off}, what[n++] = action)
    if (sel_ends(&sel_from, &sel_to)) {
        ADD("Copy", "Ctrl+C", 0, 0, M_COPY_TEXT);
        ADD(NULL, NULL, 0, 0, -1);
    }
    if (link[0] && (web_link || link[0] == '/')) {
        ADD("Open in a new tab", "Ctrl+click", ICON_BROWSER, 0, M_TAB);
        if (web_link) ADD("Save what it leads to", NULL, ICON_DOWNLOADS, 0, M_SAVE);
        ADD("Copy the link's address", NULL, 0, 0, M_COPY);
        ADD(NULL, NULL, 0, 0, -1);
    }
    if (web_picture) {
        ADD("Save the picture", NULL, ICON_PICTURE, 0, M_PICTURE);
        if (shown) ADD("Copy the picture", NULL, 0, 0, M_COPY_IMAGE);
        ADD("Copy the picture's address", NULL, 0, 0, M_COPY_PICTURE);
        ADD(NULL, NULL, 0, 0, -1);
    }
    ADD("Back", "Backspace", 0, !history_count, M_BACK);
    ADD("Forward", NULL, 0, !ahead_count, M_FORWARD);
    ADD("Load again", "Ctrl+R", 0, 0, M_AGAIN);
    ADD("Copy this page's address", NULL, 0, 0, M_COPY_PAGE);
    ADD("Select all", "Ctrl+A", 0, 0, M_ALL);
    ADD(NULL, NULL, 0, 0, -1);
    ADD("Find on this page", "Ctrl+F", 0, 0, M_FIND);
    ADD(!strcmp(current_url, READER_PAGE) ? "Back to the page" : "Simple to read", "F9", 0, 0, M_READER);
    ADD("Save this page", "Ctrl+S", ICON_DOWNLOADS, 0, M_SAVE_PAGE);
    ADD("Bigger", "Ctrl++", 0, page_zoom >= 400, M_BIGGER);
    ADD("Smaller", "Ctrl+-", 0, page_zoom <= 30, M_SMALLER);
#undef ADD
    int chosen = gui_menu(win, x, y, items, n);
    if (chosen < 0) return;
    switch (what[chosen]) {
    case M_TAB: tab_ask(TAB_OPEN_BEHIND, 0, link); break;
    case M_SAVE: download_start(link, NULL); break;
    case M_PICTURE: download_start(picture, NULL); break;
    case M_COPY_TEXT: sel_copy(); break;
    case M_ALL:
        sel_all();
        draw();
        break;
    case M_COPY_IMAGE: {
        canvas c = canvas_new(shown->width, shown->height);
        if (!c.pixels) break;
        fill_rect(&c, 0, 0, c.width, c.height, 0xFFFFFF);
        image_draw(&c, shown, 0, 0, c.width, c.height);
        gui_clipboard_set_picture(&c, 0, 0, c.width, c.height);
        free(c.pixels);
        break;
    }
    case M_COPY: gui_clipboard_set(link, (int)strlen(link)); break;
    case M_COPY_PICTURE: gui_clipboard_set(picture, (int)strlen(picture)); break;
    case M_COPY_PAGE: gui_clipboard_set(current_url, (int)strlen(current_url)); break;
    case M_BACK: back(); break;
    case M_FORWARD: forward(); break;
    case M_AGAIN: go(current_url, 0, NULL); break;
    case M_FIND: find_begin(); break;
    case M_READER: reader_toggle(); break;
    case M_SAVE_PAGE: page_save(); break;
    case M_BIGGER: zoom_step(1); break;
    case M_SMALLER: zoom_step(-1); break;
    }
    if (what[chosen] == M_SAVE || what[chosen] == M_PICTURE) {
        fit_page();
        draw();
    }
}

static void handle(gui_message *m) {
    if (m->type == MSG_THEME || (m->type == MSG_RESIZED && gui_resized(win, m) == 0)) { /* lay the page out again at the new width */
        fit_page();
        draw();
    }
    if (m->type == MSG_KEY || m->type == MSG_MOUSE) page_mods = m->d;
    if (m->type == MSG_KEY) user_clicked = uptime_ms();
    if (m->type == MSG_KEY && !tab_key(m->a, m->d) && !find_key(m->a, m->d)) key(m->a);
    char given[256];
    if (m->type == MSG_DROP && gui_dropped_file(given, sizeof(given)) == 0) tab_ask(TAB_OPEN, 0, given);
    if (m->type == MSG_WHEEL && (m->d & MOD_CTRL)) zoom_step(m->c < 0 ? 1 : -1);
    else if (m->type == MSG_WHEEL) wheel(unzoomed(m->a), unzoomed(m->b - BAR), m->c * 60);
    if (m->type == MSG_MOUSE) {
        int pressed = m->c & ~last_buttons;
        last_buttons = m->c;
        if (!(m->c & MOUSE_LEFT)) bar_grab = -1;
        int on = tab_at(m->a, m->b);
        char url[2048] = "";
        if (((pressed & MOUSE_MIDDLE) || ((pressed & MOUSE_LEFT) && (m->d & MOD_CTRL))) && m->b >= BAR && m->b < H - STATUS && m->a < PAGE_W)
            link_at(m->a, m->b - BAR, url, sizeof(url));
        if (((pressed & MOUSE_MIDDLE) || ((pressed & MOUSE_LEFT) && (m->d & MOD_CTRL))) && mark_at(m->a, m->b) >= 0) snprintf(url, sizeof(url), "%s", marks[mark_at(m->a, m->b)].url);
        if (!strncasecmp(url, "http", 4) || url[0] == '/') tab_ask(TAB_OPEN_BEHIND, 0, url);
        else if ((pressed & MOUSE_MIDDLE) && on >= HOT_TAB) tab_ask(TAB_CLOSE, tabs[on % 100], NULL);
        else if (pressed & MOUSE_LEFT) click(m->a, m->b);
        else if ((pressed & MOUSE_RIGHT) && m->b >= BAR && m->b < H - STATUS && m->a < PAGE_W) {
            page_menu(m->a, m->b);
            last_buttons = 0;
        } else if ((pressed & MOUSE_RIGHT) && mark_at(m->a, m->b) >= 0) {
            int which = mark_at(m->a, m->b);
            gui_menu_item items[] = {{"Open in a new tab", "Ctrl+click", ICON_BROWSER, 0}, {"Forget this bookmark", NULL, ICON_TRASH, 0}};
            int chosen = gui_menu(win, m->a, m->b, items, 2);
            last_buttons = 0;
            if (chosen == 0) tab_ask(TAB_OPEN_BEHIND, 0, marks[which].url);
            if (chosen == 1) mark_toggle(marks[which].url, ""), marks_changed();
            draw();
        } else if (bar_grab >= 0) drag_bar(m->b - BAR);
        else if ((m->c & MOUSE_LEFT) && field_drag && focused_node && is_text_control(focused_node)) {
            field_click(focused_node, unzoomed(m->a), unzoomed(m->b - BAR) + scroll - seen_moved(focused_node, scroll), 1);
            draw();
        } else if ((m->c & MOUSE_LEFT) && sel_drag) { /* choosing text; at the edges the page goes on */
            int vy = unzoomed(m->b - BAR);
            if (sel_on && (vy < 0 || vy > view_height())) scroll_by(vy < 0 ? vy : vy - view_height());
            if (sel_move(unzoomed(m->a), vy + scroll, scroll)) draw();
        }
        else if (!m->c) hover(m->a, m->b);
    }
}

/* ================================================================ while a page is busy */

#pragma clang section bss="" data=""
static gui_message kept[64]; /* what the user did meanwhile and the page has to answer: for later */
static int kept_count, kept_acts; /* (acts: more than the pointer moving) */
static u64 looked_at;        /* when the window was looked after last */
static int longest_blind;    /* (measured: the longest time it was not, this turn) */
static u64 leaving_at;       /* the user is going elsewhere: scripts may run on until then (0: no) */
static char *window_stack;
#pragma clang section bss=".rlmb$m" data=".rlmd$m"

static void window_looked(void) {
    u64 now = uptime_ms();
    if (looked_at && (int)(now - looked_at) > longest_blind) longest_blind = (int)(now - looked_at);
    looked_at = now;
}

static int page_left(void) { return leaving_at && uptime_ms() > leaving_at; }

/* Does this click or key take the user away from what is running? */
static int leaves(const gui_message *m) {
    if (m->type == MSG_CLOSE) return 1;
    if (m->type == MSG_KEY) return (editing && m->a == '\n') || ((m->d & MOD_CTRL) && (m->d & MOD_SHIFT) && m->a == CTRL('O')) || ((m->d & MOD_CTRL) && m->a == CTRL('W'));
    if (m->type != MSG_MOUSE || !(m->c & MOUSE_LEFT) || (last_buttons & MOUSE_LEFT)) return 0;
    if (offer_at(m->a, m->b) >= 0) return 1;
    if (m->b < TABS_H) return tab_at(m->a, m->b) >= HOT_TAB;
    int on = m->b < BAR ? button_at(m->a, m->b) : 0;
    return on && on != HOT_STAR && on != HOT_ZOOM;
}

static void window_alive_here(void) {
    int back = realm_now, moved = 0;
    if (back != shown_realm) realm_switch(shown_realm);
    if (realm_now == shown_realm) {
        gui_message m;
        while (kept_count < 64 && gui_poll(&m) > 0) {
            int page_y = m.b - BAR;
            if (m.type == MSG_WHEEL && !(m.d & MOD_CTRL) && page_paintable && document && page_y >= 0 && page_y < view_px()) {
                int dy = m.c * 60;
                if (m.a >= PAGE_W || !scroller_at(unzoomed(m.a), unzoomed(page_y) + scroll, scroll, dy)) {
                    scroll += dy;
                    moved = 1;
                    continue;
                }
            }
            if (!leaving_at && leaves(&m)) leaving_at = uptime_ms() + 1000;
            else if (!kept_acts && !leaving_at) {
                if (m.type == MSG_MOUSE && !(m.c & MOUSE_LEFT) && (last_buttons & MOUSE_LEFT)) { /* let go of what was taken here */
                    last_buttons = m.c;
                    bar_grab = -1;
                    continue;
                }
                if (m.type == MSG_KEY && editing) {
                    if (!tab_key(m.a, m.d)) key(m.a);
                    continue;
                }
                if (m.type == MSG_KEY && m.a == CTRL('L')) {
                    start_editing();
                    draw();
                    continue;
                }
                /* the address, and the scroll bar */
                int pressed = m.type == MSG_MOUSE && (m.c & MOUSE_LEFT) && !(last_buttons & MOUSE_LEFT);
                if (pressed && ((m.b >= TABS_H + 8 && m.b < TABS_H + 36 && m.a >= ADDRESS_X && !button_at(m.a, m.b)) ||
                                (page_paintable && page_y >= 0 && page_y < view_px() && m.a >= PAGE_W && !editing))) {
                    last_buttons = m.c;
                    click(m.a, m.b);
                    continue;
                }
                if (m.type == MSG_MOUSE && bar_grab >= 0 && m.c == last_buttons) {
                    if (page_paintable) drag_bar(page_y);
                    continue;
                }
            }
            gui_message *last = kept_count ? &kept[kept_count - 1] : NULL;
            if (last && m.type == MSG_MOUSE && last->type == MSG_MOUSE && last->c == m.c) *last = m; /* (it only moved on) */
            else kept[kept_count++] = m;
            kept_acts |= m.type != MSG_MOUSE || m.c;
        }
        if (moved) {
            if (scroll > max_scroll()) scroll = max_scroll();
            if (scroll < 0) scroll = 0;
            page_scroll_y = scroll;
            page_scrolled = render_due = 1; /* (the page hears of it when it can) */
            draw();
        }
    }
    if (back != realm_now) realm_switch(back);
}

/* (on a stack of its own: a script may be deep in its one) */
__attribute__((noinline)) static void window_alive(void) {
    if (!window_stack && !(window_stack = malloc(512 * 1024))) return;
    window_looking = 1;
    char *top = window_stack + 512 * 1024 - 64;
    __asm__ volatile("movq %%rsp, %%rbx\n\tmovq %0, %%rsp\n\tsubq $32, %%rsp\n\tcallq *%1\n\tmovq %%rbx, %%rsp"
                     :
                     : "r"(top), "r"((void (*)(void))window_alive_here)
                     : "rax", "rbx", "rcx", "rdx", "r8", "r9", "r10", "r11", "memory", "cc", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5");
    window_looking = 0;
}

static void page_breathe(void) {
    if (window_looking || dumping || !win) return;
    if (uptime_ms() - looked_at < 30) return;
    window_looked();
    window_alive();
}

/* The next thing the user did: what was kept first. */
static int next_message(gui_message *m, int wait) {
    leaving_at = 0;
    if (!kept_count) return gui_next(m, wait);
    *m = kept[0];
    memmove(kept, kept + 1, sizeof(kept[0]) * (size_t)--kept_count);
    if (!kept_count) kept_acts = 0;
    return 1;
}

int main(int argc, char **argv) {
    char stack_top;
    heap_began = sbrk(0);
    realm_boot(&stack_top); /* (first: it keeps the page code's statics as they start) */
    GUI_PROGRAM();
    js_stack_top = &stack_top; /* for collecting garbage while scripts run */
    if (getenv("BROWSER_CONSOLE")) console_echo = 1;
    if (getenv("BROWSER_TRACE")) js_trace_throws = 1;
    if (getenv("BROWSER_NOJS")) js_enabled = 0; /* scripts off */
    if (argc > 2 && strcmp(argv[1], "--dump") == 0) {
        int r = dump(argv[2]);
        cache_close();
        return r;
    }
    if (gui_connect() < 0) {
        printf("browser: the desktop is not running (start it with: desktop)\n");
        printf("         or print a page as text with: browser --dump <address>\n");
        return 1;
    }
    win = gui_window_new_resizable(W, H, "Browser");
    if (!win) return 1;
    cache_open();
    gui_want_hover(win);
    gui_want_files(win, "Open in a new tab");
    snprintf(tabs_file, sizeof(tabs_file), "tabs-%d", getpid());
    marks_read();
    marks_changed();
    window_size();
    tabs[tab_count++] = realm_now;
    if (argc > 1 && !strncmp(argv[1], "--tabs=", 7)) {
        tabs_reopen(argv[1] + 7);
    } else {
        tabs_of_last_time();
        go(argc > 1 ? argv[1] : HOME, 0, NULL);
    }
    gui_message m;
    int timing = getenv("BROWSER_TIMING") != NULL;
    u64 turn = 0, ran_at = 0, paged_at = 0, framed_at = 0;
    int ran = 0;
    while (!closing) {
        window_looked();
        if (timing && turn && longest_blind >= 100) printf("[turn] %d ms, for %d without looking at the mouse and keys: scripts %d (%d timers), page %d, frames %d\n", (int)(uptime_ms() - turn),
                                                           longest_blind, (int)(ran_at - turn), ran, (int)(paged_at - ran_at), (int)(framed_at - paged_at));
        turn = 0;
        tabs_work();
        if (closing) break;
        int left = tabs_unfinished(), wait = left ? 0 : realms_next_timer();
        if (downloads_running() && (wait < 0 || wait > 200)) wait = 200;
        if ((tabs_due || fresh_count) && (wait < 0 || wait > 500)) wait = 500; /* (there is something to be saved soon) */
        int got = next_message(&m, wait);
        looked_at = uptime_ms();
        longest_blind = 0;
        if (got < 0) { /* the desktop is gone */
            visits_save(1);
            tabs_save(1);
            cache_close();
            return 0;
        }
        turn = uptime_ms();
        if (got > 0) {
            if (m.type == MSG_CLOSE) break;
            user_input_at = uptime_ms();
            handle(&m);
        } else if (left) {
            tabs_finish();
        }
        ran = js_run_timers();
        ran_at = uptime_ms();
        after_js();
        paged_at = uptime_ms();
        realms_run_others();
        if (dom_dirty) after_js(); /* (messages and frames' load events) */
        framed_at = uptime_ms();
        if (frames_changed) {
            frames_changed = 0;
            draw();
        } else {
            draw_videos();
        }
        if (downloads_look(win) && shelf_h) {
            draw_status();
            gui_update(win, 0, H - STATUS, W, STATUS);
        }
        if (!asleep) visit_note(current_url, page_title, page_failed);
        visits_save(0);
        tabs_save(0);
        if (tabs_changed) {
            tabs_changed = 0;
            draw_bar();
            gui_update(win, 0, 0, W, BAR);
        }
    }
    mutex_lock(&fetch_lock);
    cookies_save();
    mutex_unlock(&fetch_lock);
    visits_save(1);
    tabs_save(1);
    char mine[80];
    snprintf(mine, sizeof(mine), "%s/%s", PLACES_FOLDER, tabs_file);
    file_replace(mine, home_path(".browser/tabs"));
    gui_window_close(win);
    cache_close();
    return 0;
}
