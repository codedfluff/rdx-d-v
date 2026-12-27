/* web/reader.c - a page made simple to read (F9), and pages saved as one
   file (Ctrl+S). Part of the browser. */

#pragma clang section bss="" data=""

#define READER_PAGE "rdx:reader"
static char *reader_html; /* the last one made */

static void put_text(PlacesText *t, const char *s, int n) {
    char part[400];
    while (n > 0) {
        int k = n < 399 ? n : 399;
        memcpy(part, s, (size_t)k);
        part[k] = 0;
        put_safe(t, part);
        s += k;
        n -= k;
    }
}

static int reader_skips(const Node *n) {
    static const char *const NEVER[] = {"script", "style", "noscript", "template", "nav", "aside", "footer", "form", "button", "input", "select", "textarea",
                                        "iframe", "svg", "video", "audio", "canvas", "object", "dialog", "head", NULL};
    if (n->style.display == D_NONE || n->style.hidden || !n->style.alpha) return 1;
    for (int i = 0; NEVER[i]; i++)
        if (is(n->tag, NEVER[i])) return 1;
    return 0;
}

/* How much there is to read directly in an element's paragraphs. */
static int reader_worth(const Node *n) {
    int sum = 0;
    for (const Node *c = n->first; c; c = c->next) {
        if (c->type != NODE_ELEMENT || reader_skips(c)) continue;
        if (!is(c->tag, "p") && !is(c->tag, "pre") && !is(c->tag, "blockquote")) continue;
        int len = 0, linked = 0;
        for (const Node *d = c; d; d = next_in_tree((Node *)d, (Node *)c))
            if (d->type == NODE_TEXT) {
                len += d->text_len;
                for (const Node *a = d->parent; a && a != c; a = a->parent)
                    if (is(a->tag, "a")) {
                        linked += d->text_len;
                        break;
                    }
            }
        if (len > 40) sum += len - linked;
    }
    return sum;
}

static Node *reader_root(void) {
    Node *best = NULL;
    int most = 0, all = 0;
    for (Node *n = document; n; n = next_in_tree(n, document)) {
        if (n->type != NODE_ELEMENT) continue;
        int worth = reader_worth(n);
        all += worth;
        if (worth > most) most = worth, best = n;
    }
    if (!best) return body_element;
    /* Its text may be in several parts side by side: up, as long as much more is there. */
    for (Node *up = best->parent; up && up->type == NODE_ELEMENT && up != body_element && up != html_element; up = up->parent) {
        int here = 0;
        for (Node *n = up; n; n = next_in_tree(n, up))
            if (n->type == NODE_ELEMENT) here += reader_worth(n);
        if (is(up->tag, "article") || is(up->tag, "main") || here > most * 5 / 4) most = here, best = up;
    }
    return most * 3 < all ? body_element : best;
}

static void reader_put(PlacesText *t, Node *n, int depth, int *headed) {
    static const char *const KEPT[] = {"p", "h1", "h2", "h3", "h4", "h5", "h6", "ul", "ol", "li", "pre", "code", "blockquote", "em", "strong", "b", "i", "table", "tr", "td", "th",
                                       "figure", "figcaption", "sup", "sub", "dl", "dt", "dd", "caption", "small", "mark", "kbd", NULL};
    if (depth > 200) return;
    for (Node *c = n->first; c; c = c->next) {
        if (c->type == NODE_TEXT) {
            put_text(t, c->text, c->text_len);
            continue;
        }
        if (c->type != NODE_ELEMENT || reader_skips(c)) continue;
        const char *tag = NULL;
        for (int i = 0; KEPT[i] && !tag; i++)
            if (is(c->tag, KEPT[i])) tag = KEPT[i];
        char src[URL_MAX], url[URL_MAX];
        if (is(c->tag, "br") || is(c->tag, "hr")) {
            put_plain(t, is(c->tag, "br") ? "<br>" : "<hr>");
            continue;
        }
        if (is(c->tag, "img")) {
            if ((c->w && c->w < 60) || !image_address(c, src, sizeof(src))) continue; /* (signs and counters) */
            resolve_url(base_url, src, url, sizeof(url));
            put_plain(t, "<img src=\"");
            put_safe(t, url);
            put_plain(t, "\">");
            continue;
        }
        if (is(c->tag, "a") && attr(c, "href", src, sizeof(src)) && src[0] && strncasecmp(src, "javascript:", 11)) {
            resolve_url(base_url, src, url, sizeof(url));
            put_plain(t, "<a href=\"");
            put_safe(t, url);
            put_plain(t, "\">");
            reader_put(t, c, depth + 1, headed);
            put_plain(t, "</a>");
            continue;
        }
        if (is(c->tag, "h1")) *headed = 1;
        if (!tag && c->style.display != D_INLINE) tag = "div";
        if (tag) put_plain(t, "<"), put_plain(t, tag), put_plain(t, ">");
        reader_put(t, c, depth + 1, headed);
        if (tag) put_plain(t, "</"), put_plain(t, tag), put_plain(t, ">");
        else put_plain(t, " ");
    }
}

/* The page showing, made simple. 0: there is nothing to read in it. */
static int reader_make(void) {
    if (!document || !body_element) return 0;
    PlacesText in = {0}, t = {0};
    int headed = 0;
    reader_put(&in, reader_root(), 0, &headed);
    if (!in.s) return 0;
    put_plain(&t, "<!DOCTYPE html><html><head><title>");
    put_safe(&t, page_title);
    put_plain(&t, "</title><style>body{font-family:serif;font-size:19px;line-height:1.6;color:#1d232b;background:#fbfaf6;margin:0}"
                  "main{max-width:680px;margin:28px auto 80px;padding:0 24px}h1{font-size:32px;line-height:1.25;margin:0 0 14px}h2{font-size:25px;line-height:1.3}h3{font-size:21px}"
                  "img{max-width:100%;height:auto;display:block;margin:14px auto}pre{background:#efece2;padding:12px;font-size:15px;white-space:pre-wrap}code{font-size:16px}"
                  "blockquote{border-left:4px solid #cfc8b4;margin:16px 0;padding:0 18px;color:#4a525d}table{border-collapse:collapse;font-size:16px}td,th{border:1px solid #d8d2c2;padding:4px 8px}"
                  "a{color:#1d5fa8}.from{font-family:sans-serif;font-size:13px;color:#6a7287;margin:0 0 22px;word-break:break-all}figcaption{font-size:15px;color:#6a7287}"
                  "@media (prefers-color-scheme:dark){body{background:#1f2328;color:#d9dee5}pre{background:#2a3038}a,.from a{color:#7db8ff}blockquote{color:#aab3bf;border-color:#4a525d}td,th{border-color:#444c57}}"
                  "</style></head><body><main>");
    if (!headed && page_title[0]) put_plain(&t, "<h1>"), put_safe(&t, page_title), put_plain(&t, "</h1>");
    put_plain(&t, "<p class=from><a href=\"");
    put_safe(&t, current_url);
    put_plain(&t, "\">");
    put_safe(&t, current_url);
    put_plain(&t, "</a></p>");
    put_plain(&t, in.s);
    put_plain(&t, "</main></body></html>");
    free(in.s);
    if (!t.s) return 0;
    free(reader_html);
    reader_html = t.s;
    return 1;
}

static char *reader_text(void) { return copy_of(reader_html ? reader_html : "<p>There is no page to read yet.", (int)strlen(reader_html ? reader_html : "<p>There is no page to read yet.")); }

/* ---------------------------------------------------------------- saving */

static void put_bytes64(Buf *b, const char *data, size_t len) {
    static const char SIGNS[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const unsigned char *d = (const unsigned char *)data;
    for (size_t i = 0; i < len; i += 3) {
        unsigned v = (unsigned)d[i] << 16 | (i + 1 < len ? (unsigned)d[i + 1] << 8 : 0) | (i + 2 < len ? d[i + 2] : 0);
        char out[4] = {SIGNS[v >> 18], SIGNS[v >> 12 & 63], i + 1 < len ? SIGNS[v >> 6 & 63] : '=', i + 2 < len ? SIGNS[v & 63] : '='};
        buf_add(b, out, 4);
    }
}

static void put_attribute(Buf *b, const char *s) { /* (as text: & and " written so that they stay) */
    for (; *s; s++) {
        if (*s == '"') buf_c(b, "&quot;");
        else if (*s == '&') buf_c(b, "&amp;");
        else buf_ch(b, *s);
    }
}

/* What a picture is, by how it begins, if nobody said. */
static const char *picture_type(const Fetched *f) {
    const char *b = f->body;
    if (!strncasecmp(f->type, "image/", 6) && strcmp(f->type, "image/any")) return f->type;
    if (f->len > 12 && !memcmp(b, "RIFF", 4) && !memcmp(b + 8, "WEBP", 4)) return "image/webp";
    if (f->len > 3 && !memcmp(b, "\xFF\xD8\xFF", 3)) return "image/jpeg";
    if (f->len > 4 && !memcmp(b, "GIF8", 4)) return "image/gif";
    if (f->len > 2 && !memcmp(b, "BM", 2)) return "image/bmp";
    if (f->len > 1 && (b[0] == '<' || (unsigned char)b[0] == 0xEF)) return "image/svg+xml";
    return "image/png";
}

/* The page as it is now, without its scripts, with its style sheets and
   pictures inside: it can be looked at without a network. */
#define SAVE_PICTURES (40 << 20)
static size_t saved_bytes;
static int saved_pictures, saved_missing;

static void save_tree(Node *n, Buf *b, int raw) {
    static char value[URL_MAX], url[URL_MAX];
    for (Node *c = n->first; c; c = c->next) {
        if (c->type == NODE_TEXT) {
            for (int i = 0; i < c->text_len; i++) {
                char ch = c->text[i];
                if (!raw && ch == '<') buf_c(b, "&lt;");
                else if (!raw && ch == '&') buf_c(b, "&amp;");
                else buf_ch(b, ch);
            }
            continue;
        }
        if (c->type != NODE_ELEMENT || is(c->tag, "script") || is(c->tag, "noscript") || is(c->tag, "base")) continue;
        if (is(c->tag, "link")) {
            int k = linked_sheet(c, url) ? sheet_cached(url) : -1;
            if (k < 0) continue;
            size_t len = 0;
            char *css = css_absolute_urls(sheet_cache[k].text, sheet_cache[k].len, url, &len);
            buf_c(b, "<style>");
            if (css) buf_add(b, css, (int)len);
            buf_c(b, "</style>\n");
            free(css);
            continue;
        }
        int picture = is(c->tag, "img") && image_address(c, value, sizeof(value));
        if (picture) resolve_url(base_url, value, url, sizeof(url));
        buf_ch(b, '<');
        buf_c(b, c->tag);
        AttrSpan at;
        for (int i = 0, len = c->attrs ? (int)strlen(c->attrs) : 0; next_attribute(c->attrs, len, i, &at); i = at.end) {
            const char *name = c->attrs + at.name;
            if (at.name_len > 2 && !strncasecmp(name, "on", 2)) continue; /* (scripts, too) */
            if (picture && ((at.name_len == 3 && !strncasecmp(name, "src", 3)) || (at.name_len == 6 && !strncasecmp(name, "srcset", 6)) ||
                            (at.name_len == 7 && !strncasecmp(name, "loading", 7)))) continue;
            buf_ch(b, ' ');
            buf_add(b, name, at.name_len);
            buf_c(b, "=\"");
            for (int k = 0; k < at.value_len; k++) {
                if (c->attrs[at.value + k] == '"') buf_c(b, "&quot;");
                else buf_ch(b, c->attrs[at.value + k]);
            }
            buf_ch(b, '"');
        }
        if (picture) {
            Fetched f;
            static char error[400];
            memset(&f, 0, sizeof(f));
            strcpy(value, url);
            buf_c(b, " src=\"");
            if (!strncasecmp(url, "data:", 5)) {
                put_attribute(b, url);
            } else if (saved_bytes < SAVE_PICTURES && c->img_state == 1 && fetch_url(value, NULL, &f, error) == 0) {
                buf_c(b, "data:");
                put_attribute(b, picture_type(&f));
                buf_c(b, ";base64,");
                put_bytes64(b, f.body, f.len);
                saved_bytes += f.len;
                saved_pictures++;
                free(f.body);
            } else { /* (it stays where it is) */
                put_attribute(b, url);
                saved_missing++;
            }
            buf_ch(b, '"');
        }
        buf_ch(b, '>');
        if (is(c->tag, "head")) {
            buf_c(b, "<meta charset=\"utf-8\"><base href=\"");
            put_attribute(b, base_url);
            buf_c(b, "\">\n");
        }
        if (is_void_tag(c->tag)) continue;
        save_tree(c, b, is(c->tag, "style"));
        buf_c(b, "</");
        buf_c(b, c->tag);
        buf_ch(b, '>');
    }
}

static void page_save(void) {
    if (!document) return;
    char name[100], path[256];
    file_name_from(page_title[0] ? page_title : "Page", strlen(page_title[0] ? page_title : "Page"), name, 80);
    if (!name[0]) strcpy(name, "Page");
    mkdir(DOWNLOADS);
    snprintf(path, sizeof(path), "%s/%s.html", DOWNLOADS, name);
    for (int i = 2; file_stat(path, NULL, NULL) >= 0 && i < 1000; i++) snprintf(path, sizeof(path), "%s/%s (%d).html", DOWNLOADS, name, i);
    strcpy(status_text, "Saving...");
    draw_status();
    gui_update(win, 0, H - STATUS, W, STATUS);
    Buf b = {0};
    saved_bytes = 0;
    saved_pictures = saved_missing = 0;
    buf_c(&b, "<!DOCTYPE html>\n");
    save_tree(document, &b, 0);
    i64 put = b.p ? file_write(path, b.p, (size_t)b.len) : -1;
    if (put != 0) snprintf(status_text, sizeof(status_text), "The page could not be saved: %s", b.p ? last_error() : "not enough memory");
    else if (saved_missing) snprintf(status_text, sizeof(status_text), "Saved in Downloads: %s (%d pictures are still on the net)", strrchr(path, '/') + 1, saved_missing);
    else snprintf(status_text, sizeof(status_text), "Saved in Downloads: %s", strrchr(path, '/') + 1);
    free(b.p);
    hover_link[0] = 0;
    draw();
}

/* ---------------------------------------------------------------- how big pages are shown */

/* ~/.browser/zoom: one line for each site that is not at 100 %: "125 host". */
#define ZOOMS_MAX 300
static struct { short percent; char host[90]; } zooms[ZOOMS_MAX];
static int zoom_count = -1;

static void zoom_host(const char *url, char *host, size_t max) {
    const char *p = strstr(url, "://");
    if (!p || !strncasecmp(url, "file:", 5)) { /* (all that is on this computer together) */
        snprintf(host, max, "%s", "local");
        return;
    }
    size_t n = strcspn(p + 3, "/?#");
    snprintf(host, max, "%.*s", (int)(n < max - 1 ? n : max - 1), p + 3);
}

static void zooms_read(void) {
    char path[200], *text;
    snprintf(path, sizeof(path), "%s/zoom", PLACES_FOLDER);
    zoom_count = 0;
    i64 len = 0;
    if (file_stat(path, &len, NULL) < 0 || len <= 0 || len > 100000 || !(text = malloc((size_t)len + 1))) return;
    i64 got = file_read(path, text, (size_t)len);
    text[got > 0 ? got : 0] = 0;
    for (char *line = text, *next; line && *line && zoom_count < ZOOMS_MAX; line = next) {
        if ((next = strchr(line, '\n'))) *next++ = 0;
        char *host = strchr(line, ' ');
        int percent = atoi(line);
        if (!host || !host[1] || percent < 30 || percent > 400) continue;
        zooms[zoom_count].percent = (short)percent;
        snprintf(zooms[zoom_count++].host, sizeof(zooms[0].host), "%s", host + 1);
    }
    free(text);
}

static int zoom_find(const char *host) {
    if (zoom_count < 0) zooms_read();
    for (int i = 0; i < zoom_count; i++)
        if (!strcmp(zooms[i].host, host)) return i;
    return -1;
}

static void zoom_look(void) { /* the zoom of the page showing */
    char host[90];
    zoom_host(current_url, host, sizeof(host));
    int i = zoom_find(host);
    page_zoom = i >= 0 ? zooms[i].percent : 100;
}

static void zoom_set(int percent) {
    char host[90], path[200];
    zoom_host(current_url, host, sizeof(host));
    if (!is_private) zoom_count = -1; /* (another browser may have changed it) */
    int i = zoom_find(host), was = page_height > 0 ? page_height : 1, middle = scroll + view_height() / 2;
    if (percent == 100) {
        if (i >= 0) zooms[i] = zooms[--zoom_count];
    } else {
        if (i < 0) {
            if (zoom_count == ZOOMS_MAX) memmove(zooms, zooms + 1, sizeof(zooms[0]) * (size_t)--zoom_count);
            i = zoom_count++;
            strcpy(zooms[i].host, host);
        }
        zooms[i].percent = (short)percent;
    }
    if (is_private) { fit_page(); return; } /* (which site it was is not written down) */
    Buf b = {0};
    char line[120];
    for (int k = 0; k < zoom_count; k++) snprintf(line, sizeof(line), "%d %s\n", zooms[k].percent, zooms[k].host), buf_c(&b, line);
    mkdir(PLACES_FOLDER);
    snprintf(path, sizeof(path), "%s/zoom", PLACES_FOLDER);
    file_write(path, b.p ? b.p : "", (size_t)b.len);
    free(b.p);
    fit_page(); /* (which asks for the zoom) */
    scroll = (int)((long long)middle * page_height / was) - view_height() / 2; /* the same place stays in the middle */
    if (scroll > max_scroll()) scroll = max_scroll();
    if (scroll < 0) scroll = 0;
    page_scroll_y = scroll;
    page_scrolled = 1;
    snprintf(status_text, sizeof(status_text), "Shown at %d %%", percent);
    draw();
}

static void zoom_step(int by) {
    static const short STEPS[] = {30, 50, 67, 80, 90, 100, 110, 125, 150, 175, 200, 250, 300, 400};
    int n = (int)(sizeof(STEPS) / sizeof(STEPS[0])), i = 0;
    while (i < n - 1 && STEPS[i] < page_zoom) i++;
    if (by < 0 || STEPS[i] <= page_zoom) i += by;
    if (i >= 0 && i < n && STEPS[i] != page_zoom) zoom_set(STEPS[i]);
}
