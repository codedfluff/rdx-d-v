/* targets.c - what tools/fuzz/run.py feeds: for each kind of file a function
   that gives the bytes to RDX's own code and looks at all that comes out.
   (The checks are in how it is built: every access outside of what belongs
   to a program is caught.) TARGET is the one that is built. */
#include "rdx.h"
#include "agenda.h"
#include "people.h"
#include "finder.h"
#include "brotli.h"
#include "deflate.h"
#include "image.h"
#include "inflate.h"
#include "package.h"
#include "pattern.h"
#include "pdf.h"
#include "webp.h"
#include "x509.h"
#include "media/aac.h"
#include "media/h264.h"
#include "media/mp4.h"
#include "guard.h"

static volatile unsigned sink;
static void look(const void *p, size_t n) { /* every byte has to be there */
    unsigned v = 0;
    for (size_t i = 0; i < n; i++) v += ((const unsigned char *)p)[i];
    sink = v;
}

static void fuzz_image(const unsigned char *d, size_t n) {
    char why[96];
    image img;
    if (image_decode(d, n, &img, why) != 0) return;
    look(img.pixels, (size_t)img.width * (size_t)img.height * 4);
    image_free(&img);
}

static void fuzz_inflate(const unsigned char *d, size_t n) {
    if (!n) return;
    unsigned char *out = NULL;
    size_t len = 0;
    int (*const how[])(const unsigned char *, size_t, unsigned char **, size_t *, size_t) = {inflate_raw, zlib_decompress, gzip_decompress};
    if (how[d[0] % 3](d + 1, n - 1, &out, &len, 1 << 20) == 0) {
        look(out, len);
        free(out);
    }
}

static void fuzz_brotli(const unsigned char *d, size_t n) {
    static unsigned char *dict;
    if (!dict) {
        size_t len;
        dict = (unsigned char *)read_all("brotli-dict.bin", &len);
        brotli_set_dictionary(dict);
    }
    unsigned char *out = NULL;
    size_t len = 0;
    if (brotli_decompress(d, n, &out, &len, 1 << 20) == 0) {
        look(out, len);
        free(out);
    }
}

/* A calendar: what is read, written and read again has to be the same. */
static void seen_due(const agenda_event *e, i64 day, void *arg) {
    (void)arg;
    if (!agenda_begins(e, day)) __builtin_trap();
}
static void fuzz_ics(const unsigned char *d, size_t n) {
    agenda a = {0}, b = {0};
    char text[200];
    int which[50];
    agenda_take(&a, vlines_of((const char *)d, n));
    for (int i = 0; i < a.count; i++) {
        agenda_when(&a.events[i], text, sizeof(text));
        agenda_repeats(&a.events[i], text, 40);
        i64 day = a.events[i].day;
        if (agenda_begins(&a.events[i], day)) agenda_day(&a, day, which, 50);
        agenda_due(&a, day * 1440 - 3000, day * 1440 + 3000, seen_due, NULL);
    }
    char *first = agenda_text(&a);
    agenda_take(&b, vlines_of(first, strlen(first)));
    if (b.count > a.count) __builtin_trap();
    for (int i = 0; i < b.count && a.count == b.count; i++)
        if (a.events[i].day != b.events[i].day || a.events[i].remind != b.events[i].remind || strcmp(a.events[i].title, b.events[i].title)) __builtin_trap();
    free(first);
    agenda_free(&a);
    agenda_free(&b);
}

/* An index of words: a saved one that is damaged, and one made of anything. */
static void fuzz_index(const unsigned char *d, size_t n) {
    finder f = {0}, g = {0};
    finder_match hits[8];
    char query[64] = "", says[80];
    if (n < 10) return;
    char *copy = malloc(n + 8);
    memcpy(copy, d, n);
    if (d[0] & 1) { /* (with the sum it should have) */
        u64 h = 14695981039346656037ull;
        for (size_t i = 0; i < n; i++) h = (h ^ d[i]) * 1099511628211ull;
        copy[0] = 'R';
        h = 14695981039346656037ull;
        for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)copy[i]) * 1099511628211ull;
        memcpy(copy + n, &h, 8);
        if (finder_unpack(&f, copy, n + 8) == 0) finder_ask(&f, "a be", "/a", hits, 8);
        finder_tidy(&f);
        finder_free(&f);
    }
    copy[n] = 0;
    memcpy(query, copy + 1, n < 60 ? n - 1 : 60);
    finder_add(&g, "/a/one.txt", 0, 1, 2, copy, n);
    finder_add(&g, "/a", 1, 0, 0, NULL, 0);
    finder_add(&g, "/a/two", 0, 3, 4, copy + n / 2, n - n / 2);
    if (d[1] & 1) finder_remove(&g, d[1] & 2 ? "/a" : "/a/two");
    int before = finder_ask(&g, query, d[1] & 4 ? "/a" : NULL, hits, 8);
    size_t len;
    char *file = finder_pack(&g, &len);
    if (!file || finder_unpack(&f, file, len) != 0) __builtin_trap();
    if (finder_ask(&f, query, d[1] & 4 ? "/a" : NULL, hits, 8) != before) __builtin_trap();
    finder_exact(query);
    finder_says(copy, query, says, sizeof(says));
    finder_is_text(copy, n);
    if (finder_strip(copy, n) > n) __builtin_trap();
    free(file);
    free(copy);
    finder_free(&f);
    finder_free(&g);
}

static void fuzz_vcf(const unsigned char *d, size_t n) {
    people a = {0}, b = {0};
    people_take(&a, vlines_of((const char *)d, n));
    char *first = people_text(&a);
    if (first) {
        people_take(&b, vlines_of(first, strlen(first)));
        if (b.count > a.count) __builtin_trap();
        for (int i = 0; i < b.count && a.count == 1; i++)
            if (strcmp(a.list[i].name, b.list[i].name) && a.count == 1) __builtin_trap();
    }
    free(first);
    people_free(&a);
    people_free(&b);
}

/* What is in a package, as if its signature were right: a tar archive, which is packed here. */
static void fuzz_package(const unsigned char *d, size_t n) {
    char why[200];
    size_t len;
    package_open_t p;
    unsigned char *copy = malloc(n + 1024), *packed;
    memcpy(copy, d, n);
    memset(copy + n, 0, 1024);
    for (size_t at = 0; at + 512 <= n; at += 512) { /* (sums made right, or nothing would get past them) */
        unsigned sum = 0;
        if (memcmp(copy + at + 257, "ustar", 5)) continue;
        for (int i = 0; i < 512; i++) sum += i >= 148 && i < 156 ? ' ' : copy[at + i];
        for (int k = 5; k >= 0; k--, sum >>= 3) copy[at + 148 + k] = (unsigned char)('0' + (sum & 7));
        copy[at + 154] = 0, copy[at + 155] = ' ';
    }
    packed = gzip_compress(copy, n + 1024, 1, &len);
    if (package_unpack(packed, len, &p, why) == 0) {
        for (int i = 0; i < p.count; i++) {
            look(p.files[i].data, p.files[i].len);
            if (strstr(p.files[i].name, "..") == p.files[i].name || p.files[i].name[0] == '/' || strstr(p.files[i].name, "/../")) __builtin_trap();
        }
        package_close(&p);
    }
    free(packed);
    free(copy);
}

/* Certificates: two bytes of length before each. The first is the site's. */
static void fuzz_x509(const unsigned char *d, size_t n) {
    const unsigned char *certs[8];
    size_t lens[8];
    int count = 0;
    for (size_t at = 0; at + 2 <= n && count < 8; count++) {
        size_t len = (size_t)d[at] << 8 | d[at + 1];
        if (len > n - at - 2) len = n - at - 2;
        unsigned char *own = malloc(len); /* (its end is the end of the memory) */
        memcpy(own, d + at + 2, len);
        certs[count] = own;
        lens[count] = len;
        at += 2 + len;
    }
    char who[128], why[160], text[300];
    if (count) {
        x509_check_chain(certs, lens, count, "test.rdx", who, sizeof(who), why);
        x509_describe(certs[0], lens[0], text, sizeof(text));
        for (int i = 0; i < 4 && count > 1; i++) {
            static const int schemes[] = {0x0401, 0x0804, 0x0403, 0x0503};
            x509_check_signature(certs[0], lens[0], schemes[i], d, n < 100 ? n : 100, certs[1], lens[1]);
        }
    }
    for (int i = 0; i < count; i++) free((void *)certs[i]);
}

static int samples_seen;
static int one_sample(void *ctx, const Mp4Sample *s) {
    const Mp4 *m = ctx;
    if (s->track < 0 || s->track >= m->count) __builtin_trap();
    return ++samples_seen > 100000;
}

static void fuzz_mp4(const unsigned char *d, size_t n) {
    Mp4 m;
    memset(&m, 0, sizeof(m));
    samples_seen = 0;
    size_t at = 0;
    for (int boxes = 0; at < n && boxes < 100; boxes++) {
        char type[5];
        i64 size = mp4_box(d + at, n - at, type);
        if (size <= 0) break;
        size_t len = (u64)size > n - at ? n - at : (size_t)size;
        if (!strcmp(type, "moov")) mp4_moov(&m, d + at, len, one_sample, &m);
        else if (!strcmp(type, "moof")) mp4_moof(&m, d + at, len, (i64)at, one_sample, &m);
        at += len;
    }
    for (int i = 0; i < m.count; i++) look(m.tracks[i].config, m.tracks[i].config_len);
    mp4_free(&m);
}

/* First byte 1: a configuration (its length in the second byte) and pictures
   with their length in two bytes in front; else a stream with start codes. */
static void fuzz_h264(const unsigned char *d, size_t n) {
    if (n < 2) return;
    H264 *h = h264_new();
    if (!h) return;
    VideoPicture p;
    int pictures = 0;
    size_t at = 1;
    if (d[0] == 1) {
        size_t len = d[1] < n - 2 ? d[1] : n - 2;
        at = 2 + len;
        if (h264_config(h, d + 2, len) != 0) at = n;
    }
    for (i64 time = 0; at < n && time < 30; time++) {
        size_t len = n - at;
        if (d[0] == 1) {
            if (len < 2) break;
            size_t said = (size_t)d[at] << 8 | d[at + 1];
            at += 2;
            len = said < n - at ? said : n - at;
        }
        unsigned char *own = malloc(len + 1); /* (as big as the player's copy of it) */
        memcpy(own, d + at, len);
        h264_decode(h, own, len, time);
        free(own);
        at += len;
        while (pictures < 60 && h264_picture(h, &p, at >= n)) {
            pictures++;
            for (int y = 0; y < p.height; y++) look(p.y + (i64)y * p.y_stride, (size_t)p.width);
            for (int y = 0; y < p.height / 2; y++) look(p.u + (i64)y * p.uv_stride, (size_t)p.width / 2), look(p.v + (i64)y * p.uv_stride, (size_t)p.width / 2);
        }
    }
    h264_free(h);
}

/* The configuration's length, itself, then frames with their length in two bytes. */
static void fuzz_aac(const unsigned char *d, size_t n) {
    if (n < 1) return;
    size_t len = d[0] < n - 1 ? d[0] : n - 1, at = 1 + len;
    const char *why;
    Aac *a = aac_new(d + 1, len, &why);
    if (!a) return;
    short out[2048];
    for (int frames = 0; at + 2 <= n && frames < 30; frames++) {
        len = (size_t)d[at] << 8 | d[at + 1];
        at += 2;
        if (len > n - at) len = n - at;
        unsigned char *own = malloc(len ? len : 1);
        memcpy(own, d + at, len);
        aac_decode(a, own, len, out);
        free(own);
        look(out, sizeof(out));
        at += len;
    }
    aac_free(a);
}

/* A search pattern (grep, sed), a 0, and what to search. */
static void fuzz_pattern(const unsigned char *d, size_t n) {
    if (n < 2) return;
    char *text = malloc(n + 1);
    memcpy(text, d, n);
    text[n] = 0;
    size_t len = strlen(text + 1);
    const char *error = NULL;
    pattern *p = pattern_new(text + 1, d[0] & 3, &error);
    if (p) {
        const char *in = len + 2 <= n ? text + 2 + len : "aaaaaaaaaab";
        pattern_span spans[PATTERN_GROUPS];
        pattern_find(p, in, strlen(in), 0, spans);
        pattern_free(p);
    }
    free(text);
}

#include "media/audio.h"

/* A sound file: played, gone about in, and played on. */
static void fuzz_sound(const unsigned char *d, size_t n) {
    const char *why;
    unsigned char *own = malloc(n + 1); /* (exactly as long as it is) */
    memcpy(own, d, n);
    Audio *a = audio_open(own, n, &why);
    if (a) {
        float *out = malloc(sizeof(float) * 2 * 700);
        i64 all = 0;
        look(audio_info(a)->title, strlen(audio_info(a)->title));
        for (int i = 0; i < 40; i++) {
            int got = audio_read(a, out, 700);
            if (got < 0 || got > 700) __builtin_trap();
            if (!got) break;
            look(out, sizeof(float) * 2 * (size_t)got);
            all += got;
        }
        for (int i = 0; i < 4; i++) {
            audio_seek(a, i == 3 ? 1ll << 40 : all * i / 3);
            int got = audio_read(a, out, 700);
            if (got < 0 || got > 700) __builtin_trap();
        }
        free(out);
        audio_free(a);
    }
    free(own);
}

/* A PDF file; or, if it does not begin like one, the program of a page that
   has something of everything at hand. */
static void fuzz_pdf(const unsigned char *d, size_t n) {
    static const char AROUND[] = "%PDF-1.7\n1 0 obj<</Type/Catalog/Pages 2 0 R>>endobj 2 0 obj<</Type/Pages/Count 1/Kids[3 0 R]>>endobj "
        "3 0 obj<</Type/Page/Parent 2 0 R/MediaBox[0 0 100 80]/Contents 99 0 R/Resources 4 0 R>>endobj 4 0 obj<</Font<</A 5 0 R/B 6 0 R>>"
        "/Shading<</A<</ShadingType 2/ColorSpace/DeviceRGB/Coords[0 0 90 50]/Function 7 0 R/Extend[true false]>>/B<</ShadingType 3/ColorSpace/DeviceRGB/Coords[20 20 3 50 30 20]/Function 7 0 R>>"
        "/C<</ShadingType 1/ColorSpace/DeviceRGB/Matrix[60 0 0 40 15 13]/Function<</FunctionType 2/Domain[0 1]/N 1>>>>>>"
        "/Pattern<</A 8 0 R/B 9 0 R/C<</PatternType 2/Shading<</ShadingType 2/ColorSpace/DeviceRGB/Coords[0 0 90 50]/Function 7 0 R>>>>>>"
        "/ExtGState<</A<</ca .5/CA .3/BM/Multiply>>/B<</BM/Hue>>/C<</SMask<</S/Luminosity/G 10 0 R>>>>/D<</SMask/None/D[[3 2]1]/LW 5>>>>"
        "/ColorSpace<</A[/Separation/X/DeviceRGB 7 0 R]/B[/Lab<</WhitePoint[.9 1 1]/Range[-99 99 -99 99]>>]/C[/Pattern/DeviceCMYK]/D[/Indexed/DeviceRGB 1<ff000000ff00>]>>"
        "/XObject<</A 10 0 R/B 11 0 R/C 12 0 R>>>>endobj 5 0 obj<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>endobj "
        "6 0 obj<</Type/Font/Subtype/Type3/FontBBox[0 0 750 750]/FontMatrix[.001 0 0 .001 0 0]/CharProcs<</a 13 0 R>>/Encoding<</Differences[97/a]>>/FirstChar 97/LastChar 98/Widths[1000 1000]>>endobj "
        "7 0 obj<</FunctionType 2/Domain[0 1]/N 1/C0[1 0 0]/C1[0 1 1]>>endobj "
        "8 0 obj<</PatternType 1/PaintType 1/BBox[0 0 9 9]/XStep 9/YStep 8/Resources<<>>/Length 32>>stream\n1 0 0 rg 0 0 5 5 re f            \nendstream endobj "
        "9 0 obj<</PatternType 1/PaintType 2/BBox[0 0 9 9]/XStep 7/YStep 8/Matrix[.7 .7 -.7 .7 0 0]/Resources<<>>/Length 32>>stream\n1 1 5 8 re f                    \nendstream endobj "
        "10 0 obj<</Subtype/Form/BBox[0 0 50 60]/Group<</S/Transparency>>/Length 32>>stream\n1 0 0 rg 9 9 60 60 re f         \nendstream endobj "
        "11 0 obj<</Subtype/Image/Width 4/Height 4/BitsPerComponent 2/ColorSpace/DeviceRGB/Length 12>>stream\nabcdefghijkl\nendstream endobj "
        "12 0 obj<</Subtype/Image/Width 8/Height 4/ImageMask true/Length 4>>stream\nabcd\nendstream endobj "
        "13 0 obj<</Length 24>>stream\n9 0 d0 0 0 700 700 re f  \nendstream endobj trailer<</Root 1 0 R>> 99 0 obj<<>>stream\n";
    static unsigned px[80 * 70];
    size_t around = n > 1 && d[0] == '%' ? 0 : sizeof(AROUND) - 1;
    unsigned char *own = malloc(around + n + 1);
    int why;
    memcpy(own, AROUND, around);
    memcpy(own + around, d, n);
    Pdf *p = pdf_open(own, around + n, NULL, &why);
    if (p && why == PDF_LOCKED) why = pdf_unlock(p, "secret");
    if (p && why == PDF_FINE) {
        PdfHeading *h;
        int k = pdf_contents(p, &h);
        for (int i = 0; i < k; i++) look(h[i].title, strlen(h[i].title));
        pdf_contents_free(h, k);
        char *s = pdf_about(p, "Title");
        if (s) look(s, strlen(s));
        free(s);
        for (int i = 0; i < pdf_pages(p) && i < 2; i++) {
            canvas c = {px, 80, 70, 80};
            char name[8];
            PdfText t;
            PdfLink *l;
            pdf_draw(p, i, 0.7, 1, 2, &c);
            look(px, sizeof(px));
            pdf_text(p, i, &t);
            s = pdf_text_copy(&t, 0, t.count);
            if (s) look(s, strlen(s));
            free(s), free(t.letters);
            k = pdf_links(p, i, &l);
            pdf_links_free(l, k);
            pdf_page_name(p, i, name, sizeof(name));
            look(name, strlen(name));
        }
    }
    pdf_close(p);
}

#include "../../user/terminal/screen.c"

/* A terminal: how many columns and rows, then what programs send to it. */
static void fuzz_screen(const unsigned char *d, size_t n) {
    if (n < 2) return;
    Screen *s = malloc(sizeof(Screen));
    screen_init(s, d[0] % 60 + 2, d[1] % 20 + 1);
    for (size_t i = 2; i < n; i++) {
        if (d[i] == 0xFF && i + 2 < n) {
            screen_resize(s, d[i + 1] % 60 + 2, d[i + 2] % 20 + 1);
            i += 2;
        } else screen_put(s, (const char *)d + i, 1);
        s->answer_len = 0;
        if (i % 8 && i + 1 < n) continue;
        int bad = s->cx < 0 || s->cx > s->cols || s->cy < 0 || s->cy >= s->rows || s->top > s->bottom || s->bottom >= s->rows;
        for (i64 at = screen_line(s); at < end_line(s); at++) { /* both halves of each wide character are there */
            const Row *row = line_at(s, at);
            bad |= row->len != s->cols;
            for (int c = 0; c < row->len; c++) {
                int wide = row->cells[c].ch > HALF && utf8_cells(row->cells[c].ch) == 2;
                bad |= wide != (c + 1 < row->len && row->cells[c + 1].ch == HALF);
                bad |= c == 0 && row->cells[c].ch == HALF;
            }
        }
        if (bad) __builtin_trap();
    }
    for (i64 at = first_line(s); at < end_line(s); at++) look(line_at(s, at)->cells, sizeof(Cell) * (size_t)line_at(s, at)->len);
    screen_free(s);
    free(s);
}

void host_ready(void);
void _start(char *line) { (void)line; } /* (hostsys.c has a start for whole programs, not used here) */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    static int ready;
    if (!ready) {
        host_ready();
        ready = 1;
    }
    guard_try(data, size);
    TARGET(data, size);
    guard_done();
    (void)fuzz_image, (void)fuzz_inflate, (void)fuzz_brotli, (void)fuzz_x509, (void)fuzz_mp4, (void)fuzz_h264, (void)fuzz_aac, (void)fuzz_pattern, (void)fuzz_package, (void)fuzz_screen, (void)fuzz_sound, (void)fuzz_pdf;
    return 0;
}
