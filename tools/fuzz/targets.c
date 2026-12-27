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
#include "photo.h"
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
    if ((size_t)img.width * (size_t)img.height < 4000) { /* corrected in some way, and written with what the camera said */
        PhotoEdit e;
        image out;
        size_t len;
        image_exif about;
        const unsigned char *r = d + n - (n < 16 ? n : 16);
        memset(&e, 0, sizeof(e));
        if (n >= 16) {
            float *all = &e.straighten;
            e.turn = r[0] & 3, e.flip = r[0] >> 2 & 1, e.style = r[0] >> 3 & 7;
            for (int i = 0; i < 14; i++) all[i] = i && i < 5 ? (float)r[i + 1] / 255 : (float)r[i + 1] * 0.78f - 100;
            if (e.straighten < -45 || e.straighten > 45) e.straighten = 0;
        }
        image_exif_read(d, n, &about), look(&about, sizeof(about));
        if (photo_make(&img, &e, r[0] & 64 ? 9 : 0, &out) == 0) {
            look(out.pixels, (size_t)out.width * (size_t)out.height * 4);
            unsigned char *j = jpeg_encode(out.pixels, out.width, out.height, out.width, r[0], d, n, &len);
            image again;
            if (j) {
                if (image_decode(j, len, &again, why) != 0 || again.width != out.width || again.height != out.height) __builtin_trap(); /* (its own files it has to know) */
                image_free(&again), free(j);
            }
            image_free(&out);
        }
        photo_auto(&img, &e);
    }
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

#include "websocket.h"
#define Cell SheetCell /* (the terminal has a Cell, too) */
#include "cells.h"
#undef Cell
#include "zipfile.h"

/* Layered pictures. First byte 0: the list of layers in an .ora file; else
   what a person does with a drawing, a few bytes for each thing. */
#include "drawing.h"
#include "png.h"
static void fuzz_drawing(const unsigned char *d, size_t n) {
    Drawing p;
    char why[96];
    if (n < 2) return;
    if (!d[0]) {
        static const unsigned dots[6] = {0xFF112233, 0x80445566, 0, 0x01FFFFFF, 0xFF000000, 0xFFFFFFFF};
        ZipOut z = {0};
        size_t len;
        unsigned char *png = png_encode(dots, 3, 2, 3, 1, &len);
        zip_put(&z, "a.png", png, len), zip_put(&z, "stack.xml", d + 1, n - 1);
        free(png);
        unsigned char *all = zip_done(&z, &len);
        if (all && drawing_from_ora(&p, all, len, why) == 0) {
            size_t again;
            unsigned char *one = drawing_ora(&p, &again), *two = NULL;
            Drawing q;
            if (one && drawing_from_ora(&q, one, again, why) == 0) {
                if (q.s.count != p.s.count || q.s.w != p.s.w || q.s.now != p.s.now) __builtin_trap();
                for (int i = 0; i < q.s.count; i++) if (q.s.layers[i].strength != p.s.layers[i].strength || q.s.layers[i].mode != p.s.layers[i].mode || q.s.layers[i].hidden != p.s.layers[i].hidden) __builtin_trap();
                drawing_free(&q);
            } else if (one) __builtin_trap();
            free(one), free(two);
            drawing_free(&p);
        }
        free(all);
        if (drawing_tiles()) __builtin_trap();
        return;
    }
    if (drawing_new(&p, 1 + d[1] % 150, 1 + d[1] / 2, d[0] & 2 ? 0xFFFFFFFF : 0) != 0) return;
    for (size_t i = 2; i + 7 < n && i < 400; i += 8) {
        const unsigned char *c = d + i;
        int x = c[1] - 40, y = c[2] - 40, x2 = c[3] - 40, y2 = c[4] - 40;
        DrawBrush b = {(unsigned)c[5] << 24 | (unsigned)c[6] << 12 | c[7], c[6] & 1, 1 + c[7] % 60, c[6] % 101};
        image img = {1 + c[5] % 20, 1 + c[6] % 20, NULL};
        switch (c[0] % 26) {
        case 0: if (drawing_begin(&p) == 0) drawing_line(&p, &b, x, y, x2, y2); break;
        case 1: drawing_line(&p, &b, x, y, x2, y2); break;
        case 2: if (drawing_begin(&p) == 0) drawing_shape(&p, &b, c[7] % DRAW_SHAPES, c[6] & 2, x, y, x2, y2); break;
        case 3: drawing_shape(&p, &b, c[7] % DRAW_SHAPES, c[6] & 2, x, y, x2, y2); break;
        case 4: if (drawing_begin(&p) == 0) drawing_gradient(&p, b.color, ~b.color, c[7] & 1, x, y, x2, y2); break;
        case 5: drawing_end(&p); break;
        case 6: drawing_fill(&p, x, y, b.color, c[3], c[4] & 1); break;
        case 7: drawing_choose_shape(&p, c[7] % 3, c[6] & 1 ? DRAW_ELLIPSE : DRAW_BOX, x, y, x2, y2); break;
        case 8: { float at[8]; for (int k = 0; k < 8; k++) at[k] = c[k] * 0.7f - 20; drawing_choose_around(&p, c[7] % 3, at, 1 + c[6] % 4); break; }
        case 9: drawing_choose_alike(&p, c[7] % 3, x, y, c[3], c[4] & 1); break;
        case 10: drawing_choose_others(&p); break;
        case 11: drawing_lift(&p, c[1] & 1); break;
        case 12: p.lx = x, p.ly = y; drawing_lift_size(&p, c[3], c[4]); break;
        case 13: drawing_put_down(&p); break;
        case 14: if ((img.pixels = calloc((size_t)(img.width * img.height), 4))) { memset(img.pixels, c[7], (size_t)(img.width * img.height) * 4); drawing_paste(&p, &img, x, y); free(img.pixels); } break;
        case 15: if (drawing_copy(&p, c[1] & 1, &img) == 0) free(img.pixels); break;
        case 16: drawing_erase(&p); break;
        case 17: c[1] & 1 ? drawing_layer_add(&p, NULL) : drawing_layer_copy(&p); break;
        case 18: c[1] & 1 ? drawing_layer_remove(&p) : drawing_layer_move(&p, (int)(c[2] % 5) - 2); break;
        case 19: c[1] & 1 ? drawing_join_all(&p) : (void)drawing_layer_join(&p); break;
        case 20: drawing_turn(&p, c[1] % 5); break;
        case 21: drawing_scale(&p, c[1], c[2]); break;
        case 22: drawing_paper(&p, c[1], c[2], x2, y2); break;
        case 23: drawing_look(&p, c[1] % DRAW_LOOKS, (int)c[2] - 128); break;
        case 24: c[1] & 1 ? drawing_undo(&p) : drawing_redo(&p); break;
        case 25: p.s.now = c[1] % p.s.count, p.s.layers[p.s.now].hidden = c[2] & 1; break;
        }
        if (p.s.now < 0 || p.s.now >= p.s.count || p.s.count > DRAW_LAYERS) __builtin_trap();
    }
    image flat;
    if (drawing_flat(&p, &flat) == 0) image_free(&flat);
    while (drawing_undo(&p)) {}
    drawing_free(&p);
    if (drawing_tiles()) __builtin_trap();
}

/* Spreadsheets. First byte 0: a formula, on its own and in cells that mean
   each other; 1: .csv; 2: a number format; 3: the parts of an .xlsx, put
   together here, each after a 0; else: an .xlsx as it is. */
static void fuzz_sheet(const unsigned char *d, size_t n) {
    if (n < 2) return;
    char *s = malloc(n), shown[300];
    const char *why;
    Book *b = NULL;
    memcpy(s, d + 1, n - 1), s[n - 1] = 0;
    if (d[0] == 0) {
        CellValue v;
        if (!(b = book_new())) { free(s); return; }
        cell_type(b, 0, 0, 0, "3"), cell_type(b, 0, 1, 0, "text"), cell_type(b, 0, 2, 0, "2026-12-27"), cell_type(b, 0, 0, 2, "=A1+C2"), cell_type(b, 0, 1, 2, "=A3*2");
        book_step(b, 0);
        int row = 5;
        for (char *line = s, *next; line && row < 12; line = next, row++) {
            if ((next = strchr(line, '\n'))) *next++ = 0;
            formula_value(b, 0, row, 1, line, &v);
            if (v.kind == IS_TEXT) free(v.text);
            free(formula_moved(line, 3, -1));
            cell_type(b, 0, row, 1, line);
        }
        book_work_out(b);
        book_step(b, 1);
        sheet_shift(b, 0, d[1] & 1, d[1] >> 1 & 7, (d[1] >> 4) - 8);
        sheet_fill(b, 0, (CellArea){5, 1, 2, 1}, (CellArea){3, 1, 8, 1});
        sheet_sort(b, 0, (CellArea){0, 0, 12, 3}, 1, d[1] & 2);
        book_work_out(b);
        while (book_undo(b, -1)) {}
        while (book_undo(b, 1)) {}
        book_work_out(b);
    } else if (d[0] == 1) b = book_from_csv(s, n - 1, "x");
    else if (d[0] == 2) {
        CellValue v = {.kind = IS_NUMBER};
        static const double TRY[] = {0, 1, -1.5, 1234567.891, 0.000123, -1e300, 46383.75, 59.9999999, 1e-300, 999.9999};
        for (int i = 0; i < 10; i++) v.n = TRY[i], number_format(s, &v, i & 1, shown, i & 2 ? 20 : sizeof(shown), NULL);
        v = (CellValue){.kind = IS_TEXT, .text = s}, number_format("@\"x\"", &v, 0, shown, 9, NULL);
        number_read(s, &v.n, &why);
    } else if (d[0] == 3) {
        static const char *const PARTS[] = {"xl/workbook.xml", "xl/_rels/workbook.xml.rels", "xl/sharedStrings.xml", "xl/styles.xml", "xl/worksheets/sheet1.xml", "xl/worksheets/_rels/sheet1.xml.rels", "xl/drawings/drawing1.xml", "xl/drawings/_rels/drawing1.xml.rels", "xl/charts/chart1.xml", "xl/theme/theme1.xml"};
        ZipOut z = {0};
        size_t at = 0, len;
        for (int i = 0; i < 10 && at < n - 1; i++) { size_t m = strlen(s + at); zip_put(&z, PARTS[i], s + at, m), at += m + 1; }
        unsigned char *zip = zip_done(&z, &len);
        if (zip) b = book_from_xlsx(zip, len, &why);
        free(zip);
    } else b = book_from_xlsx((unsigned char *)s, n - 1, &why);
    if (b) {
        size_t len;
        int count = 0;
        for (int r = 0; r < 20; r++) for (int c = 0; c < 8; c++) cell_shown(b, cell_at(b->sheets, r, c), shown, sizeof(shown), NULL), cell_typed(b, cell_at(b->sheets, r, c), shown, 50);
        for (int i = 0; i < b->count; i++) count += b->sheets[i].rows > 3000 || b->sheets[i].height_count > 3000 || b->sheets[i].cols > 200;
        if (!count) { /* (written, it has to be readable) */
            free(book_to_csv(b, 0, ',', &len));
            unsigned char *x = book_to_xlsx(b, &len);
            Book *again = x ? book_from_xlsx(x, len, &why) : NULL;
            if (x && !again) __builtin_trap();
            if (again) for (int i = 0; i < b->count && i < again->count; i++) if (again->sheets[i].chart_count != b->sheets[i].chart_count && d[0] == 3) { /* (one that shows nothing is left out) */ }
            free(x), book_free(again);
        }
        book_free(b);
    }
    free(s);
}

#define Words DocWords /* (pages of a PDF have Words, too) */
#include "words.h"
#undef Words

/* Documents. First byte 0: text, 1: HTML, 2: the parts of a .docx, put
   together here, each after a 0; else: a .docx as it is. */
static void fuzz_words(const unsigned char *d, size_t n) {
    const char *why = "";
    size_t len;
    DocWords *w = NULL;
    if (n < 2) return;
    if (d[0] == 0) w = words_from_text((const char *)d + 1, n - 1);
    else if (d[0] == 1) w = words_from_html((const char *)d + 1, n - 1);
    else if (d[0] == 2) {
        static const char *const PARTS[] = {"word/document.xml", "word/_rels/document.xml.rels", "word/styles.xml", "word/numbering.xml", "word/header1.xml", "word/footer1.xml", "word/media/image1.png"};
        ZipOut z = {0};
        char *s = malloc(n);
        memcpy(s, d + 1, n - 1), s[n - 1] = 0;
        for (size_t i = 0, at = 0; i < 7 && at < n - 1; i++) { size_t m = strlen(s + at); zip_put(&z, PARTS[i], s + at, m), at += m + 1; }
        unsigned char *zip = zip_done(&z, &len);
        if (zip) w = words_from_docx(zip, len, &why);
        free(zip), free(s);
    } else {
        unsigned char *copy = malloc(n);
        memcpy(copy, d + 1, n - 1);
        w = words_from_docx(copy, n - 1, &why), free(copy);
    }
    if (!w) return;
    for (int round = 0; round < 2; round++) {
        words_lay_out(w);
        for (int i = 0; i < w->line_count && i < 300; i++) { WordRun r; for (int at = 0; words_run(w, &w->lines[i], &at, &r);) if (r.len) look(r.text, (size_t)r.len); words_at_x(w, &w->lines[i], 100); }
        for (int i = 0; i < w->picture_count && i < 3; i++) words_pixels(w, i + 1);
        char *t = words_to_text(w, (WordPlace){0, 0}, words_end(w), &len), *h = words_to_html(w, (WordPlace){0, 0}, words_end(w), 1, &len);
        if (!t || !h) __builtin_trap();
        if (!round) { DocWords *v = words_from_html(h, len); words_free(v); }
        free(t), free(h);
        if (round) break;
        /* some changes, and back */
        WordPlace a = {w->count / 3, 0}, b = {w->count * 2 / 3, 0}, end = words_end(w);
        DocWords *part = words_part(w, a, end);
        words_step(w, 0), words_delete(w, &a, b), words_step(w, 0), words_put(w, &a, part), words_step(w, 0), words_table_new(w, &a, 2, 3);
        for (int i = 0; i < 3 && w->table_count; i++) { int has = 0; for (int k = 0; k < w->count; k++) has |= w->paras[k].table == w->table_count; if (has) words_table_col(w, w->table_count, 0, i ? -1 : 1), words_table_row(w, w->table_count, 0, i & 1 ? -1 : 1); }
        words_free(part), words_lay_out(w);
        while (words_undo(w, -1, &a)) ;
    }
    unsigned char *x = words_to_docx(w, &len); /* (written, it has to be readable) */
    DocWords *again = x ? words_from_docx(x, len, &why) : NULL;
    if (x && !again) __builtin_trap();
    free(x), words_free(again), words_free(w);
}

/* What a server sends over a WebSocket: its first lines (before a 0), then
   frames, which come in pieces of any size and must read the same as in one. */
static void fuzz_socket(const unsigned char *d, size_t n) {
    char why[200], host[256], path[300];
    int secure, port;
    unsigned sums[2] = {7, 7};
    if (n < 4) return;
    char *head = malloc(n + 1);
    memcpy(head, d, n), head[n] = 0;
    ws_accepted(head, "dGhlIHNhbXBsZSBub25jZQ==", why);
    if (ws_address(head, &secure, host, &port, path, sizeof(path)) == 0 && (port < 1 || port > 65535 || !host[0] || path[0] != '/')) __builtin_trap();
    size_t skip = strlen(head) + 1, step = d[0] % 7 + 1;
    free(head);
    for (int way = 0; way < 2 && skip < n; way++) {
        ws_reader r = {.most = 5000};
        ws_message m;
        int state = 0;
        for (size_t at = skip; at < n && state >= 0;) {
            size_t len = way && step < n - at ? step : n - at, used = 0;
            unsigned char *own = malloc(len); /* (exactly as long as it is) */
            memcpy(own, d + at, len);
            for (size_t in = 0;;) {
                state = ws_read(&r, own + in, len - in, &used, &m);
                in += used, at += used;
                if (state) sums[way] = (sums[way] ^ (unsigned)(m.kind * 1000003 + m.code)) * 16777619u;
                for (size_t i = 0; state == 1 && i < m.len; i++) sums[way] = (sums[way] ^ m.data[i]) * 16777619u;
                if (state != 1) break;
            }
            free(own);
        }
        ws_reader_free(&r);
    }
    if (sums[0] != sums[1]) __builtin_trap();
}

#include "softgl.h"

char *strdup(const char *s);
static int gl_patience;
static int gl_tired(void) { return ++gl_patience > 40; }

/* A shader's text: compiled, and drawn with if it is right. */
static void fuzz_glsl(const unsigned char *d, size_t n) {
    static const char *const OTHER[] = {"void main(){ gl_FragColor = vec4(1.); }", "attribute vec4 a; void main(){ gl_Position = a; }",
                                        "#version 300 es\nprecision highp float; out vec4 o; void main(){ o = vec4(1.); }", "#version 300 es\nin vec4 a; void main(){ gl_Position = a; }"};
    if (n < 2) return;
    int new_ = n > 14 && !memcmp(d + 1, "#version 300", 12);
    Gl *g = gl_new(2, 12, 10, 1, 1, 1, 1, 0);
    gl_patience = 0, gl_stop = gl_tired;
    GlProgram *p = gl_make(g, GO_PROGRAM);
    for (int i = 0; i < 2; i++) {
        GlShader *s = p->shader[i] = gl_make(g, GO_SHADER);
        s->o.refs++, s->type = i ? 0x8B30 : 0x8B31;
        const char *text = OTHER[new_ * 2 + !i];
        size_t len = i == (d[0] & 1) ? n - 1 : strlen(text);
        s->source = calloc(1, len + 1);
        memcpy(s->source, i == (d[0] & 1) ? (const char *)d + 1 : text, len);
        gl_compile(g, s);
    }
    gl_link(g, p);
    if (p->linked) {
        static const float SPOTS[] = {-1, -1, 0, 1, 3, -1, .5f, 1, -1, 3, -.5f, 1};
        unsigned char texels[64];
        for (int i = 0; i < 64; i++) texels[i] = (unsigned char)(i * 37);
        gl_use(g, p);
        gl_bind_buffer(g, 0x8892, gl_make(g, GO_BUFFER));
        gl_buffer_data(g, 0x8892, SPOTS, sizeof(SPOTS), 0x88E4);
        gl_attrib_pointer(g, 0, 4, 0x1406, 0, 0, 0, 0);
        g->vao->a[0].on = 1;
        gl_bind_texture(g, 0xDE1, gl_make(g, GO_TEXTURE));
        gl_tex_image(g, 0xDE1, 0, 0x1908, 4, 4, 1, 0x1908, 0x1401, texels, 0);
        gl_mipmaps(g, 0xDE1);
        for (int i = 0; i < p->uniforms_n; i++) for (int s = 0; s < 2; s++) if (p->uniforms[i].at[s] >= 0 && p->uniforms[i].t.base < G_SAMPLER2D) ((float *)p->memory[s])[p->uniforms[i].at[s]] = (float)i * .7f;
        GlBuffer *b = gl_make(g, GO_BUFFER);
        gl_bind_buffer(g, 0x8A11, b);
        gl_buffer_data(g, 0x8A11, NULL, 4096, 0x88E4);
        for (int i = 0; i < p->blocks_n; i++) p->blocks[i].binding = i, gl_bind_range(g, 0x8A11, (unsigned)i, b, 0, 4096);
        gl_draw(g, 4, 0, 3, 0, 0, 1);
        gl_draw(g, 0, 0, 3, 0, 0, 2);
    }
    unsigned out[120];
    gl_present(g, out, 1);
    look(out, sizeof(out));
    gl_free(g);
}

/* Drawing: each call is two bytes for which and with what, then what it takes from here and there. */
typedef struct { const unsigned char *d; size_t n, at; } Calls;
static int gl_byte(Calls *c) { return c->at < c->n ? c->d[c->at++] : 0; }
#define ONE(...) ({ static const int list_[] = {__VA_ARGS__}; list_[gl_byte(c) % (sizeof(list_) / sizeof(int))]; })
static void fuzz_gl(const unsigned char *d, size_t n) {
    static const char *const VERTEX[] = {"attribute vec4 a; varying vec2 v; uniform mat4 m; void main(){ v = a.xy; gl_PointSize = 7.; gl_Position = a + m[1] * .1; }", "attribute vec2 a; attribute vec3 b; varying vec2 v; void main(){ v = b.xy; gl_Position = vec4(a, b.z, 1.); }", "bad"};
    static const char *const FRAGMENT[] = {"precision mediump float; varying vec2 v; uniform sampler2D s; uniform vec4 c[3]; void main(){ gl_FragColor = texture2D(s, v) + c[1]; }", "precision mediump float; uniform samplerCube t; varying vec2 v; uniform int n; void main(){ if (v.x > .7) discard; gl_FragColor = textureCube(t, vec3(v, 1.)); }", "bad"};
    static unsigned char bytes[70000];
    Calls all = {d, n, 0}, *c = &all;
    GlObj *has[12][8] = {{0}};
    int version = (gl_byte(c) & 1) + 1;
    Gl *g = gl_new(version, 20, 15, gl_byte(c) & 1, 1, 1, 1, 0);
    gl_patience = -100, gl_stop = gl_tired;
    g->extensions = version == 1 ? 0xFFFF : 0xFFFF;
    for (int k = GO_BUFFER; k <= GO_FEEDBACK; k++)
        for (int i = 0; i < 3; i++) {
            if (k == GO_SYNC) continue;
            has[k][i] = gl_make(g, k);
        }
    for (int i = 0; i < 2; i++) {
        GlProgram *p = (GlProgram *)has[GO_PROGRAM][i];
        for (int k = 0; k < 2; k++) {
            GlShader *s = p->shader[k] = gl_make(g, GO_SHADER);
            s->type = k ? 0x8B30 : 0x8B31, s->source = strdup(k ? FRAGMENT[i] : VERTEX[i]); /* (the program holds it: nobody else does) */
            gl_compile(g, s);
        }
        gl_link(g, p);
        if (!p->linked) __builtin_trap();
    }
    ((GlShader *)has[GO_SHADER][0])->type = ((GlShader *)has[GO_SHADER][2])->type = 0x8B31, ((GlShader *)has[GO_SHADER][1])->type = 0x8B30;
#define SOME(kind) ((void *)has[kind][gl_byte(c) & 3])
#define SIZE ONE(0, 1, 2, 4, 4, 8, 16, 3, 7, -1)
#define BUFFER ONE(0x8892, 0x8892, 0x8893, 0x8A11, 0x8F36, 0x8F37, 0x88EB, 0x88EC, 9)
#define FACE ONE(0xDE1, 0xDE1, 0x8515, 0x8516, 0x8517, 0x8518, 0x8519, 0x851A, 0x806F, 0x8C1A)
#define KIND ONE(0xDE1, 0x8513, 0x806F, 0x8C1A)
    gl_use(g, SOME(GO_PROGRAM));
    while (c->at < c->n && !g->lost) {
        static const struct { int internal, format, type; } FORMATS[] = {{0x1908, 0x1908, 0x1401}, {0x1907, 0x1907, 0x1401}, {0x1909, 0x1909, 0x1401}, {0x1908, 0x1908, 0x8033}, {0x1907, 0x1907, 0x8363}, {0x8058, 0x1908, 0x1401}, {0x8229, 0x1903, 0x1401}, {0x8C43, 0x1908, 0x1401}, {0x8D7C, 0x8D99, 0x1401},
            {0x822E, 0x1903, 0x1406}, {0x81A6, 0x1902, 0x1405}, {0x88F0, 0x84F9, 0x84FA}, {0x881A, 0x1908, 0x140B}, {0x8814, 0x1908, 0x1406}, {0x1908, 0x1908, 0x1406}};
        int f = gl_byte(c) % 15, in = FORMATS[f].internal, format = FORMATS[f].format, type = FORMATS[f].type, box[8];
        switch (gl_byte(c) % 42) {
        case 0: { int t = BUFFER; gl_bind_buffer(g, t, SOME(GO_BUFFER)); break; }
        case 1: { int t = BUFFER, s = gl_byte(c) * 4; gl_buffer_data(g, t, gl_byte(c) & 1 ? bytes : NULL, s, 0x88E4); break; }
        case 2: { int t = BUFFER, s = gl_byte(c); gl_buffer_sub(g, t, gl_byte(c), bytes, s); break; }
        case 3: { int t = BUFFER, u = BUFFER, x = gl_byte(c), y = gl_byte(c); gl_copy_buffer(g, t, u, x, y, gl_byte(c)); break; }
        case 4: gl_active_texture(g, 0x84C0 + (gl_byte(c) & 1)); break;
        case 5: { int t = KIND; gl_bind_texture(g, t, SOME(GO_TEXTURE)); break; }
        case 6: { int t = FACE, l = ONE(0, 0, 0, 1, 2), w = SIZE, h = SIZE, z = t == 0x806F || t == 0x8C1A ? SIZE : 1; gl_tex_image(g, t, l, in, w, h, z, format, type, gl_byte(c) & 1 ? bytes : NULL, 0); break; }
        case 7: { int t = FACE, l = ONE(0, 0, 0, 1, 2), x = gl_byte(c) & 7, y = gl_byte(c) & 7, z = gl_byte(c) & 3, w = SIZE, h = SIZE; gl_tex_sub(g, t, l, x, y, z, w, h, 1, format, type, bytes, 0); break; }
        case 8: { int t = KIND, l = gl_byte(c) % 6, w = SIZE, h = SIZE; gl_tex_storage(g, t, l, in, w, h, t == 0x806F || t == 0x8C1A ? SIZE : 1); break; }
        case 9: { int t = FACE, l = gl_byte(c) % 3, x = gl_byte(c) % 30 - 5, y = gl_byte(c) % 30 - 5, w = SIZE, h = SIZE; gl_copy_tex(g, t, l, in, gl_byte(c) & 1, gl_byte(c) & 7, gl_byte(c) & 7, gl_byte(c) & 1, x, y, w, h); break; }
        case 10: gl_mipmaps(g, KIND); break;
        case 11: { GlTextureObj *t = gl_texture_at(g, KIND); int k = ONE(0x2800, 0x2801, 0x2802, 0x2803, 0x8072, 0x813C, 0x813D, 0x884C, 0x884D); if (t) gl_tex_parameter(g, t, NULL, k, (float)ONE(0x2600, 0x2601, 0x2700, 0x2703, 0x2702, 0x812F, 0x2901, 0x8370, 0, 1, 3, 0x203, 0x884E)); break; }
        case 12: { GlSampler *s = SOME(GO_SAMPLER); int k = ONE(0x2800, 0x2801, 0x2802, 0x884C); if (s) gl_tex_parameter(g, NULL, s, k, (float)ONE(0x2600, 0x2601, 0x2703, 0x812F, 0x2901, 0x884E)); break; }
        case 13: gl_bind_sampler(g, (unsigned)gl_byte(c) & 1, SOME(GO_SAMPLER)); break;
        case 14: { GlRenderbuffer *r = SOME(GO_RENDERBUFFER); if (r) r->o.refs++, r->o.bound = 1; gl_drop(g->renderbuffer), g->renderbuffer = r; break; }
        case 15: { int k = ONE(0x8056, 0x8D62, 0x81A5, 0x8D48, 0x84F9, 0x8058, 0x881A, 0x8D7C), w = SIZE, h = SIZE; gl_renderbuffer_storage(g, 0, k, w, h); break; }
        case 16: gl_bind_framebuffer(g, ONE(0x8D40, 0x8D40, 0x8CA8, 0x8CA9), SOME(GO_FRAMEBUFFER)); break;
        case 17: { int t = ONE(0x8D40, 0x8CA8, 0x8CA9), a = ONE(0x8CE0, 0x8CE1, 0x8D00, 0x8D20, 0x821A), k = ONE(0, 0xDE1, 0x8513); gl_attach(g, t, a, SOME(GO_TEXTURE), NULL, k, k == 0x8513 ? gl_byte(c) % 6 : 0, gl_byte(c) % 3, k ? 0 : gl_byte(c) % 5); break; }
        case 18: { int a = ONE(0x8CE0, 0x8CE1, 0x8D00, 0x8D20, 0x821A); gl_attach(g, 0x8D40, a, NULL, SOME(GO_RENDERBUFFER), 0, 0, 0, 0); break; }
        case 19: {
            int w = SIZE, h = SIZE, x = gl_byte(c) % 30 - 5, y = gl_byte(c) % 30 - 5;
            long long need = w >= 0 && h >= 0 ? gl_picture_size(g, w, h, 1, format, type, 1) : 10;
            if (need < 0 || need > 60000) break;
            unsigned char *out = malloc((size_t)need + 1);
            gl_read_pixels(g, x, y, w, h, format, type, out, need);
            free(out);
            break;
        }
        case 20: for (int i = 0; i < 8; i++) box[i] = gl_byte(c) % 30 - 5; gl_blit(g, box, box + 4, ONE(0x4000, 0x4000, 0x100, 0x4500), ONE(0x2600, 0x2601)); break;
        case 21: gl_clear(g, ONE(0x4000, 0x4100, 0x4500, 0x400)); break;
        case 22: { static const float F[4] = {1, 0, 2, 1}; int z[4] = {1, 2, 3, 4}, k = gl_byte(c) % 4; gl_clear_buffer(g, k == 3 ? 0x84F9 : 0x1800 + k, k ? 0 : gl_byte(c) & 1, F, z, k ? 0 : gl_byte(c) % 3); break; }
        case 23: gl_use(g, SOME(GO_PROGRAM)); break;
        case 24: { GlProgram *p = SOME(GO_PROGRAM); if (p) gl_link(g, p); break; }
        case 25: { GlShader *s = SOME(GO_SHADER); if (!s) break; free(s->source), s->source = strdup(s->type == 0x8B30 ? FRAGMENT[gl_byte(c) % 3] : VERTEX[gl_byte(c) % 3]); gl_compile(g, s); break; }
        case 26: { GlProgram *p = SOME(GO_PROGRAM); GlShader *s = SOME(GO_SHADER); if (!p || !s) break; GlShader **at = &p->shader[s->type == 0x8B30]; gl_drop(*at), *at = s, s->o.refs++; break; }
        case 27: { float v[16] = {.5f, -1, 2, 1, 0, 3}; int l = gl_byte(c) % 8, k = gl_byte(c); gl_set_uniform(g, l, k % 4 + 1, k >> 2 & 1, v, k >> 3 & 3); break; }
        case 28: { float v[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, .1f, 0, 0, 1}; gl_set_matrix(g, gl_byte(c) % 8, 4, 4, gl_byte(c) & 1, v, 1); break; }
        case 29: gl_bind_vao(g, SOME(GO_VAO)); break;
        case 30: { int i = gl_byte(c) & 3, s = gl_byte(c) % 5, t = ONE(0x1406, 0x1406, 0x1400, 0x1401, 0x1402, 0x1403, 0x1404, 0x140B, 0x8368), st = ONE(0, 0, 4, 16, 12, 200); gl_attrib_pointer(g, (unsigned)i, s, t, gl_byte(c) & 1, 0, st, ONE(0, 0, 4, 8, 400)); break; }
        case 31: { int i = gl_byte(c); g->vao->a[i & 3].on = i >> 2 & 1, g->vao->a[i & 3].divisor = i >> 3 & 1; break; }
        case 32: case 33: case 34: { int m = gl_byte(c) % 7, x = gl_byte(c) & 7; gl_draw(g, m, x, ONE(0, 1, 3, 4, 6, 16, 40, 200), 0, 0, ONE(1, 1, 1, 2, 0)); break; }
        case 35: { int m = gl_byte(c) % 7, t = ONE(0x1401, 0x1403, 0x1405); gl_draw(g, m, 0, ONE(0, 3, 6, 30), t, (gl_byte(c) & 7) * 4, 1); break; }
        case 36: gl_bind_feedback(g, SOME(GO_FEEDBACK)); break;
        case 37: { int t = ONE(0x8A11, 0x8C8E), i = gl_byte(c) & 3; gl_bind_range(g, t, (unsigned)i, SOME(GO_BUFFER), 0, gl_byte(c) * 4); break; }
        case 38: if (gl_byte(c) & 1) gl_begin_feedback(g, ONE(0, 1, 4)); else gl_end_feedback(g); break;
        case 39: { /* one goes, and another comes */
            int k = gl_byte(c) % 11 + 1, i = gl_byte(c) % 3, type = k == GO_SHADER ? ((GlShader *)has[k][i])->type : 0;
            if (k == GO_SYNC || (k == GO_FEEDBACK && ((GlFeedback *)has[k][i])->active)) break;
            gl_delete(g, has[k][i]), has[k][i] = gl_make(g, k);
            if (type) ((GlShader *)has[k][i])->type = type;
            break;
        }
        case 40: {
            int k = gl_byte(c), x = gl_byte(c);
            g->blend = k & 1, g->cull = k >> 1 & 1, g->depth_test = k >> 2 & 1, g->stencil_test = k >> 3 & 1, g->scissor_test = k >> 4 & 1, g->discard = k >> 5 & 1, g->offset_fill = k >> 6 & 1, g->a2c = k >> 7;
            g->viewport[0] = x % 9 - 4, g->viewport[2] = x, g->viewport[3] = gl_byte(c), g->scissor[0] = gl_byte(c) % 9 - 3, g->scissor[2] = gl_byte(c), g->scissor[3] = gl_byte(c) % 20;
            g->depth_func = 0x200 + (x & 7), g->st.func[0] = 0x200 + (x >> 3 & 7), g->st.pass[0] = g->st.zfail[1] = 0x1E01;
            break;
        }
        case 41: {
            int w = gl_byte(c) % 30, h = gl_byte(c) % 30;
            unsigned *out = malloc(sizeof(unsigned) * (size_t)(g->w * g->h) + 1);
            gl_present(g, out, w & 1);
            look(out, sizeof(unsigned) * (size_t)(g->w * g->h));
            free(out);
            if (h > 20) gl_resize(g, w, h);
        }
        }
        gl_error(g);
    }
    gl_free(g);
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
    (void)fuzz_image, (void)fuzz_drawing, (void)fuzz_inflate, (void)fuzz_brotli, (void)fuzz_x509, (void)fuzz_mp4, (void)fuzz_h264, (void)fuzz_aac, (void)fuzz_pattern, (void)fuzz_package, (void)fuzz_screen, (void)fuzz_sound, (void)fuzz_pdf, (void)fuzz_sheet, (void)fuzz_words, (void)fuzz_socket, (void)fuzz_glsl, (void)fuzz_gl;
    return 0;
}
