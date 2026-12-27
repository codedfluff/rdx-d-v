/* pdf - read PDF files: pages one below the other, with search, links,
   the table of contents, small pictures of all pages, and copying of text.
   Usage: pdf [file]                         (without one, it asks which)
          pdf --info <file>                  title, pages, contents and links
          pdf --text [--page n] <file>       its text
          pdf --page <n> <file> <out.png>    a page as a picture; -s 200: twice
                                             as large as on paper (150 if not said)
          pdf --make <text or picture> <out.pdf>   the other way round
          -p <password> with any of them, for a locked file */
#include "oneline.h"
#include "pdf.h"
#include "png.h"
#include "image.h"
#include "print.h"
#include "ui.h"

#define BAR 44
#define SIDE 236
#define GAP 12
#define SMALL 128 /* how wide the small pictures are */

/* ---------------------------------------------------------------- the document, and who works on it */

/* Everything about the Pdf itself is done by one thread (worker); the window
   only sees what it has put here. */
static mutex_t lock;
static cond_t news;             /* for the worker: there is something to do */
static cond_t idle;             /* for the window: the worker stopped */
static int bell[2];             /* the worker writes here: look again */
static Pdf *doc;
static int busy, hold;          /* the worker is at it; it must not begin anything */

static int pages;
static float *page_w, *page_h;  /* in points */
static char path[400], password_given[100];
static int is_locked;           /* it wants a password first */
static PdfHeading *headings;
static int heading_count;
static unsigned char *heading_open;

typedef struct { int page, x, y; double scale; canvas c; u64 used; } Shot; /* a drawn page, or a part of it from (x, y) */
#define SHOTS 24
#define SHOT_PIXELS 24000000
static Shot shot[SHOTS];
static u64 clock_now;

typedef struct { int page, x, y, w, h; double scale; } Want;
static Want want[8], doing;
static int wants;

typedef struct { int page; PdfText t; PdfLink *links; int link_count; u64 used; } Words;
#define WORDS 10
static Words words[WORDS];
static int want_words[8], want_word_count;

static canvas *small;           /* a small picture for each page */
static int want_small[24], want_small_count, small_count;

typedef struct { int page, from, to; float y; } Hit;
static Hit *hits;
static int hit_count, hit_room, hit_page, hit_now; /* hit_page: how far the search is */
static unsigned what[130];      /* what is looked for; the top bit: after a space */
static int what_len;

static int copy_wanted, copy_a, copy_ai, copy_b, copy_bi; /* letters from (page, index) to (page, index) */
static char *copied;

static void free_words(Words *w) {
    free(w->t.letters);
    pdf_links_free(w->links, w->link_count);
    *w = (Words){-1, {0}, NULL, 0, 0};
}

static Words *words_for(int page) { /* (with the lock held) */
    for (int i = 0; i < WORDS; i++)
        if (words[i].used && words[i].page == page) {
            words[i].used = ++clock_now;
            return &words[i];
        }
    return NULL;
}

static int shot_fits(const Shot *s, const Want *w) {
    return s->c.pixels && s->page == w->page && s->scale == w->scale && s->x <= w->x && s->y <= w->y && s->x + s->c.width >= w->x + w->w && s->y + s->c.height >= w->y + w->h;
}

/* Where in a page's text it is. */
static void search_page(int page, const PdfText *t) {
    double w, h;
    pdf_page_size(doc, page, &w, &h);
    for (int i = 0; i + what_len <= t->count; i++) {
        int k = 0;
        for (; k < what_len; k++) {
            const PdfLetter *l = &t->letters[i + k];
            unsigned c = utf8_lower(l->letter), v = what[k] & 0x7FFFFFFF;
            if (c != v && utf8_base(c) != v) break;
            if (k && (l->before != 0) != (int)(what[k] >> 31)) break;
        }
        if (k < what_len) continue;
        mutex_lock(&lock);
        if (hit_count == hit_room) {
            Hit *more = hit_count < 100000 ? realloc(hits, sizeof(Hit) * (size_t)(hit_room = hit_room * 2 + 64)) : NULL;
            if (!more) {
                hit_room = hit_count;
                mutex_unlock(&lock);
                return;
            }
            hits = more;
        }
        hits[hit_count++] = (Hit){page, i, i + what_len, t->letters[i].y0};
        mutex_unlock(&lock);
        i += what_len - 1;
    }
}

static char *make_copy(int a, int ai, int b, int bi) {
    char *all = NULL;
    size_t n = 0;
    for (int page = a; page <= b && n < GUI_CLIPBOARD_MAX; page++) {
        PdfText t;
        pdf_text(doc, page, &t);
        char *s = pdf_text_copy(&t, page == a ? ai : 0, page == b ? bi : t.count);
        size_t len = s ? strlen(s) : 0;
        char *more = realloc(all, n + len + 2);
        if (more) {
            all = more;
            if (n) all[n++] = '\n';
            if (s) memcpy(all + n, s, len);
            all[n += len] = 0;
        }
        free(s), free(t.letters);
    }
    return all;
}

static void ring(void) { fd_write(bell[1], "!", 1); }

static void worker(void *arg) {
    (void)arg;
    mutex_lock(&lock);
    for (;;) {
        busy = 0;
        cond_wake(&idle);
        if (hold || !doc || is_locked || !pages) {
            cond_wait(&news, &lock);
            continue;
        }
        int job = 0, page = 0;
        Want w = {0};
        for (int i = 0; i < wants && !job; i++) {
            int there = 0;
            for (int k = 0; k < SHOTS; k++) there |= shot_fits(&shot[k], &want[i]);
            if (!there) job = 1, w = want[i];
        }
        if (!job && copy_wanted) job = 2;
        for (int i = 0; i < want_word_count && !job; i++) if (!words_for(want_words[i])) job = 3, page = want_words[i];
        if (!job && what_len && hit_page < pages) job = 4, page = hit_page;
        for (int i = 0; i < want_small_count && !job; i++) if (!small[want_small[i]].pixels) job = 5, page = want_small[i];
        if (!job) {
            cond_wait(&news, &lock);
            continue;
        }
        busy = 1;
        pdf_stop(doc, 0);
        if (job == 1) {
            doing = w;
            size_t all = 0;
            Shot *old = &shot[0];
            for (int i = 0; i < SHOTS; i++) all += (size_t)shot[i].c.width * (size_t)shot[i].c.height;
            for (;;) { /* room for it: what was not seen for longest goes */
                old = &shot[0];
                for (int i = 0; i < SHOTS; i++) if (shot[i].used < old->used) old = &shot[i];
                Shot *full = NULL;
                for (int i = 0; i < SHOTS; i++) if (shot[i].c.pixels && (!full || shot[i].used < full->used)) full = &shot[i];
                if (!old->c.pixels && all + (size_t)w.w * (size_t)w.h <= SHOT_PIXELS) break;
                if (!full) break;
                all -= (size_t)full->c.width * (size_t)full->c.height;
                free(full->c.pixels);
                *full = (Shot){0};
            }
            mutex_unlock(&lock);
            canvas c = canvas_new(w.w, w.h);
            if (c.pixels) pdf_draw(doc, w.page, w.scale, w.x, w.y, &c);
            mutex_lock(&lock);
            int stopped = !doing.w;
            doing.w = 0;
            if (stopped || !c.pixels) {
                free(c.pixels);
                if (!stopped) wants = 0; /* (no memory: not again and again) */
                continue;
            }
            *old = (Shot){w.page, w.x, w.y, w.scale, c, ++clock_now};
            ring();
            continue;
        }
        if (job == 2) {
            int a = copy_a, ai = copy_ai, b = copy_b, bi = copy_bi;
            copy_wanted = 0;
            mutex_unlock(&lock);
            char *s = make_copy(a, ai, b, bi);
            mutex_lock(&lock);
            free(copied);
            copied = s;
            ring();
        } else if (job == 3 || job == 4) {
            unsigned was[130];
            int len = what_len;
            memcpy(was, what, sizeof(was));
            mutex_unlock(&lock);
            Words n = {page, {0}, NULL, 0, 0};
            pdf_text(doc, page, &n.t);
            if (job == 3) n.link_count = pdf_links(doc, page, &n.links);
            else search_page(page, &n.t);
            mutex_lock(&lock);
            if (job == 4) {
                if (len == what_len && !memcmp(was, what, sizeof(unsigned) * (size_t)len) && hit_page == page) {
                    hit_page++;
                    if (hit_page % 32 == 0 || hit_page == pages || hit_count) ring();
                }
                free(n.t.letters);
                continue;
            }
            Words *old = &words[0];
            for (int i = 0; i < WORDS; i++) if (words[i].used < old->used) old = &words[i];
            free_words(old);
            n.used = ++clock_now;
            *old = n;
            ring();
        } else {
            double pw = page_w[page], ph = page_h[page], scale = SMALL / pw;
            if (ph * scale > SMALL * 2) scale = SMALL * 2 / ph;
            mutex_unlock(&lock);
            canvas c = canvas_new((int)(pw * scale + 0.5) + (pw * scale < 0.5), (int)(ph * scale + 0.5) + (ph * scale < 0.5));
            if (c.pixels) pdf_draw(doc, page, scale, 0, 0, &c);
            mutex_lock(&lock);
            if (++small_count > 300) { /* the ones farthest from here go */
                int far = page;
                for (int i = 0; i < pages; i++) if (small[i].pixels && (i > page ? i - page : page - i) > (far > page ? far - page : page - far)) far = i;
                free(small[far].pixels);
                small[far] = (canvas){0};
                small_count--;
            }
            small[page] = c;
            if (!c.pixels) want_small_count = 0;
            ring();
        }
    }
}

/* Have the worker stop, and keep it from beginning anything. */
static void pause_work(void) {
    mutex_lock(&lock);
    hold = 1;
    doing.w = 0;
    if (doc) pdf_stop(doc, 1);
    while (busy) cond_wait(&idle, &lock);
}
static void go_on(void) {
    hold = 0;
    cond_wake(&news);
    mutex_unlock(&lock);
}

/* ---------------------------------------------------------------- the window */

static gui_window *win;
static enum { FIT_WIDTH, FIT_PAGE, FIT_NONE } fit = FIT_WIDTH;
static double zoom = 1, scale;  /* 1: as large as on paper, on a screen with 96 dots to the inch */
static int *top_of;             /* where each page begins */
static int tall, broad, sx, sy;
static enum { SIDE_NONE, SIDE_CONTENTS, SIDE_PAGES } side = SIDE_NONE;
static int side_scroll, side_tall;
static int full;                /* over the whole screen */
static enum { F_NONE, F_FIND, F_PAGE, F_PASSWORD } focus;
static oneline find, page_box, secret;
static char *about[5];         /* title, author... */
static int mended;
static const char *trouble;     /* why there is nothing to see */
static int details;             /* the card with title and author */
static int sel_a = -1, sel_ai, sel_b, sel_bi; /* chosen letters: from where it began to where the pointer is */
static int pointer_x = -1, pointer_y = -1;
static char hint[600];

typedef struct { int page; float y; } Place;
static Place back[60], forth[60];
static int backs, forths;

enum { B_NONE, B_OPEN, B_CONTENTS, B_PAGES, B_PAGE, B_LESS, B_MORE, B_ZOOM, B_WIDTH, B_WHOLE, B_FIND, B_BEFORE, B_NEXT, B_BACK, B_UNLOCK, B_ASK };
static struct { int x, y, w, h, id; } button[24];
static int buttons, lit;

static int view_x(void) { return full || side == SIDE_NONE ? 0 : SIDE; }
static int view_y(void) { return full ? 0 : BAR; }
static int view_w(void) { return win->width - view_x() - (full ? 0 : 14); }
static int view_h(void) { return win->height - view_y(); }

static int px_w(int i) { return (int)(page_w[i] * scale + 0.5); }
static int px_h(int i) { return (int)(page_h[i] * scale + 0.5); }

static int page_at(int y) { /* the page at this height of the whole */
    int lo = 0, hi = pages - 1;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (top_of[mid] <= y) lo = mid;
        else hi = mid - 1;
    }
    return lo;
}

static int page_now(void) { return pages ? page_at(sy + view_h() / 3) : 0; }

static void keep_in(void) {
    if (sy > tall - view_h()) sy = tall - view_h();
    if (sy < 0) sy = 0;
    if (sx > broad - view_w()) sx = broad - view_w();
    if (sx < 0) sx = 0;
}

/* Everything's place at the present size. What was at (ax, ay) of the view stays there. */
static void lay_out(int ax, int ay) {
    if (!pages) return;
    int at = scale > 0 ? page_at(sy + ay) : 0;
    double old = scale, fy = old > 0 ? (sy + ay - top_of[at]) / old : 0, fx = old > 0 && broad ? (double)(sx + ax) / (broad > view_w() ? broad : view_w()) : 0.5, wide = 1;
    for (int i = 0; i < pages; i++) if (page_w[i] > wide) wide = page_w[i];
    if (fit == FIT_WIDTH) scale = (view_w() - 2 * GAP) / wide;
    else if (fit == FIT_PAGE) {
        scale = (view_h() - (full ? 0 : 2 * GAP)) / (double)page_h[at];
        double other = (view_w() - (full ? 0 : 2 * GAP)) / (double)page_w[at];
        if (other < scale) scale = other;
    } else scale = zoom * 96 / 72;
    if (scale < 0.02) scale = 0.02;
    zoom = scale * 72 / 96;
    int y = full ? 0 : GAP, w = 0;
    for (int i = 0; i < pages; i++) {
        top_of[i] = y;
        y += px_h(i) + GAP;
        if (px_w(i) > w) w = px_w(i);
    }
    tall = y - (full ? GAP : 0);
    broad = w + 2 * GAP;
    if (full && broad - 2 * GAP <= view_w()) broad = view_w();
    if (old > 0) sy = top_of[at] + (int)(fy * scale + 0.5) - ay;
    sx = (int)(fx * (broad > view_w() ? broad : view_w())) - ax;
    if (fit != FIT_NONE) sx = 0;
    keep_in();
}

static int page_left(int i) { /* in the view */
    int room = broad > view_w() ? broad : view_w();
    return (room - px_w(i)) / 2 - sx;
}

static void set_zoom(double to, int ax, int ay) {
    fit = FIT_NONE;
    zoom = to < 0.05 ? 0.05 : to > 16 ? 16 : to;
    lay_out(ax, ay);
}

static void step_zoom(int by, int ax, int ay) {
    static const int STEPS[] = {5, 8, 12, 17, 25, 33, 50, 67, 75, 90, 100, 110, 125, 150, 175, 200, 250, 300, 400, 500, 600, 800, 1000, 1200, 1600};
    int n = (int)(sizeof(STEPS) / sizeof(STEPS[0])), now = (int)(zoom * 100 + 0.5), i = 0;
    if (by > 0) while (i < n - 1 && STEPS[i] <= now) i++;
    else for (i = n - 1; i > 0 && STEPS[i] >= now;) i--;
    set_zoom(STEPS[i] / 100.0, ax, ay);
}

static Place place_now(void) {
    int i = page_at(sy);
    return (Place){i, (float)((sy - top_of[i]) / scale)};
}
static void go_place(Place p) {
    if (p.page >= pages || p.page < 0) return;
    sy = top_of[p.page] + (int)(p.y * scale);
    keep_in();
}
static void jump(int page, float y) { /* (and Alt+Left goes back) */
    if (page < 0 || page >= pages) return;
    if (backs == 60) memmove(back, back + 1, sizeof(Place) * 59), backs--;
    back[backs++] = place_now();
    forths = 0;
    if (fit == FIT_PAGE) y = 0;
    go_place((Place){page, y});
    if (y > 0 || !full) sy -= full ? 0 : GAP, keep_in();
}

/* ---------------------------------------------------------------- opening */

static void full_path(const char *path, char *out, size_t max) {
    char here[256];
    if (path[0] == '/') snprintf(out, max, "%s", path);
    else {
        getcwd(here, sizeof(here));
        snprintf(out, max, "%s/%s", strcmp(here, "/") ? here : "", path);
    }
}

static void remember(void) { /* where one was, for the last 60 files */
    static char out[60 * 420];
    if (!path[0] || !pages) return;
    size_t n = (size_t)snprintf(out, sizeof(out), "%d %s\n", page_now() + 1, path);
    char *was = read_all(home_path("pdf.cfg"), NULL);
    int lines = 1;
    for (char *p = was; p && *p && lines < 60;) {
        char *end = strchr(p, '\n'), *name = strchr(p, ' ');
        if (end) *end = 0;
        if (name && strcmp(name + 1, path) && n + strlen(p) + 2 < sizeof(out)) n += (size_t)snprintf(out + n, sizeof(out) - n, "%s\n", p), lines++;
        p = end ? end + 1 : NULL;
    }
    free(was);
    int fd = open(home_path("pdf.cfg"), OPEN_WRITE);
    if (fd < 0) return;
    fd_write(fd, out, n);
    close(fd);
}
static int remembered(void) {
    char *was = read_all(home_path("pdf.cfg"), NULL);
    int page = 0;
    for (char *p = was; p && *p && !page;) {
        char *end = strchr(p, '\n'), *name = strchr(p, ' ');
        if (end) *end = 0;
        if (name && !strcmp(name + 1, path)) page = atoi(p);
        p = end ? end + 1 : NULL;
    }
    free(was);
    return page;
}

static void forget_all(void) { /* (with the worker at rest) */
    pdf_close(doc);
    doc = NULL;
    for (int i = 0; i < SHOTS; i++) free(shot[i].c.pixels), shot[i] = (Shot){0};
    for (int i = 0; i < WORDS; i++) free_words(&words[i]);
    for (int i = 0; small && i < pages; i++) free(small[i].pixels);
    free(small), small = NULL;
    small_count = 0;
    pdf_contents_free(headings, heading_count);
    free(heading_open), heading_open = NULL;
    headings = NULL, heading_count = 0;
    for (int i = 0; i < 5; i++) free(about[i]), about[i] = NULL;
    free(page_w), free(page_h), free(top_of);
    page_w = page_h = NULL, top_of = NULL;
    pages = wants = want_word_count = want_small_count = 0;
    hit_count = hit_page = what_len = 0;
    hit_now = -1;
    sel_a = -1;
    backs = forths = 0;
    scale = 0, sx = sy = side_scroll = 0;
    is_locked = details = 0;
}

static void set_title(void) {
    char title[GUI_TEXT];
    const char *name = strrchr(path, '/');
    snprintf(title, sizeof(title), "%s%sPDF viewer", name ? name + 1 : path, path[0] ? " - " : "");
    utf8_trim(title);
    gui_set_title(win, title);
}

static void begin(void) { /* it is open: what the window has to know (worker at rest) */
    int n = pdf_pages(doc);
    page_w = malloc(sizeof(float) * (size_t)n), page_h = malloc(sizeof(float) * (size_t)n), top_of = calloc((size_t)n, sizeof(int)), small = calloc((size_t)n, sizeof(canvas));
    if (!page_w || !page_h || !top_of || !small) {
        trouble = "There is not enough memory for it.";
        return;
    }
    double deep = 0;
    for (int i = 0; i < n; i++) {
        double w, h;
        pdf_page_size(doc, i, &w, &h);
        page_w[i] = (float)w, page_h[i] = (float)h;
        deep += h;
    }
    if (deep * 1.34 * 16 > 2e9 && zoom > 4) zoom = 1;
    heading_count = pdf_contents(doc, &headings);
    heading_open = calloc((size_t)heading_count + 1, 1);
    for (int i = 0; heading_open && i < heading_count; i++) heading_open[i] = heading_count < 40;
    static const char *const WHAT[] = {"Title", "Author", "Subject", "Creator", "Producer"};
    for (int i = 0; i < 5; i++) about[i] = pdf_about(doc, WHAT[i]);
    mended = pdf_is_mended(doc);
    pages = n;
    is_locked = 0;
    if (heading_count && side == SIDE_NONE && win->width > 1000) side = SIDE_CONTENTS;
    if (!heading_count && side == SIDE_CONTENTS) side = SIDE_NONE;
    lay_out(0, 0);
    go_place((Place){remembered() - 1, 0});
}

static void open_path(const char *file) {
    static char full_name[400];
    size_t len;
    int why = 0;
    full_path(file, full_name, sizeof(full_name));
    unsigned char *d = (unsigned char *)read_all(full_name, &len);
    remember();
    pause_work();
    forget_all();
    snprintf(path, sizeof(path), "%s", full_name);
    trouble = NULL;
    focus = F_NONE;
    if (!d) trouble = "The file is not there, or cannot be read.";
    else {
        doc = pdf_open(d, len, password_given[0] ? password_given : NULL, &why);
        password_given[0] = 0;
        if (why == PDF_LOCKED) {
            is_locked = 1;
            focus = F_PASSWORD;
            oneline_set(&secret, "");
        } else if (why == PDF_UNKNOWN_LOCK) trouble = "The file is locked in a way that RDX does not know.";
        else if (!doc) trouble = "This is not a PDF file, or it is too damaged.";
        else {
            begin();
            gui_recent_add(path);
        }
    }
    go_on();
    set_title();
}

static void try_password(void) {
    pause_work();
    int why = pdf_unlock(doc, secret.text);
    oneline_set(&secret, "");
    if (why == PDF_FINE) {
        trouble = NULL;
        focus = F_NONE;
        begin();
        gui_recent_add(path);
    } else trouble = why == PDF_LOCKED ? "That is not its password." : "The file is too damaged.";
    go_on();
}

static void draw(void);
static void resized(void) {
    lay_out(0, 0);
    draw();
}

static void ask_file(void) {
    char name[400];
    snprintf(name, sizeof(name), "%s", path);
    if (gui_choose_file(win, resized, 0, " .pdf", name, sizeof(name))) open_path(name);
}

/* ---------------------------------------------------------------- finding */

static void search(void) {
    int n = 0, space = 0;
    pause_work();
    for (const char *s = find.text; *s && n < 128;) {
        unsigned c;
        s += utf8_get(s, -1, &c);
        if (c == ' ') space = 1;
        else {
            what[n] = utf8_lower(c) | (space && n ? 0x80000000u : 0);
            n++, space = 0;
        }
    }
    what_len = n;
    hit_count = hit_page = 0;
    hit_now = -1;
    go_on();
}

static void show_hit(int i) { /* (with the lock held) */
    if (i < 0 || i >= hit_count) return;
    hit_now = i;
    int y = top_of[hits[i].page] + (int)(hits[i].y * scale);
    if (y < sy + 30 || y > sy + view_h() - 60) sy = y - view_h() / 3;
    keep_in();
}

static void next_hit(int by) {
    mutex_lock(&lock);
    if (hit_count) {
        if (hit_now < 0) { /* the first from here on */
            Place p = place_now();
            int i = 0;
            while (i < hit_count && (hits[i].page < p.page || (hits[i].page == p.page && hits[i].y < p.y))) i++;
            show_hit(by > 0 ? i % hit_count : (i + hit_count - 1) % hit_count);
        } else show_hit((hit_now + by + hit_count) % hit_count);
    }
    mutex_unlock(&lock);
}

/* ---------------------------------------------------------------- choosing text */

static void chosen(int *a, int *ai, int *b, int *bi) {
    int turned = sel_b < sel_a || (sel_b == sel_a && sel_bi < sel_ai);
    *a = turned ? sel_b : sel_a, *ai = turned ? sel_bi : sel_ai;
    *b = turned ? sel_a : sel_b, *bi = turned ? sel_ai : sel_bi;
}
static int any_chosen(void) { return sel_a >= 0 && (sel_a != sel_b || sel_ai != sel_bi); }

/* The place between letters that is nearest to the point; `on`: only if there is a letter. */
static int letter_at(int x, int y, int *page, int *index, int on) {
    if (!pages) return 0;
    int i = page_at(y + sy);
    float fx = (float)((x - page_left(i)) / scale), fy = (float)((y + sy - top_of[i]) / scale), best = 1e9f;
    int found = 0;
    *page = i, *index = 0;
    mutex_lock(&lock);
    Words *w = words_for(i);
    for (int k = 0; w && k < w->t.count; k++) {
        const PdfLetter *l = &w->t.letters[k];
        float dx = fx < l->x0 ? l->x0 - fx : fx > l->x1 ? fx - l->x1 : 0, dy = fy < l->y0 ? l->y0 - fy : fy > l->y1 ? fy - l->y1 : 0, far = dy * 4 + dx;
        if (far >= best) continue;
        best = far;
        *index = on ? k : k + (fx > (l->x0 + l->x1) / 2);
        found = !on || far < 1;
    }
    mutex_unlock(&lock);
    return found;
}

static void copy_text(void) {
    if (!any_chosen()) return;
    mutex_lock(&lock);
    chosen(&copy_a, &copy_ai, &copy_b, &copy_bi);
    copy_wanted = 1;
    cond_wake(&news);
    mutex_unlock(&lock);
}

static void choose_all(void) {
    if (!pages) return;
    sel_a = 0, sel_ai = 0, sel_b = pages - 1, sel_bi = 1 << 28;
}

/* A word (or, `line`, all of the line) around a letter. */
static void choose_word(int x, int y, int line) {
    int page, at;
    if (!letter_at(x, y, &page, &at, 1)) return;
    mutex_lock(&lock);
    Words *w = words_for(page);
    if (w && at < w->t.count) {
        int a = at, b = at + 1;
        const PdfLetter *l = w->t.letters;
        int plain = utf8_letter(l[at].letter);
        while (a > 0 && l[a].before < (line ? 2 : 1) && (line || utf8_letter(l[a - 1].letter) == plain)) a--;
        while (b < w->t.count && l[b].before < (line ? 2 : 1) && (line || utf8_letter(l[b].letter) == plain)) b++;
        sel_a = sel_b = page, sel_ai = a, sel_bi = b;
    }
    mutex_unlock(&lock);
}

static const PdfLink *link_at(int x, int y) { /* (with the lock held) */
    if (!pages || x < view_x() || y < view_y() || x >= view_x() + view_w()) return NULL;
    x -= view_x(), y -= view_y();
    int i = page_at(y + sy);
    float fx = (float)((x - page_left(i)) / scale), fy = (float)((y + sy - top_of[i]) / scale);
    Words *w = words_for(i);
    for (int k = w ? w->link_count - 1 : -1; k >= 0; k--) {
        const PdfLink *l = &w->links[k];
        if (fx >= l->x0 && fx <= l->x1 && fy >= l->y0 && fy <= l->y1) return l;
    }
    return NULL;
}

static void open_address(const char *a) {
    char command[700];
    if (strncasecmp(a, "http://", 7) && strncasecmp(a, "https://", 8)) return;
    for (const char *s = a; *s; s++) if ((unsigned char)*s <= ' ' || *s == '"') return;
    snprintf(command, sizeof(command), "browser %s", a);
    gui_launch(command);
}

/* ---------------------------------------------------------------- drawing */

static void put_button(int x, int y, int w, int h, int id, const char *label, int icon, int state) {
    canvas *c = &win->pixels;
    if (lit == id && !(state & UI_OFF)) state |= UI_LIT;
    ui_button(c, x, y, w, h, label ? label : "", state);
    if (icon) ui_icon(c, x + (w - 16) / 2, y + (h - 16) / 2, 16, icon);
    if (buttons < 24 && !(state & UI_OFF)) button[buttons].x = x, button[buttons].y = y, button[buttons].w = w, button[buttons].h = h, button[buttons++].id = id;
}

static void tint(canvas *c, int x0, int y0, int x1, int y1, unsigned color) { /* like a marker pen */
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > c->width) x1 = c->width;
    if (y1 > c->height) y1 = c->height;
    unsigned r = (color >> 16 & 255) + 1, g = (color >> 8 & 255) + 1, b = (color & 255) + 1;
    for (int y = y0; y < y1; y++) {
        unsigned *p = c->pixels + (size_t)y * (size_t)c->stride;
        for (int x = x0; x < x1; x++) p[x] = ((p[x] >> 16 & 255) * r >> 8) << 16 | ((p[x] >> 8 & 255) * g >> 8) << 8 | (p[x] & 255) * b >> 8;
    }
}

/* Mark letters, a line at a time. (x, y): the page's corner. */
static void mark(canvas *c, const PdfText *t, int from, int to, int x, int y, unsigned color) {
    if (from < 0) from = 0;
    if (to > t->count) to = t->count;
    for (int i = from; i < to;) {
        float x0 = t->letters[i].x0, y0 = t->letters[i].y0, x1 = t->letters[i].x1, y1 = t->letters[i].y1;
        int k = i + 1;
        for (; k < to && t->letters[k].before < 2; k++) {
            const PdfLetter *l = &t->letters[k];
            if (l->x0 < x0) x0 = l->x0;
            if (l->x1 > x1) x1 = l->x1;
            if (l->y0 < y0) y0 = l->y0;
            if (l->y1 > y1) y1 = l->y1;
        }
        tint(c, x + (int)(x0 * scale), y + (int)(y0 * scale), x + (int)(x1 * scale) + 1, y + (int)(y1 * scale) + 1, color);
        i = k;
    }
}

/* What there is of the page at another size, until it is drawn. */
static void stand_in(canvas *c, int page, int x, int y) {
    const canvas *from = NULL;
    double k = 0;
    int ox = 0, oy = 0, w = px_w(page), h = px_h(page);
    for (int i = 0; i < SHOTS; i++)
        if (shot[i].c.pixels && shot[i].page == page && shot[i].scale / scale > k) k = shot[i].scale / scale, from = &shot[i].c, ox = shot[i].x, oy = shot[i].y;
    if (!from && small[page].pixels) from = &small[page], k = (double)from->width / w;
    if (!from) return;
    int step = (int)(k * 65536);
    for (int j = y < 0 ? -y : 0; j < h && y + j < c->height; j++) {
        int fy = (int)((i64)j * step >> 16) - oy;
        if (fy < 0 || fy >= from->height) continue;
        unsigned *to = c->pixels + (size_t)(y + j) * (size_t)c->stride;
        const unsigned *row = from->pixels + (size_t)fy * (size_t)from->stride;
        for (int i = x < 0 ? -x : 0; i < w && x + i < c->width; i++) {
            int fx = (int)((i64)i * step >> 16) - ox;
            if (fx >= 0 && fx < from->width) to[x + i] = row[fx];
        }
    }
}

static void draw_pages(void) {
    canvas c = win->pixels;
    c.pixels += (size_t)view_y() * (size_t)c.stride + (size_t)view_x();
    c.width = view_w(), c.height = view_h();
    fill_rect(&c, 0, 0, c.width, c.height, full ? 0x101418 : ui_theme(0xC3CCD7));
    if (!pages) return;
    int first = page_at(sy), n = 0, a = -1, ai = 0, b = -1, bi = 0;
    if (any_chosen()) chosen(&a, &ai, &b, &bi);
    want_word_count = 0;
    Want now[8];
    for (int i = first; i < pages && top_of[i] < sy + c.height; i++) {
        int x = page_left(i), y = top_of[i] - sy, w = px_w(i), h = px_h(i);
        if (!full) ui_shadow(&c, x, y, w, h, 5, 70);
        fill_rect(&c, x, y, w, h, 0xFFFFFF);
        if (y + h <= 0) continue;
        Want see = {i, x < 0 ? -x : 0, y < 0 ? -y : 0, 0, 0, scale};
        see.w = (x + w < c.width ? w : c.width - x) - see.x, see.h = (y + h < c.height ? h : c.height - y) - see.y;
        if (see.w <= 0 || see.h <= 0) continue;
        int there = 0;
        for (int k = 0; k < SHOTS && !there; k++)
            if (shot_fits(&shot[k], &see)) {
                shot[k].used = ++clock_now;
                blit(&c, x + see.x, y + see.y, &shot[k].c, see.x - shot[k].x, see.y - shot[k].y, see.w, see.h);
                there = 1;
            }
        if (!there) stand_in(&c, i, x, y);
        if (n < 6 && !there) {
            if ((i64)w * h <= 5000000) see = (Want){i, 0, 0, w, h, scale};
            else { /* a part, with something around it */
                int mx = c.width * 2 / 5, my = c.height * 2 / 5, x1 = see.x + see.w + mx, y1 = see.y + see.h + my;
                see.x = see.x > mx ? see.x - mx : 0, see.y = see.y > my ? see.y - my : 0;
                see.w = (x1 < w ? x1 : w) - see.x, see.h = (y1 < h ? y1 : h) - see.y;
            }
            now[n++] = see;
        }
        if (want_word_count < 8) want_words[want_word_count++] = i;
        Words *t = words_for(i);
        if (!t) continue;
        for (int k = 0; k < hit_count; k++) if (hits[k].page == i) mark(&c, &t->t, hits[k].from, hits[k].to, x, y, k == hit_now ? 0xFFB347 : 0xFFF07A);
        if (a >= 0 && i >= a && i <= b) mark(&c, &t->t, i == a ? ai : 0, i == b ? bi : 1 << 28, x, y, 0xA9CDFB);
    }
    /* The one before and the one after, too, while there is nothing else. */
    for (int k = 0; k < 2; k++) {
        int i = k ? first - 1 : want_word_count ? want_words[want_word_count - 1] + 1 : first + 1;
        if (i >= 0 && i < pages && n < 8 && (i64)px_w(i) * px_h(i) <= 5000000) now[n++] = (Want){i, 0, 0, px_w(i), px_h(i), scale};
    }
    memcpy(want, now, sizeof(Want) * (size_t)n);
    wants = n;
    if (doing.w) { /* is that still wanted? */
        int still = 0;
        for (int i = 0; i < n; i++) still |= !memcmp(&want[i], &doing, sizeof(Want));
        if (!still) doing.w = 0, pdf_stop(doc, 1);
    }
}

static int heading_seen(int i) { /* are all those above it open? */
    for (int d = headings[i].depth, k = i - 1; k >= 0 && d > 0; k--)
        if (headings[k].depth < d) {
            if (!heading_open[k]) return 0;
            d = headings[k].depth;
        }
    return 1;
}

static void draw_side(void) {
    canvas *all = &win->pixels, c = *all;
    fill_rect(all, 0, BAR, SIDE, win->height - BAR, UI_PANEL);
    c.pixels += (size_t)BAR * (size_t)c.stride;
    c.width = SIDE - 1, c.height = win->height - BAR;
    want_small_count = 0;
    int y = 6 - side_scroll, px = pointer_x, py = pointer_y - BAR;
    if (side == SIDE_CONTENTS) {
        int here = -1;
        for (int i = 0; i < heading_count; i++)
            if (headings[i].page >= 0 && top_of[headings[i].page] + headings[i].top * scale <= sy + view_h() / 4) here = i;
        for (int i = 0; i < heading_count; i++) {
            if (!heading_seen(i)) continue;
            if (y > -26 && y < c.height) {
                int x = 10 + (headings[i].depth < 8 ? headings[i].depth : 8) * 14, more = i + 1 < heading_count && headings[i + 1].depth > headings[i].depth;
                if (i == here || (px >= 0 && px < SIDE - 14 && py >= y && py < y + 25)) ui_pick(&c, 4, y, SIDE - 20, 24, i == here);
                if (more) for (int k = 0; k < 5; k++) { /* a triangle */
                    if (heading_open[i]) ui_box(&c, x + k, y + 9 + k, 9 - 2 * k, 1, 0, UI_FAINT, UI_FAINT);
                    else ui_box(&c, x + 2 + k, y + 7 + k, 1, 9 - 2 * k, 0, UI_FAINT, UI_FAINT);
                }
                ui_text_fit(&c, x + 15, y + 4, SIDE - 36 - x, headings[i].title, UI_SIZE, 0, headings[i].page < 0 ? UI_FAINT : UI_INK);
            }
            y += 25;
        }
    } else {
        for (int i = 0; i < pages; i++) {
            double k = SMALL / page_w[i];
            if (page_h[i] * k > SMALL * 2) k = SMALL * 2 / page_h[i];
            int w = (int)(page_w[i] * k + 0.5), h = (int)(page_h[i] * k + 0.5);
            if (h < 1) h = 1;
            if (w < 1) w = 1;
            if (y + h + 30 > 0 && y < c.height) {
                int x = (SIDE - 14 - w) / 2;
                if (i == page_now()) ui_pick(&c, x - 8, y, w + 16, h + 28, 1);
                ui_shadow(&c, x, y + 6, w, h, 4, 60);
                fill_rect(&c, x, y + 6, w, h, 0xFFFFFF);
                if (small[i].pixels) blit(&c, x, y + 6, &small[i], 0, 0, w, h);
                else if (want_small_count < 24) want_small[want_small_count++] = i;
                char name[24];
                snprintf(name, sizeof(name), "%d", i + 1);
                ui_text(&c, (SIDE - 14 - ui_text_width(name, 12, 0)) / 2, y + h + 9, name, 12, 0, UI_INK);
            }
            y += h + 36;
        }
    }
    side_tall = y + side_scroll + 6;
    ui_scrollbar(&c, SIDE - 14, 1, 12, c.height - 2, side_scroll, c.height, side_tall);
    ui_box(all, SIDE - 1, BAR, 1, win->height - BAR, 0, UI_RULE, UI_RULE);
}

static void draw_bar(void) {
    canvas *c = &win->pixels;
    char s[80];
    int x = 8, off = pages ? 0 : UI_OFF, w = win->width;
    ui_toolbar(c, 0, 0, w, BAR);
    put_button(x, 8, 62, 28, B_OPEN, "Open...", 0, 0), x += 70;
    put_button(x, 8, 30, 28, B_CONTENTS, NULL, ICON_LOG, heading_count ? side == SIDE_CONTENTS ? UI_ON : 0 : UI_OFF), x += 32;
    put_button(x, 8, 30, 28, B_PAGES, NULL, ICON_FILE, off | (side == SIDE_PAGES && pages ? UI_ON : 0)), x += 40;
    if (focus != F_PAGE) {
        if (pages) snprintf(s, sizeof(s), "%d", page_now() + 1);
        else s[0] = 0;
        oneline_set(&page_box, s);
    }
    if (pages) {
        ui_field(c, x, 9, 48, 26, page_box.text, focus == F_PAGE ? page_box.caret : -1, NULL);
        if (buttons < 24) button[buttons].x = x, button[buttons].y = 8, button[buttons].w = 48, button[buttons].h = 28, button[buttons++].id = B_PAGE;
        snprintf(s, sizeof(s), "of %d", pages);
        x += 54;
        x += ui_text(c, x, 14, s, UI_SIZE, 0, UI_INK) + 12;
    }
    put_button(x, 8, 28, 28, B_LESS, "-", 0, off), x += 30;
    snprintf(s, sizeof(s), "%d%%", (int)(zoom * 100 + 0.5));
    put_button(x, 8, 54, 28, B_ZOOM, pages ? s : "", 0, off), x += 56;
    put_button(x, 8, 28, 28, B_MORE, "+", 0, off), x += 36;
    if (w > 860) {
        put_button(x, 8, 82, 28, B_WIDTH, "Page width", 0, off | (fit == FIT_WIDTH && pages ? UI_ON : 0)), x += 84;
        put_button(x, 8, 86, 28, B_WHOLE, "Whole page", 0, off | (fit == FIT_PAGE && pages ? UI_ON : 0)), x += 94;
    }
    /* What is looked for, at the right. */
    int room = w - x - 8 - 60, n = room > 220 ? 220 : room;
    if (!pages || n < 60) return;
    int fx = w - 8 - 60 - n;
    put_button(w - 66, 8, 28, 28, B_BEFORE, "\xE2\x80\xB9", 0, hit_count ? 0 : UI_OFF);
    put_button(w - 36, 8, 28, 28, B_NEXT, "\xE2\x80\xBA", 0, hit_count ? 0 : UI_OFF);
    ui_field(c, fx, 9, n - 4, 26, find.text, focus == F_FIND ? find.caret : -1, "Find (Ctrl+F)");
    if (buttons < 24) button[buttons].x = fx, button[buttons].y = 8, button[buttons].w = n - 4, button[buttons].h = 28, button[buttons++].id = B_FIND;
    if (what_len) {
        if (hit_now >= 0) snprintf(s, sizeof(s), "%d of %d", hit_now + 1, hit_count);
        else snprintf(s, sizeof(s), hit_count ? "%d found" : hit_page < pages ? "looking..." : "not found", hit_count);
        int tw = ui_text_width(s, 12, 0);
        if (fx - x > tw + 10) ui_text(c, fx - tw - 8, 15, s, 12, 0, hit_count || hit_page < pages ? UI_FAINT : ui_theme(0xB3261E));
    }
}

static void draw_details(void) {
    static const char *const LABEL[] = {"Title", "Written by", "About", "Made with", "PDF by"};
    canvas *c = &win->pixels;
    int w = 460, h = 246, x = (win->width - w) / 2, y = (win->height - h) / 2;
    char s[200];
    i64 bytes;
    ui_card(c, x, y, w, h);
    ui_icon(c, x + 18, y + 16, 32, ICON_PDF);
    const char *name = strrchr(path, '/');
    ui_text_fit(c, x + 62, y + 22, w - 80, name ? name + 1 : path, 15, 1, UI_INK);
    int ly = y + 62;
    for (int i = 0; i < 5; i++, ly += 22) {
        const char *v = about[i];
        ui_text(c, x + 20, ly, LABEL[i], UI_SIZE, 0, UI_FAINT);
        ui_text_fit(c, x + 120, ly, w - 140, v ? v : "-", UI_SIZE, 0, UI_INK);
    }
    snprintf(s, sizeof(s), "%d, the first %d x %d mm", pages, (int)(page_w[0] * 25.4f / 72 + 0.5f), (int)(page_h[0] * 25.4f / 72 + 0.5f));
    ui_text(c, x + 20, ly, "Pages", UI_SIZE, 0, UI_FAINT);
    ui_text(c, x + 120, ly, s, UI_SIZE, 0, UI_INK);
    ly += 22;
    if (file_stat(path, &bytes, NULL) == 0) {
        snprintf(s, sizeof(s), "%llu KB%s", (unsigned long long)(bytes + 1023) / 1024, mended ? "; it is damaged, something may be missing" : "");
        ui_text(c, x + 20, ly, "Size", UI_SIZE, 0, UI_FAINT);
        ui_text_fit(c, x + 120, ly, w - 140, s, UI_SIZE, 0, UI_INK);
    }
}

static void draw(void) {
    gui_pointer(win, view_x(), view_y(), view_w(), view_h(), pages ? POINT_TEXT : POINT_ARROW);
    canvas *c = &win->pixels;
    mutex_lock(&lock);
    buttons = 0;
    draw_pages();
    if (!full) {
        draw_bar();
        if (side != SIDE_NONE && pages) draw_side();
        if (pages) {
            fill_rect(c, win->width - 14, BAR, 14, view_h(), ui_theme(0xEFF3F8));
            ui_scrollbar(c, win->width - 14, BAR + 1, 13, view_h() - 2, sy, view_h(), tall);
            if (broad > view_w()) { /* and one to go sideways */
                int room = view_w(), size = (int)((i64)room * room / broad), x = view_x() + (int)((i64)(room - size) * sx / (broad - room));
                ui_surface(c, view_x(), win->height - 12, room, 12, 0, 0xEFF3F8, 0xEFF3F8);
                ui_surface(c, x, win->height - 11, size, 10, 3, 0xC6D2E0, 0xACBCCF);
                ui_edge(c, x, win->height - 11, size, 10, 3, 0x8FA2B9);
            }
        } else fill_rect(c, win->width - 14, BAR, 14, view_h(), ui_theme(0xC3CCD7));
    }
    if (!pages) {
        int x = win->width / 2, y = win->height / 2 - 70;
        ui_icon(c, x - 32, y, 64, is_locked ? ICON_LOCK : ICON_PDF);
        const char *line = is_locked ? "This file is locked. What is its password?" : trouble ? trouble : "No file is open.";
        ui_text(c, x - ui_text_width(line, 15, 0) / 2, y + 76, line, 15, 0, ui_theme(0x1B2A3D));
        if (is_locked) {
            char dots[200];
            int n = 0;
            for (int i = 0; secret.text[i] && n < 190; i++) if ((secret.text[i] & 0xC0) != 0x80) dots[n++] = '*';
            dots[n] = 0;
            ui_field(c, x - 150, y + 106, 210, 28, dots, focus == F_PASSWORD ? n : -1, NULL);
            put_button(x + 68, y + 106, 82, 28, B_UNLOCK, "Open", 0, 0);
            if (trouble) ui_text(c, x - ui_text_width(trouble, UI_SIZE, 0) / 2, y + 144, trouble, UI_SIZE, 0, ui_theme(0xB3261E));
        } else put_button(x - 50, y + 108, 100, 30, B_ASK, "Open...", 0, 0);
    }
    if (details && pages) draw_details();
    if (hint[0]) ui_tip(c, pointer_x, pointer_y, hint);
    cond_wake(&news);
    mutex_unlock(&lock);
    gui_update(win, 0, 0, win->width, win->height);
}

/* ---------------------------------------------------------------- what the person does */

static void full_screen(int on) {
    if (!pages && on) return;
    full = on;
    fit = on ? FIT_PAGE : FIT_WIDTH;
    gui_full(win, on);
    lay_out(0, 0);
}

static void turn_page(int by) {
    if (full || fit == FIT_PAGE) {
        int i = page_at(sy + view_h() / 2) + by;
        if (i < 0) i = 0;
        if (i >= pages) i = pages - 1;
        sy = top_of[i] - (full ? 0 : GAP) + (full ? -(view_h() - px_h(i)) / 2 : 0);
    } else sy += by * (view_h() - 50);
    keep_in();
}

static void press(int id) {
    int cx = view_w() / 2, cy = view_h() / 2;
    if (id != B_FIND && id != B_PAGE && id != B_UNLOCK) focus = is_locked ? F_PASSWORD : F_NONE;
    switch (id) {
    case B_OPEN: case B_ASK: ask_file(); break;
    case B_CONTENTS: side = side == SIDE_CONTENTS ? SIDE_NONE : SIDE_CONTENTS, side_scroll = 0, lay_out(0, 0); break;
    case B_PAGES:
        side = side == SIDE_PAGES ? SIDE_NONE : SIDE_PAGES;
        lay_out(0, 0);
        side_scroll = 0;
        for (int i = 0; side == SIDE_PAGES && i < page_now(); i++) { /* so that this page is to be seen */
            double k = SMALL / page_w[i];
            if (page_h[i] * k > SMALL * 2) k = SMALL * 2 / page_h[i];
            side_scroll += (int)(page_h[i] * k + 0.5) + 36;
        }
        side_scroll = side_scroll > 100 ? side_scroll - 100 : 0;
        break;
    case B_LESS: step_zoom(-1, cx, cy); break;
    case B_MORE: step_zoom(1, cx, cy); break;
    case B_ZOOM: set_zoom(1, cx, cy); break;
    case B_WIDTH: fit = FIT_WIDTH, lay_out(0, 0); break;
    case B_WHOLE: fit = FIT_PAGE, lay_out(0, 0); break;
    case B_BEFORE: next_hit(-1); break;
    case B_NEXT: next_hit(1); break;
    case B_UNLOCK: try_password(); break;
    }
}

static void menu(int x, int y) {
    const gui_menu_item ITEMS[] = {{"Copy", "Ctrl+C", 0, !any_chosen()}, {"Choose all", "Ctrl+A", 0, !pages}, {NULL, NULL, 0, 0}, {"Back to where I was", "Alt+Left", 0, !backs}, {"Over the whole screen", "F11", ICON_SCREEN, !pages},
                                   {NULL, NULL, 0, 0}, {"Open another file...", "Ctrl+O", ICON_FOLDER, 0}, {"About this file", "Ctrl+I", ICON_INFO, !pages}};
    switch (gui_menu(win, x, y, ITEMS, 8)) {
    case 0: copy_text(); break;
    case 1: choose_all(); break;
    case 3:
        if (backs) go_place(back[--backs]);
        break;
    case 4: full_screen(!full); break;
    case 6: ask_file(); break;
    case 7: details = 1; break;
    }
}

static int key(int k, int mods) { /* 0: close */
    if (focus == F_PASSWORD && is_locked) {
        if (k == '\n' || k == '\r') try_password();
        else if (k == KEY_ESCAPE) return 0;
        else if (k == CTRL('O')) ask_file();
        else oneline_key(&secret, k, mods);
        return 1;
    }
    if (details && k != CTRL('I')) {
        details = 0;
        if (k == KEY_ESCAPE) return 1;
    }
    if (k == KEY_F1 + 10) {
        full_screen(!full);
        return 1;
    }
    if (k == CTRL('F')) {
        if (!full && pages) focus = F_FIND, find.caret = (int)strlen(find.text);
        return 1;
    }
    if (k == KEY_F1 + 2) {
        next_hit(mods & MOD_SHIFT ? -1 : 1);
        return 1;
    }
    if (focus == F_FIND) {
        char was[sizeof(find.text)];
        strcpy(was, find.text);
        if (k == KEY_ESCAPE) {
            focus = F_NONE;
            oneline_set(&find, "");
        } else if (k == '\n' || k == '\r') next_hit(mods & MOD_SHIFT ? -1 : 1);
        else if (k == KEY_PAGE_UP || k == KEY_PAGE_DOWN) turn_page(k == KEY_PAGE_UP ? -1 : 1);
        else oneline_key(&find, k, mods);
        if (strcmp(was, find.text)) search();
        return 1;
    }
    if (focus == F_PAGE) {
        if (k == KEY_ESCAPE) focus = F_NONE;
        else if (k == '\n' || k == '\r') {
            int to = atoi(page_box.text);
            focus = F_NONE;
            if (to > 0) jump(to > pages ? pages - 1 : to - 1, 0);
        } else oneline_key(&page_box, k, mods);
        return 1;
    }
    if (mods & MOD_ALT) {
        if (k == KEY_LEFT && backs) forth[forths < 60 ? forths++ : 59] = place_now(), go_place(back[--backs]);
        else if (k == KEY_RIGHT && forths) back[backs < 60 ? backs++ : 59] = place_now(), go_place(forth[--forths]);
        return 1;
    }
    if (k == CTRL('O')) ask_file();
    else if (k == CTRL('Q') || k == CTRL('W')) return 0;
    else if (!pages) return k != KEY_ESCAPE;
    else if (k == KEY_ESCAPE) {
        if (full) full_screen(0);
        else if (any_chosen()) sel_a = -1;
        else if (what_len) oneline_set(&find, ""), search();
    } else if (k == CTRL('C')) copy_text();
    else if (k == CTRL('A')) choose_all();
    else if (k == CTRL('I')) details = !details;
    else if (k == KEY_UP) sy -= 60;
    else if (k == KEY_DOWN) sy += 60;
    else if (k == KEY_LEFT) { if (broad > view_w()) sx -= 60; else turn_page(-1); }
    else if (k == KEY_RIGHT) { if (broad > view_w()) sx += 60; else turn_page(1); }
    else if (k == KEY_PAGE_UP) turn_page(-1);
    else if (k == KEY_PAGE_DOWN || k == ' ') turn_page(1);
    else if (k == KEY_HOME) jump(0, 0);
    else if (k == KEY_END) jump(pages - 1, page_h[pages - 1]);
    else if (k == '+' || k == '=') step_zoom(1, view_w() / 2, view_h() / 2);
    else if (k == '-') step_zoom(-1, view_w() / 2, view_h() / 2);
    else if (k == '1') set_zoom(1, view_w() / 2, view_h() / 2);
    else if (k == '0' || k == 'w') press(B_WIDTH);
    else if (k == 'p') press(B_WHOLE);
    keep_in();
    return 1;
}

static void click_side(int x, int y) {
    int at = 6 - side_scroll;
    y -= BAR;
    if (side == SIDE_CONTENTS) {
        for (int i = 0; i < heading_count; i++) {
            if (!heading_seen(i)) continue;
            if (y >= at && y < at + 25) {
                int tx = 10 + (headings[i].depth < 8 ? headings[i].depth : 8) * 14, more = i + 1 < heading_count && headings[i + 1].depth > headings[i].depth;
                if (more && (x < tx + 13 || headings[i].page < 0)) heading_open[i] ^= 1;
                else jump(headings[i].page, headings[i].top);
                return;
            }
            at += 25;
        }
        return;
    }
    for (int i = 0; i < pages; i++) {
        double k = SMALL / page_w[i];
        if (page_h[i] * k > SMALL * 2) k = SMALL * 2 / page_h[i];
        int h = (int)(page_h[i] * k + 0.5) + 36;
        if (y >= at && y < at + h) {
            jump(i, 0);
            return;
        }
        at += h;
    }
}

enum { G_NONE, G_TEXT, G_SCROLL, G_ACROSS, G_SIDE, G_PAN };
static int grab, grab_x, grab_y, press_x, press_y;

/* Returns 1 if there is something to draw. */
static int mouse(const gui_message *m) {
    static int held, clicks;
    static u64 last;
    static int last_x, last_y;
    int down = m->c & ~held, up = held & ~m->c, x = m->a, y = m->b, changed = 0;
    held = m->c;
    pointer_x = x, pointer_y = y;
    if (down & 2) {
        menu(x, y);
        return 1;
    }
    if (grab) {
        if (grab == G_TEXT) {
            int page, at;
            if (y > view_y() + view_h() - 10) sy += 30, keep_in();
            if (y < view_y() + 10) sy -= 30, keep_in();
            if ((x - press_x) * (x - press_x) + (y - press_y) * (y - press_y) > 9 && letter_at(x - view_x(), y - view_y(), &page, &at, 0)) sel_b = page, sel_bi = at;
        } else if (grab == G_SCROLL) sy = (int)((i64)(y - BAR) * tall / view_h()) - view_h() / 2, keep_in();
        else if (grab == G_ACROSS) sx = (int)((i64)(x - view_x()) * broad / view_w()) - view_w() / 2, keep_in();
        else if (grab == G_SIDE) {
            side_scroll = (int)((i64)(y - BAR) * side_tall / (win->height - BAR)) - (win->height - BAR) / 2;
            if (side_scroll > side_tall - (win->height - BAR)) side_scroll = side_tall - (win->height - BAR);
            if (side_scroll < 0) side_scroll = 0;
        } else sx = grab_x - x, sy = grab_y - y, keep_in();
        if (!m->c) {
            if (grab == G_TEXT && !any_chosen()) { /* a click: perhaps on a link */
                int page = -1;
                float top = 0;
                char address[600] = "";
                mutex_lock(&lock);
                const PdfLink *l = link_at(x, y);
                if (l) page = l->page, top = l->top, snprintf(address, sizeof(address), "%s", l->address ? l->address : "");
                mutex_unlock(&lock);
                if (address[0]) open_address(address);
                else if (page >= 0) jump(page, top);
            }
            grab = G_NONE;
        }
        (void)up;
        return 1;
    }
    int on = B_NONE;
    for (int i = 0; i < buttons; i++) if (x >= button[i].x && y >= button[i].y && x < button[i].x + button[i].w && y < button[i].y + button[i].h) on = button[i].id;
    if (on != lit) lit = on, changed = 1;
    if (side != SIDE_NONE && !full && x < SIDE) changed = 1;
    char say[600] = "";
    if (!m->c) {
        static const char *const TIPS[] = {[B_CONTENTS] = "Contents", [B_PAGES] = "All pages, small", [B_ZOOM] = "As large as on paper (1)", [B_LESS] = "Smaller (-)", [B_MORE] = "Larger (+)", [B_BEFORE] = "The one before (Shift+F3)", [B_NEXT] = "The next one (F3)", [B_ASK] = NULL};
        if (on && TIPS[on]) snprintf(say, sizeof(say), "%s", TIPS[on]);
        else if (!on) {
            mutex_lock(&lock);
            const PdfLink *l = link_at(x, y);
            if (l && l->address) snprintf(say, sizeof(say), "%.*s", 180, l->address), utf8_trim(say);
            else if (l) snprintf(say, sizeof(say), "Page %d", l->page + 1);
            mutex_unlock(&lock);
        }
    }
    if (strcmp(say, hint)) snprintf(hint, sizeof(hint), "%s", say), changed = 1;
    if (!(down & MOUSE_LEFT)) return changed;
    hint[0] = 0;
    if (details) {
        details = 0;
        return 1;
    }
    u64 t = uptime_ms();
    clicks = t - last < 400 && x - last_x < 5 && last_x - x < 5 && y - last_y < 5 && last_y - y < 5 ? clicks + 1 : 1;
    last = t, last_x = x, last_y = y;
    if (on == B_FIND || on == B_PAGE) {
        focus = on == B_FIND ? F_FIND : F_PAGE;
        if (on == B_PAGE) oneline_set(&page_box, "");
        else find.caret = (int)strlen(find.text);
        return 1;
    }
    if (on) {
        press(on);
        return 1;
    }
    if (!is_locked) focus = F_NONE;
    if (!pages || y < view_y()) return 1;
    if (!full && x >= win->width - 14) {
        grab = G_SCROLL;
        sy = (int)((i64)(y - BAR) * tall / view_h()) - view_h() / 2, keep_in();
        return 1;
    }
    if (!full && broad > view_w() && y >= win->height - 12 && x >= view_x()) {
        grab = G_ACROSS;
        sx = (int)((i64)(x - view_x()) * broad / view_w()) - view_w() / 2, keep_in();
        return 1;
    }
    if (x < view_x()) {
        if (x >= SIDE - 14 && side_tall > win->height - BAR) grab = G_SIDE;
        else click_side(x, y);
        return 1;
    }
    press_x = x, press_y = y;
    if (m->d & MOD_CTRL) {
        grab = G_PAN, grab_x = sx + x, grab_y = sy + y;
        return 1;
    }
    if (clicks > 1) {
        choose_word(x - view_x(), y - view_y(), clicks > 2);
        return 1;
    }
    int page, at;
    if ((m->d & MOD_SHIFT) && sel_a >= 0) {
        if (letter_at(x - view_x(), y - view_y(), &page, &at, 0)) sel_b = page, sel_bi = at;
        return 1;
    }
    sel_a = -1;
    if (letter_at(x - view_x(), y - view_y(), &page, &at, 0)) sel_a = sel_b = page, sel_ai = sel_bi = at;
    grab = G_TEXT;
    return 1;
}

static int show(const char *file) {
    if (gui_connect() < 0) {
        eprintf("pdf: the desktop is not running (pdf --text and pdf --page work without it)\n");
        return 1;
    }
    win = gui_window_new_resizable(1040, 660, "PDF viewer");
    if (!win || pipe(bell) != 0) return 1;
    for (int i = 0; i < WORDS; i++) words[i].page = -1;
    gui_want_hover(win);
    gui_want_files(win, "Open here");
    gui_also(bell, 1);
    if (thread_create(worker, NULL) < 0) return 1;
    draw();
    if (file) open_path(file);
    else ask_file();
    draw();
    for (;;) {
        gui_message m;
        int got = gui_next(&m, -1), again = 0;
        if (got < 0 || (got == 1 && m.type == MSG_CLOSE)) break;
        if (got == 2) {
            char some[64];
            read(bell[0], some, sizeof(some));
            mutex_lock(&lock);
            char *s = copied;
            copied = NULL;
            /* The first one that is found is shown at once. */
            if (what_len && hit_now < 0 && hit_count && focus == F_FIND) {
                int from = page_at(sy), i = 0;
                while (i < hit_count && hits[i].page < from) i++;
                if (i < hit_count) show_hit(i);
                else if (hit_page >= pages) show_hit(0);
            }
            mutex_unlock(&lock);
            if (s) gui_clipboard_set(s, (int)strlen(s));
            free(s);
            again = 1;
        } else if (got == 1) switch (m.type) {
            case MSG_RESIZED: gui_resized(win, &m), lay_out(0, 0), again = 1; break;
            case MSG_THEME: again = 1; break;
            case MSG_KEY:
                hint[0] = 0;
                if (!key(m.a, m.d)) {
                    remember();
                    return 0;
                }
                again = 1;
                break;
            case MSG_WHEEL:
                hint[0] = 0;
                if (m.d & MOD_CTRL) step_zoom(-m.c, m.a - view_x(), m.b - view_y());
                else if (m.a < view_x()) {
                    side_scroll += m.c * 60;
                    if (side_scroll > side_tall - (win->height - BAR)) side_scroll = side_tall - (win->height - BAR);
                    if (side_scroll < 0) side_scroll = 0;
                } else if (full) turn_page(m.c > 0 ? 1 : -1);
                else sy += m.c * 90, keep_in();
                again = 1;
                break;
            case MSG_MOUSE: again = mouse(&m); break;
            case MSG_DROP: {
                char name[400];
                if (gui_dropped_file(name, sizeof(name)) == 0) open_path(name);
                again = 1;
                break;
            }
        }
        if (again && !gui_waiting()) draw();
        else if (again) { /* (many things at once: drawn after the last) */
            gui_message next;
            if (gui_next(&next, 0) == 1) gui_put_back(&next);
            draw();
        }
    }
    remember();
    return 0;
}

/* ---------------------------------------------------------------- without a window */

static Pdf *open_file(const char *file, const char *password) {
    size_t len;
    int why;
    unsigned char *d = (unsigned char *)read_all(file, &len);
    if (!d) {
        eprintf("pdf: %s: no such file\n", file);
        return NULL;
    }
    Pdf *p = pdf_open(d, len, password, &why);
    if (why == PDF_FINE) return p;
    pdf_close(p);
    eprintf("pdf: %s: %s\n", file, why == PDF_LOCKED ? password ? "that is not its password" : "it is locked: give its password with -p" : why == PDF_UNKNOWN_LOCK ? "it is locked in a way that is not known" : "this is no PDF file, or it is too damaged");
    return NULL;
}

static void print_info(Pdf *p) {
    static const char *const ABOUT[] = {"Title", "Author", "Subject", "Creator", "Producer"};
    double w, h;
    pdf_page_size(p, 0, &w, &h);
    printf("%d page%s, %d x %d points%s\n", pdf_pages(p), pdf_pages(p) == 1 ? "" : "s", (int)(w + 0.5), (int)(h + 0.5), pdf_is_mended(p) ? "; it is damaged, something may be missing" : "");
    for (int i = 0; i < 5; i++) {
        char *s = pdf_about(p, ABOUT[i]);
        if (s) printf("  %-9s %s\n", ABOUT[i], s);
        free(s);
    }
    PdfHeading *hd;
    int n = pdf_contents(p, &hd);
    for (int i = 0; i < n; i++) printf("  %*s%s (page %d)\n", hd[i].depth * 2, "", hd[i].title, hd[i].page + 1);
    pdf_contents_free(hd, n);
    for (int i = 0; i < pdf_pages(p); i++) {
        PdfLink *l;
        n = pdf_links(p, i, &l);
        for (int k = 0; k < n; k++)
            if (l[k].address) printf("  page %d: %s\n", i + 1, l[k].address);
        pdf_links_free(l, n);
    }
}

static int make(const char *from, const char *to) {
    size_t len;
    char why[96];
    image img;
    PrintJob j;
    const char *name = strrchr(from, '/');
    char *d = read_all(from, &len);
    if (!d) {
        eprintf("pdf: %s: no such file\n", from);
        return 1;
    }
    print_usual(&j, name ? name + 1 : from, to);
    PdfOut *o;
    if (image_decode((unsigned char *)d, len, &img, why) == 0) {
        canvas c = canvas_new(img.width, img.height);
        o = c.pixels ? pdfout_new(j.title, "RDX") : NULL;
        if (o) {
            double k = j.wide / img.width < j.high / img.height ? j.wide / img.width : j.high / img.height;
            if (k > 0.75) k = 0.75;
            fill_rect(&c, 0, 0, c.width, c.height, 0xFFFFFF);
            image_draw(&c, &img, 0, 0, c.width, c.height);
            pdfout_page(o, j.w, j.h);
            if (pdfout_jpeg(o, (unsigned char *)d, len, j.x, j.y, img.width * k, img.height * k) != 0) pdfout_picture(o, c.pixels, c.stride, c.width, c.height, 0, j.x, j.y, img.width * k, img.height * k);
        }
        free(c.pixels);
        image_free(&img);
    } else o = print_text_pages(&j, d, (i64)len, 1, 9);
    free(d);
    int pages = o ? pdfout_pages(o) : 0;
    if (!o || pdfout_save(o, to) != 0) {
        eprintf("pdf: %s could not be written\n", to);
        return 1;
    }
    printf("%s: %d page%s\n", to, pages, pages == 1 ? "" : "s");
    return 0;
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    const char *password = NULL, *file = NULL, *out = NULL;
    int page = 0, info = 0, text = 0;
    if (argc == 4 && !strcmp(argv[1], "--make")) return make(argv[2], argv[3]);
    double size = 1.5;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-p") && i + 1 < argc) password = argv[++i];
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) size = atoi(argv[++i]) / 100.0;
        else if (!strcmp(argv[i], "--page") && i + 1 < argc) page = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--info")) info = 1;
        else if (!strcmp(argv[i], "--text")) text = 1;
        else if (!file) file = argv[i];
        else out = argv[i];
    }
    if (!info && !text && !page) {
        if (password) snprintf(password_given, sizeof(password_given), "%s", password);
        return show(file);
    }
    if (!file || (page && !text && !info && !out) || size < 0.01 || size > 20) {
        eprintf("usage: pdf --info <file>, pdf --text [--page n] <file>, pdf --page <n> <file> <out.png>, pdf --make <text or picture> <out.pdf>\n");
        return 2;
    }
    Pdf *p = open_file(file, password);
    if (!p) return 1;
    int bad = page < 0 || page > pdf_pages(p);
    if (bad) eprintf("pdf: there is no page %d\n", page);
    else if (info) print_info(p);
    else if (text) {
        for (int i = page ? page - 1 : 0; i < (page ? page : pdf_pages(p)); i++) {
            PdfText t;
            pdf_text(p, i, &t);
            char *s = pdf_text_copy(&t, 0, t.count);
            printf("%s\n", s ? s : "");
            free(s), free(t.letters);
        }
    } else {
        double w, h;
        pdf_page_size(p, page - 1, &w, &h);
        canvas c = canvas_new((int)(w * size + 0.5), (int)(h * size + 0.5));
        u64 at = uptime_ms();
        if (c.pixels) pdf_draw(p, page - 1, size, 0, 0, &c);
        if (!c.pixels || png_save(out, &c, 0, 0, c.width, c.height) != 0) eprintf("pdf: %s could not be written\n", out), bad = 1;
        else printf("page %d: %d x %d, drawn in %llu ms\n", page, c.width, c.height, (unsigned long long)(uptime_ms() - at));
    }
    pdf_close(p);
    return bad;
}
