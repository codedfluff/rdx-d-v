/* browser.c - what tools/fuzz/run.py feeds to the browser: pages, style
   sheets, scripts, drawings and fonts. The browser itself is in here whole;
   its window and the network are not used (hostsys.c refuses them). */
#define main browser_main
#include "../../user/programs/browser.c"
#undef main
#include "guard.h"

static int page_keep; /* the next input goes into the same page */
static canvas *screen; /* what is painted on */

static void page_shown(void) {
    relayout();
    paint_page(screen, 0, 0, 0);
    if (page_height > screen->height) paint_page(screen, page_height - screen->height, 0, 0);
}

static void page_of(const char *html, int len, int scripts) {
    js_enabled = scripts;
    parse_html(html, len);
    update_page_title();
    find_meta_refresh();
    load_stylesheets(1);
    init_controls();
    if (scripts && document) {
        js_page_start();
        dom_dirty = 1;
        js_run_page_scripts();
        page_interactive();
        init_controls_mode(1);
        dom_dirty = 0;
    }
    collect_links();
    page_shown();
}

static char *around(const char *before, const unsigned char *d, size_t n, const char *after, int *len) {
    size_t a = strlen(before), b = strlen(after);
    char *s = malloc(a + n + b + 1);
    memcpy(s, before, a);
    memcpy(s + a, d, n);
    memcpy(s + a + n, after, b + 1);
    *len = (int)(a + n + b);
    return s;
}

static void fuzz_html(const unsigned char *d, size_t n) {
    int len;
    char *page = around("", d, n, "", &len);
    page_of(page, len, 0);
    free(page);
}

static void fuzz_css(const unsigned char *d, size_t n) {
    int len;
    char *page = around("<style>", d, n, "</style><body><div class=a id=b>text <b>bold</b><p class='x y'>more <i>text</i></p><img src=x width=9></div>"
                        "<ul><li>one<li>two</ul><table><tr><td>1<td rowspan=2>2<tr><td>3</table><input value=v><button>b</button><span data-a=1>s</span></body>", &len);
    page_of(page, len, 0);
    free(page);
}

static void fuzz_js(const unsigned char *d, size_t n) {
    int len;
    char *page = around("<body><div id=a class='b c'>text</div><script>", d, n, "</script>", &len);
    page_of(page, len, 1);
    for (int i = 0; i < 5 && !js_navigate; i++) {
        js_run_timers();
        if (dom_dirty) {
            dom_dirty = 0;
            page_shown();
        }
    }
    free(js_navigate);
    js_navigate = NULL;
    free(page);
}

/* The world scripts live in, made once and used for many inputs. */
static void script_world(void) {
    static int tries;
    if (tries++ % 500 == 0) {
        page_keep = 0;
        free_page();
        page_of("<body>", 6, 1);
        page_keep = 1;
    }
    js_maybe_gc();
}

static void fuzz_jsparse(const unsigned char *d, size_t n) { /* only read, not run: far more of them */
    int len;
    char *text = around("", d, n, "", &len);
    script_world();
    parse_script(text, len);
    free(text);
}

static void fuzz_regex(const unsigned char *d, size_t n) { /* flags, the pattern, a 0, what to look in */
    if (n < 2) return;
    int len;
    char *text = around("", d, n, "", &len);
    script_world();
    char flags[8];
    int k = 0;
    for (int i = 0; i < 6; i++)
        if (d[0] >> i & 1) flags[k++] = "imsuvg"[i];
    size_t pattern = strlen(text + 1);
    const char *in = pattern + 2 < n ? text + 2 + pattern : "aaaaaaaaaaaaaaaaaaaaaaaab";
    const char *error = NULL;
    Regex *re = regex_compile(str_new(text + 1, (int)pattern), str_new(flags, k), &error);
    if (re) {
        int *caps = malloc(sizeof(int) * 2 * (size_t)(re->groups + 1));
        JsStr *s = str_new(in, (int)(text + len - in) > 0 && in > text && in <= text + len ? (int)(text + len - in) : (int)strlen(in));
        for (int at = 0, i = 0; i < 5 && at <= str_units(s) && regex_exec(re, s, at, 0, caps); i++) at = caps[1] > at ? caps[1] : at + 1;
        free(caps);
        regex_free(re);
    }
    free(text);
}

static void fuzz_svg(const unsigned char *d, size_t n) {
    image img;
    int w = 0, h = 0, len;
    char *text = around("", d, n, "", &len);
    if (svg_render_text(text, len, 40, 30, 0xFF102030, &img, &w, &h) == 0) image_free(&img);
    free(text);
}

static void fuzz_font(const unsigned char *d, size_t n) {
    web_font_count = 1;
    unsigned char *data = malloc(n + 1);
    memcpy(data, d, n);
    Font *f = &font_table[FONT_WEB0];
    if (n > 4 && !memcmp(d, "ttcf", 4)) { /* (collections come from /Fonts only) */
        memset(f, 0, sizeof(*f));
        f->d = data;
        f->len = n;
        if (!font_parse(f)) {
            free(data);
            memset(f, 0, sizeof(*f));
            return;
        }
        f->state = 1;
    } else if (!web_font_install(0, data, n)) return;
    for (unsigned code = 'A'; code < 0x100; code += code == 'C' ? 1 : 37) font_render(FONT_WEB0, f, ft_glyph_index(f, code), 20 * 64, 0);
    for (unsigned g = 0; g < 12; g++) font_render(FONT_WEB0, f, g, 20 * 64, 0);
    for (unsigned g = 0; f->colr && g < 40; g++) {
        unsigned layer, count = font_layers(f, g, &layer);
        for (unsigned k = 0; k < count && k < 64; k++) {
            unsigned at = layer + k * 4;
            if (font_palette(f, ft_u16(f, at + 2), 0x123456)) font_render(FONT_WEB0, f, ft_u16(f, at), 20 * 64, 0);
        }
    }
    free((void *)f->d);
    memset(f, 0, sizeof(*f));
}

void host_ready(void);
void _start(char *line) { (void)line; }
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    static int ready;
    char stack_top;
    if (!ready) {
        host_ready();
        heap_began = sbrk(0);
        realm_boot(&stack_top);
        screen = calloc(1, sizeof(canvas));
        screen->width = 600;
        screen->height = 400;
        screen->stride = 600;
        screen->pixels = calloc(600 * 400, 4);
        dumping = realm_dumping = 1;
        js_step_limit = 300000;
        ready = 1;
    }
    js_stack_top = &stack_top;
    guard_try(data, size);
    strcpy(current_url, "http://fuzz.invalid/page");
    strcpy(base_url, current_url);
    (void)fuzz_html, (void)fuzz_css, (void)fuzz_js, (void)fuzz_svg, (void)fuzz_font, (void)fuzz_jsparse, (void)fuzz_regex, (void)browser_main;
    TARGET(data, size);
    if (!page_keep) free_page();
    guard_done();
    return 0;
}
