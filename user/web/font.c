/* web/font.c - text in real fonts. Part of the browser.

   TrueType outlines are read from font files on the boot disk (Liberation
   Sans, Serif and Mono: free fonts with the same character widths as
   Arial, Times New Roman and Courier New, which most pages ask for),
   scaled to any size and drawn anti-aliased. Drawn glyphs are kept in a
   cache. Without the files, text falls back to the 8x16 bitmap font.

   A letter that a font lacks is taken from DejaVu Sans, from RDX's own
   emoji (tools/genemoji.py), from any font that was put into /Fonts, in
   the order of their names, or from Noto Sans CJK (Chinese, Japanese and
   Korean); in no font: a box with its number. */

enum { FACE_SANS, FACE_SERIF, FACE_MONO, FACE_WIDE, FACE_COUNT }; /* (wide: DejaVu Sans, for Verdana) */

typedef struct {
    unsigned char *d;
    size_t len;
    signed char state;              /* 0 not tried yet, 1 ready, -1 missing or unreadable */
    int units, long_loca, num_glyphs, num_hmetrics;
    int ascent, descent, gap;       /* font units (descent is positive) */
    unsigned loca, glyf, hmtx, cmap; /* table offsets; cmap: the chosen subtable */
    unsigned cff, cff_chars, cff_global, cff_local, cff_dicts, cff_select; /* PostScript outlines instead of glyf (web/cff.c) */
    unsigned colr, cpal;            /* letters in several colours */
    int cmap_format;
    int var_weight;                 /* a variable font: its default weight (0: not variable) */
    unsigned short ascii_glyph[128], ascii_adv[128];
} Font;

#define FONT_FALLBACK (FACE_WIDE * 4) /* DejaVu Sans: symbols and letters the others lack */
#define WEB_FONTS 48
#define EXTRA_FONTS 25
#define FONT_EMOJI (FACE_COUNT * 4)  /* then those from /Fonts, and last the one for Chinese, Japanese and Korean */
#define FONT_WEB0 (FACE_COUNT * 4 + EXTRA_FONTS) /* fonts that pages bring (@font-face), after the others */
static Font font_table[FONT_WEB0 + WEB_FONTS];

/* Fonts pages declare (@font-face): a face value of FACE_WEB and up names
   one: FACE_WEB + slot * 4 + the built-in face to use until it is loaded. */
#define FACE_WEB 16
static int font_parse(Font *f);
static void wf_copy(char *dst, const char *src, size_t max) { /* (at most max - 1 characters, always ended) */
    size_t i = 0;
    for (; src[i] && i + 1 < max; i++) dst[i] = src[i];
    dst[i] = 0;
}
typedef struct {
    char family[48];        /* lower case */
    unsigned char bold, italic, wanted;
    signed char state;      /* 0 not loaded, 1 ready (font_table[FONT_WEB0 + i]), -1 failed */
    char *url;              /* (malloc'd: a data: address can be long) */
} WebFont;
static WebFont web_fonts[WEB_FONTS];
static int web_font_count;

static int web_font_declare(const char *family, int bold, int italic, const char *url) {
    for (int i = 0; i < web_font_count; i++)
        if (!strcmp(web_fonts[i].family, family) && web_fonts[i].bold == bold && web_fonts[i].italic == italic) {
            if (strcmp(web_fonts[i].url, url) && web_fonts[i].state != 1) { /* (a page's newer choice) */
                size_t n = strlen(url);
                char *copy = malloc(n + 1);
                if (copy) {
                    memcpy(copy, url, n + 1);
                    free(web_fonts[i].url);
                    web_fonts[i].url = copy;
                    web_fonts[i].state = 0;
                }
            }
            return i;
        }
    if (web_font_count >= WEB_FONTS) return -1;
    WebFont *w = &web_fonts[web_font_count];
    memset(w, 0, sizeof(*w));
    wf_copy(w->family, family, sizeof(w->family));
    size_t n = strlen(url);
    w->url = malloc(n + 1);
    if (!w->url) return -1;
    memcpy(w->url, url, n + 1);
    w->bold = (unsigned char)bold;
    w->italic = (unsigned char)italic;
    return web_font_count++;
}

/* The slot standing for a family (any of its styles), or -1. */
static int web_font_family(const char *family) {
    for (int i = 0; i < web_font_count; i++)
        if (!strcmp(web_fonts[i].family, family)) return i;
    return -1;
}

/* The loaded font of a family nearest the style wanted; NULL if none is
   loaded yet (those wanted are then noted, for the page to fetch). */
static Font *web_font_pick(int slot, int bold, int italic) {
    if (slot < 0 || slot >= web_font_count) return NULL;
    const char *family = web_fonts[slot].family;
    int best = -1, best_score = -1;
    for (int i = 0; i < web_font_count; i++) {
        if (strcmp(web_fonts[i].family, family)) continue;
        int score = (web_fonts[i].bold == bold) * 2 + (web_fonts[i].italic == italic) * 3;
        if (web_fonts[i].state == 0 && score >= 5) web_fonts[i].wanted = 1;
        if (web_fonts[i].state == 1 && score > best_score) best = i, best_score = score;
    }
    if (best < 0) { /* nothing loaded: want the closest one */
        for (int i = 0; i < web_font_count; i++)
            if (!strcmp(web_fonts[i].family, family) && web_fonts[i].state == 0) {
                int score = (web_fonts[i].bold == bold) * 2 + (web_fonts[i].italic == italic) * 3;
                if (score > best_score) best = i, best_score = score;
            }
        if (best >= 0) web_fonts[best].wanted = 1;
        return NULL;
    }
    return &font_table[FONT_WEB0 + best];
}

static unsigned wf_u32(const unsigned char *p) { return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3]; }
static unsigned wf_u16(const unsigned char *p) { return (unsigned)p[0] << 8 | p[1]; }
static void wf_put32(unsigned char *p, unsigned v) {
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

/* WOFF (1.0): its tables, each perhaps zlib-compressed, back into a plain
   font file (malloc'd). */
static unsigned char *woff_to_sfnt(const unsigned char *d, size_t len, size_t *out_len) {
    if (len < 44 || wf_u32(d) != 0x774F4646) return NULL; /* wOFF */
    unsigned tables = wf_u16(d + 12);
    if (!tables || tables > 200 || 44 + (size_t)tables * 20 > len) return NULL;
    size_t total = 12 + (size_t)tables * 16;
    for (unsigned i = 0; i < tables; i++) total += (wf_u32(d + 44 + i * 20 + 12) + 3) & ~3u;
    if (total > (32u << 20)) return NULL;
    unsigned char *out = malloc(total);
    if (!out) return NULL;
    memset(out, 0, total);
    wf_put32(out, wf_u32(d + 4)); /* the flavour: 0x00010000 or 'OTTO' */
    out[4] = (unsigned char)(tables >> 8);
    out[5] = (unsigned char)tables;
    size_t at = 12 + (size_t)tables * 16;
    for (unsigned i = 0; i < tables; i++) {
        const unsigned char *e = d + 44 + i * 20;
        unsigned tag = wf_u32(e), offset = wf_u32(e + 4), comp = wf_u32(e + 8), orig = wf_u32(e + 12);
        if ((size_t)offset + comp > len || at + orig > total) {
            free(out);
            return NULL;
        }
        if (comp < orig) {
            unsigned char *plain = NULL;
            size_t plain_len = 0;
            if (zlib_decompress(d + offset, comp, &plain, &plain_len, orig) != 0 || plain_len != orig) {
                free(plain);
                free(out);
                return NULL;
            }
            memcpy(out + at, plain, orig);
            free(plain);
        } else {
            memcpy(out + at, d + offset, orig);
        }
        unsigned char *rec = out + 12 + i * 16;
        wf_put32(rec, tag);
        wf_put32(rec + 4, wf_u32(e + 16));
        wf_put32(rec + 8, (unsigned)at);
        wf_put32(rec + 12, orig);
        at += (orig + 3) & ~3u;
    }
    *out_len = total;
    return out;
}

/* A downloaded font file for slot i: WOFF or plain TrueType. Takes the bytes. */
static int web_font_install(int i, unsigned char *data, size_t len) {
    if (i < 0 || i >= web_font_count) {
        free(data);
        return 0;
    }
    WebFont *w = &web_fonts[i];
    w->state = -1;
    if (len >= 4 && (wf_u32(data) == 0x774F4646 || wf_u32(data) == 0x774F4632)) {
        size_t n;
        unsigned char *plain = wf_u32(data) == 0x774F4646 ? woff_to_sfnt(data, len, &n) : woff2_to_sfnt(data, len, &n);
        free(data);
        if (!plain) return 0;
        data = plain;
        len = n;
    } else if (len < 4 || (wf_u32(data) != 0x00010000 && wf_u32(data) != 0x74727565 && wf_u32(data) != 0x4F54544F)) {
        free(data);
        return 0;
    }
    Font *f = &font_table[FONT_WEB0 + i];
    memset(f, 0, sizeof(*f));
    f->d = data;
    f->len = len;
    if (!font_parse(f)) {
        free(data);
        memset(f, 0, sizeof(*f));
        return 0;
    }
    /* a variable font far from the weight asked for would look wrong (no
       variations are applied): the built-in face is nearer */
    int want = w->bold ? 700 : 400;
    if (f->var_weight && (f->var_weight - want > 150 || want - f->var_weight > 150)) {
        free(data);
        memset(f, 0, sizeof(*f));
        return 0;
    }
    f->state = 1;
    w->state = 1;
    return 1;
}
static const char *const FONT_FILES[FACE_COUNT * 4] = {
    "/liberationsans-regular.ttf", "/liberationsans-bold.ttf", "/liberationsans-italic.ttf", "/liberationsans-bolditalic.ttf",
    "/liberationserif-regular.ttf", "/liberationserif-bold.ttf", "/liberationserif-italic.ttf", "/liberationserif-bolditalic.ttf",
    "/liberationmono-regular.ttf", "/liberationmono-bold.ttf", "/liberationmono-italic.ttf", "/liberationmono-bolditalic.ttf",
    "/dejavusans.ttf", "/dejavusans-bold.ttf", "", ""};

static unsigned ft_u8(const Font *f, unsigned at) { return at < f->len ? f->d[at] : 0; }
static unsigned ft_u16(const Font *f, unsigned at) { return at < f->len && at + 1 < f->len ? (unsigned)f->d[at] << 8 | f->d[at + 1] : 0; }
static int ft_s16(const Font *f, unsigned at) { return (short)ft_u16(f, at); }
static unsigned ft_u32(const Font *f, unsigned at) { return ft_u16(f, at) << 16 | ft_u16(f, at + 2); }

static unsigned ft_glyph_index(const Font *f, unsigned code) {
    unsigned t = f->cmap;
    if (f->cmap_format == 4) {
        unsigned segs = ft_u16(f, t + 6) / 2;
        unsigned ends = t + 14, starts = ends + segs * 2 + 2, deltas = starts + segs * 2, ranges = deltas + segs * 2;
        unsigned lo = 0, hi = segs;
        while (lo < hi) { /* the first segment ending at or after code */
            unsigned mid = (lo + hi) / 2;
            if (ft_u16(f, ends + mid * 2) < code) lo = mid + 1;
            else hi = mid;
        }
        if (lo >= segs) return 0;
        unsigned start = ft_u16(f, starts + lo * 2);
        if (code < start) return 0;
        unsigned delta = ft_u16(f, deltas + lo * 2), range = ft_u16(f, ranges + lo * 2);
        if (!range) return (code + delta) & 0xFFFF;
        unsigned g = ft_u16(f, ranges + lo * 2 + range + (code - start) * 2);
        return g ? (g + delta) & 0xFFFF : 0;
    }
    if (f->cmap_format == 12) {
        unsigned groups = ft_u32(f, t + 12), lo = 0, hi = groups < f->len / 12 ? groups : (unsigned)(f->len / 12);
        while (lo < hi) {
            unsigned mid = (lo + hi) / 2, g = t + 16 + mid * 12;
            if (code < ft_u32(f, g)) hi = mid;
            else if (code > ft_u32(f, g + 4)) lo = mid + 1;
            else return ft_u32(f, g + 8) + code - ft_u32(f, g);
        }
    }
    return 0;
}

/* A letter that no font has: a "glyph" of this and its number. */
#define MISSING 0x40000000

static unsigned ft_advance(const Font *f, unsigned g) {
    if (g & MISSING) return (unsigned)f->units * (utf8_cells(g & ~MISSING) == 2 ? 100 : 66) / 100;
    if (!f->num_hmetrics) return 0;
    if (g >= (unsigned)f->num_hmetrics) g = (unsigned)f->num_hmetrics - 1;
    return ft_u16(f, f->hmtx + g * 4);
}

static int cff_parse(Font *f);

static int font_parse(Font *f) {
    if (f->len < 12) return 0;
    unsigned start = ft_u32(f, 0) == 0x74746366 ? ft_u32(f, 12) : 0; /* (.ttc: the first of several) */
    unsigned tables = ft_u16(f, start + 4), head = 0, hhea = 0, maxp = 0, cmap = 0;
    for (unsigned i = 0; i < tables; i++) {
        unsigned rec = start + 12 + i * 16, tag = ft_u32(f, rec), off = ft_u32(f, rec + 8), length = ft_u32(f, rec + 12);
        if (off > f->len || length > f->len - off) continue;
        if (tag == 0x68656164) head = off;      /* head */
        else if (tag == 0x68686561) hhea = off; /* hhea */
        else if (tag == 0x6D617870) maxp = off; /* maxp */
        else if (tag == 0x636D6170) cmap = off; /* cmap */
        else if (tag == 0x6C6F6361) f->loca = off;
        else if (tag == 0x676C7966) f->glyf = off;
        else if (tag == 0x686D7478) f->hmtx = off;
        else if (tag == 0x43464620) f->cff = off;  /* CFF */
        else if (tag == 0x434F4C52) f->colr = off; /* COLR */
        else if (tag == 0x4350414C) f->cpal = off; /* CPAL */
        else if (tag == 0x66766172) { /* fvar: a variable font; drawn at its default, so note its weight */
            unsigned axes = off + ft_u16(f, off + 4), count = ft_u16(f, off + 8), size = ft_u16(f, off + 10);
            for (unsigned k = 0; k < count && k < 16; k++)
                if (ft_u32(f, axes + k * size) == 0x77676874) f->var_weight = (int)(ft_u32(f, axes + k * size + 8) >> 16);
        }
    }
    if (!head || !hhea || !maxp || !cmap || !f->hmtx) return 0;
    if (f->loca && f->glyf) f->cff = 0;
    else if (!f->cff || !cff_parse(f)) return 0;
    f->units = (int)ft_u16(f, head + 18);
    f->long_loca = ft_s16(f, head + 50) != 0;
    f->ascent = ft_s16(f, hhea + 4);
    f->descent = -ft_s16(f, hhea + 6);
    f->gap = ft_s16(f, hhea + 8);
    f->num_hmetrics = (int)ft_u16(f, hhea + 34);
    f->num_glyphs = (int)ft_u16(f, maxp + 4);
    if (f->units < 16 || f->units > 16384) return 0;
    /* The character map: Unicode, full (format 12) or the first 65536 (format 4). */
    unsigned subtables = ft_u16(f, cmap + 2);
    for (unsigned i = 0; i < subtables; i++) {
        unsigned rec = cmap + 4 + i * 8, platform = ft_u16(f, rec), encoding = ft_u16(f, rec + 2);
        unsigned at = cmap + ft_u32(f, rec + 4), format = ft_u16(f, at);
        int unicode = platform == 0 || (platform == 3 && (encoding == 1 || encoding == 10));
        if (!unicode) continue;
        if (format == 12) {
            f->cmap = at;
            f->cmap_format = 12;
        } else if (format == 4 && f->cmap_format != 12) {
            f->cmap = at;
            f->cmap_format = 4;
        }
    }
    if (!f->cmap_format) return 0;
    for (unsigned c = 0; c < 128; c++) {
        f->ascii_glyph[c] = (unsigned short)ft_glyph_index(f, c < 32 ? ' ' : c);
        f->ascii_adv[c] = (unsigned short)ft_advance(f, f->ascii_glyph[c]);
    }
    return 1;
}

/* The fonts in /Fonts, by name, and those in one's own folder Fonts. */
static char *extra_files[EXTRA_FONTS];

char **folder_names(const char *path, int *count); /* (tools.c) */

static int extra_add(const char *folder, int n) {
    int count;
    char **names = folder_names(folder, &count);
    for (int i = 0; names && i < count && n < EXTRA_FONTS - 1; i++) {
        size_t len = strlen(names[i]);
        const char *end = len > 4 ? names[i] + len - 4 : "";
        if (strncasecmp(end, ".ttf", 5) && strncasecmp(end, ".otf", 5) && strncasecmp(end, ".ttc", 5)) continue;
        size_t room = strlen(folder) + len + 2;
        char *path = malloc(room);
        if (!path) break;
        snprintf(path, room, "%s/%s", folder, names[i]);
        extra_files[n++] = path;
    }
    for (int i = 0; names && i < count; i++) free(names[i]);
    free(names);
    return n;
}

static void extra_look(void) {
    static int looked;
    if (looked) return;
    looked = 1;
    extra_files[0] = (char *)"/rdxemoji.ttf";
    extra_files[EXTRA_FONTS - 1] = (char *)"/notosanscjk-regular.ttc";
    int n = extra_add("/Fonts", 1);
    if (strcmp(home_path("Fonts"), "/Fonts")) extra_add(home_path("Fonts"), n);
}

/* Fonts with thousands of letters are large. One that comes with RDX is in
   memory already, for all programs; another once for all programs of a user. (All that open one write the same into it, so it
   does not matter who is first. Where there are accounts, the system's
   own programs read theirs: others could have made the block.) */
static unsigned char *font_file(const char *path, size_t *len) {
    file_info info;
    if (!path || !*path) return NULL;
    if (path[0] == '/' && !strchr(path + 1, '/') && file_look(path, &info, 1) == 0 && info.size >= 1 << 20) {
        char boot[200];
        snprintf(boot, sizeof(boot), "boot:%s", path + 1);
        unsigned char *there = shm_find(boot, (size_t)info.size);
        if (there) {
            *len = (size_t)info.size;
            return there;
        }
    }
    if (file_look(path, &info, 1) != 0 || info.size < 1 << 20 || (user_id() == 0 && file_stat("/etc/accounts", NULL, NULL) == 0)) return (unsigned char *)read_all(path, len);
    char name[200];
    snprintf(name, sizeof(name), "font%d:%s:%lld:%llu", user_id(), path, (long long)info.size, (unsigned long long)info.changed);
    unsigned char *d = shm_open(name, (size_t)info.size + 8);
    volatile unsigned *ready = d ? (volatile unsigned *)(d + ((size_t)info.size + 3) / 4 * 4) : NULL;
    if (!d) return (unsigned char *)read_all(path, len);
    if (*ready != 0x464F4E54) {
        if (file_read(path, d, (size_t)info.size) != info.size) {
            shm_close(d);
            return NULL;
        }
        *ready = 0x464F4E54;
    }
    *len = (size_t)info.size;
    return d;
}

static Font *font_load(int i) {
    Font *f = &font_table[i];
    if (!f->state) {
        size_t len = 0;
        if (i >= FONT_EMOJI) extra_look();
        f->d = font_file(i < FONT_EMOJI ? FONT_FILES[i] : extra_files[i - FONT_EMOJI], &len);
        f->len = len;
        f->state = f->d && font_parse(f) ? 1 : -1;
    }
    return f->state > 0 ? f : NULL;
}

/* The font for a face and style: loaded the first time; NULL without one. */
static Font *font_get(int face, int bold, int italic) {
    if (face >= FACE_WEB) { /* a page's font, or until it comes, a built-in one */
        Font *w = web_font_pick((face - FACE_WEB) / 4, bold, italic);
        if (w) return w;
        face = (face - FACE_WEB) % 4;
    }
    int i = (face < 0 || face >= FACE_COUNT ? FACE_SANS : face) * 4 + (bold ? 1 : 0) + (italic ? 2 : 0);
    Font *f = &font_table[i];
    if (font_load(i)) return f;
    if (bold || italic) return font_get(face, 0, 0); /* (the regular one stands in) */
    return NULL;
}

/* (sizes here are in 1/64 px) */
static int font_cell(int size) { return size >= 30 * 64 ? 16 : size >= 22 * 64 ? 12 : 8; }

/* Next character of UTF-8 text. */
static unsigned font_next_char(const char *s, int len, int *i) {
    unsigned char c = (unsigned char)s[*i];
    (*i)++;
    if (c < 0x80) return c;
    int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    unsigned code = c & (0x3F >> extra);
    for (int k = 0; k < extra && *i < len && ((unsigned char)s[*i] & 0xC0) == 0x80; k++, (*i)++)
        code = code << 6 | ((unsigned char)s[*i] & 0x3F);
    return extra ? code : 0xFFFD;
}

/* A character's glyph: from f, or else from the fallback font (the font it
   came from is returned), or else a question mark. */
static const Font *font_char(const Font *f, unsigned code, unsigned *glyph, unsigned *advance) {
    if ((code >= 0x200B && code <= 0x200F) || (code >= 0xFE00 && code <= 0xFE0F) || code == 0xFEFF || code == 0xAD || code == 0x2060) { /* (nothing to show) */
        *glyph = *advance = 0;
        return f;
    }
    if (code < 128) {
        *glyph = f->ascii_glyph[code];
        *advance = f->ascii_adv[code];
        return f;
    }
    unsigned g = ft_glyph_index(f, code);
    if (!g && code >= 0xE000 && code <= 0xF8FF) { /* an icon font's letter, without the icon font */
        *glyph = *advance = 0;
        return f;
    }
    if (!g) {
        const Font *fb = font_load(FONT_FALLBACK);
        unsigned g2 = fb && fb != f ? ft_glyph_index(fb, code) : 0;
        if (g2) {
            *glyph = g2;
            *advance = ft_advance(fb, g2);
            return fb;
        }
        for (int i = 0; i < EXTRA_FONTS && code >= 0xA0; i++) {
            fb = font_load(FONT_EMOJI + i);
            if (!fb) continue;
            g2 = ft_glyph_index(fb, code);
            if (!g2) continue;
            *glyph = g2;
            *advance = ft_advance(fb, g2);
            return fb;
        }
        g = code < 0xA0 ? ft_glyph_index(f, '?') : MISSING | code;
    }
    *glyph = g;
    *advance = ft_advance(f, g);
    return f;
}

/* The next glyph of the text: a character's, or that of several which make
   one picture together (a flag is two letters; the colour of a skin is
   left out). */
static const Font *font_next_glyph(const Font *f, const char *s, int len, int *i, unsigned *code, unsigned *glyph, unsigned *advance) {
    unsigned next = 0, c = font_next_char(s, len, i);
    *code = c;
    if (c < 0x203C || (c >= 0x3300 && c < 0x1F000)) return font_char(f, c, glyph, advance);
    int then = *i;
    if (then < len) next = font_next_char(s, len, &then);
    int flag = c >= 0x1F1E6 && c <= 0x1F1FF && next >= 0x1F1E6 && next <= 0x1F1FF;
    if (flag || next == 0xFE0F || (next != 0xFE0E && utf8_cells(c) == 2)) { /* wanted in colour */
        const Font *emoji = font_load(FONT_EMOJI);
        unsigned g = emoji ? ft_glyph_index(emoji, flag ? 0xF1000 + (c - 0x1F1E6) * 26 + next - 0x1F1E6 : c) : 0;
        if (g) {
            if (flag || (next >= 0x1F3FB && next <= 0x1F3FF)) *i = then;
            *glyph = g;
            *advance = ft_advance(emoji, g);
            return emoji;
        }
    }
    return font_char(f, c, glyph, advance);
}

/* Line metrics in pixels: above the baseline, below it, and the extra gap
   (normal line height is their sum), rounded each as browsers do. */
static void font_metrics(int face, int bold, int italic, int size, int *ascent, int *descent, int *gap) {
    Font *f = font_get(face, bold, italic);
    if (!f) {
        int cell = font_cell(size);
        *ascent = cell * 2 * 13 / 16;
        *descent = cell * 2 - *ascent;
        *gap = 4;
        return;
    }
    long long u = (long long)f->units * 64;
    *ascent = (int)(((long long)f->ascent * size + u / 2) / u);
    *descent = (int)(((long long)f->descent * size + u / 2) / u);
    *gap = f->gap > 0 ? (int)(((long long)f->gap * size + u / 2) / u) : 0;
}

/* The width of text in pixels, in 1/64 px. */
static long long font_width64(int face, int bold, int italic, int size, const char *s, int len) {
    Font *f = font_get(face, bold, italic);
    if (!f) {
        int n = 0;
        for (int i = 0; i < len;) {
            font_next_char(s, len, &i);
            n++;
        }
        return (long long)n * font_cell(size) * 64;
    }
    long long w64 = 0;
    for (int i = 0; i < len;) {
        unsigned adv, g, code;
        const Font *used = font_next_glyph(f, s, len, &i, &code, &g, &adv);
        w64 += (long long)adv * size / used->units;
    }
    return w64;
}

static int font_width(int face, int bold, int italic, int size, const char *s, int len) {
    return (int)((font_width64(face, bold, italic, size, s, len) + 32) / 64);
}

/* ---------------------------------------------------------------- outlines */

typedef struct {
    float x0, y0, x1, y1;
} FontSeg;

static FontSeg *font_segs;
static int font_seg_count, font_seg_cap;
static int font_keep_flat; /* level lines, too: the outlines are wanted whole */

static void font_line(float x0, float y0, float x1, float y1) {
    if ((y0 == y1 && !font_keep_flat) || font_seg_count > 60000) return; /* (horizontal lines add no coverage; no letter has that many) */
    if (font_seg_count == font_seg_cap) {
        int cap = font_seg_cap ? font_seg_cap * 2 : 512;
        FontSeg *n = realloc(font_segs, sizeof(FontSeg) * (size_t)cap);
        if (!n) return;
        font_segs = n;
        font_seg_cap = cap;
    }
    font_segs[font_seg_count++] = (FontSeg){x0, y0, x1, y1};
}

static float font_sqrt(float x) {
    float r;
    __asm__("sqrtss %1, %0" : "=x"(r) : "x"(x));
    return r;
}

static void font_quad(float x0, float y0, float cx, float cy, float x1, float y1) {
    float dx = x0 - 2 * cx + x1, dy = y0 - 2 * cy + y1;
    int n = 1 + (int)font_sqrt(font_sqrt(3 * (dx * dx + dy * dy)));
    if (n > 24) n = 24;
    float px = x0, py = y0;
    for (int i = 1; i <= n; i++) {
        float t = (float)i / (float)n, u = 1 - t;
        float x = u * u * x0 + 2 * t * u * cx + t * t * x1, y = u * u * y0 + 2 * t * u * cy + t * t * y1;
        font_line(px, py, x, y);
        px = x;
        py = y;
    }
}

static void font_outline(const Font *f, unsigned g, const float m[6], int depth);
#include "cff.c"

/* The box for a letter that no font has, with its number in it. */
static void font_missing(const Font *f, unsigned code, const float m[6]) {
    float u = (float)f->units, w = (float)ft_advance(f, MISSING | code), edge = u / 22;
    float box[2][4] = {{edge, -u * 0.12f, w - edge, u * 0.80f}, {2 * edge, -u * 0.12f + edge, w - 2 * edge, u * 0.80f - edge}};
    for (int i = 0; i < 2; i++) { /* (the inner one the other way round: a hole) */
        float x0 = box[i][0] * m[0] + m[4], x1 = box[i][2] * m[0] + m[4], y0 = box[i][1] * m[3] + m[5], y1 = box[i][3] * m[3] + m[5];
        font_line(x0, i ? y1 : y0, x0, i ? y0 : y1);
        font_line(x1, i ? y0 : y1, x1, i ? y1 : y0);
    }
    int digits = code > 0xFFFF ? 6 : 4, across = digits / 2;
    float room = (w - 5 * edge) / (float)across, k = room / u / 0.60f;
    if (k > 0.42f) k = 0.42f;
    for (int i = 0; i < digits; i++) {
        unsigned g = f->ascii_glyph[(unsigned char)"0123456789ABCDEF"[code >> 4 * (digits - 1 - i) & 15]];
        float x = 2.5f * edge + room * (float)(i % across) + (room - 0.556f * u * k) / 2, y = i < across ? u * 0.39f : u * -0.01f;
        float to[6] = {m[0] * k, 0, 0, m[3] * k, m[0] * x + m[4], m[3] * y + m[5]};
        font_outline(f, g, to, 1);
    }
}

/* Add glyph g's outline as lines, through the transform m (font units to
   pixels: x' = m0 x + m2 y + m4, y' = m1 x + m3 y + m5). */
static void font_outline(const Font *f, unsigned g, const float m[6], int depth) {
    static int parts; /* (each of the parts can have parts: a broken file must not take for ever) */
    if (!depth) parts = 0;
    if (g & MISSING) {
        font_missing(f, g & ~MISSING, m);
        return;
    }
    if (g >= (unsigned)f->num_glyphs || depth > 6 || ++parts > 500) return;
    if (f->cff) {
        cff_outline(f, g, m);
        return;
    }
    unsigned start = f->long_loca ? ft_u32(f, f->loca + g * 4) : ft_u16(f, f->loca + g * 2) * 2;
    unsigned end = f->long_loca ? ft_u32(f, f->loca + g * 4 + 4) : ft_u16(f, f->loca + g * 2 + 2) * 2;
    if (end <= start) return; /* an empty glyph (a space) */
    unsigned at = f->glyf + start;
    int contours = ft_s16(f, at);
    if (contours < 0) { /* made of other glyphs */
        unsigned p = at + 10, flags;
        do {
            flags = ft_u16(f, p);
            unsigned part = ft_u16(f, p + 2);
            p += 4;
            float dx, dy;
            if (flags & 1) {
                dx = (float)ft_s16(f, p);
                dy = (float)ft_s16(f, p + 2);
                p += 4;
            } else {
                dx = (float)(signed char)ft_u8(f, p);
                dy = (float)(signed char)ft_u8(f, p + 1);
                p += 2;
            }
            if (!(flags & 2)) dx = dy = 0; /* (matched points: not supported) */
            float a = 1, b = 0, c = 0, d = 1;
            if (flags & 8) {
                a = d = (float)ft_s16(f, p) / 16384.0f;
                p += 2;
            } else if (flags & 0x40) {
                a = (float)ft_s16(f, p) / 16384.0f;
                d = (float)ft_s16(f, p + 2) / 16384.0f;
                p += 4;
            } else if (flags & 0x80) {
                a = (float)ft_s16(f, p) / 16384.0f;
                b = (float)ft_s16(f, p + 2) / 16384.0f;
                c = (float)ft_s16(f, p + 4) / 16384.0f;
                d = (float)ft_s16(f, p + 6) / 16384.0f;
                p += 8;
            }
            /* this part's transform, then the parent's */
            float n[6] = {m[0] * a + m[2] * b, m[1] * a + m[3] * b, m[0] * c + m[2] * d, m[1] * c + m[3] * d,
                          m[0] * dx + m[2] * dy + m[4], m[1] * dx + m[3] * dy + m[5]};
            font_outline(f, part, n, depth + 1);
        } while (flags & 0x20);
        return;
    }
    unsigned ends = at + 10;
    int points = contours ? (int)ft_u16(f, ends + (unsigned)(contours - 1) * 2) + 1 : 0;
    if (points <= 0 || points > 4096) return;
    unsigned p = ends + (unsigned)contours * 2;
    p += 2 + ft_u16(f, p); /* skip the hinting instructions */
    unsigned char *flag = malloc((size_t)points);
    float *xs = malloc(sizeof(float) * (size_t)points * 2), *ys = xs ? xs + points : NULL;
    if (!flag || !xs) {
        free(flag);
        free(xs);
        return;
    }
    for (int i = 0; i < points;) {
        unsigned char fl = (unsigned char)ft_u8(f, p++);
        int repeat = fl & 8 ? (int)ft_u8(f, p++) : 0;
        for (int k = 0; k <= repeat && i < points; k++) flag[i++] = fl;
    }
    int v = 0;
    for (int i = 0; i < points; i++) {
        if (flag[i] & 2) {
            int dv = (int)ft_u8(f, p++);
            v += flag[i] & 16 ? dv : -dv;
        } else if (!(flag[i] & 16)) {
            v += ft_s16(f, p);
            p += 2;
        }
        xs[i] = (float)v;
    }
    v = 0;
    for (int i = 0; i < points; i++) {
        if (flag[i] & 4) {
            int dv = (int)ft_u8(f, p++);
            v += flag[i] & 32 ? dv : -dv;
        } else if (!(flag[i] & 32)) {
            v += ft_s16(f, p);
            p += 2;
        }
        ys[i] = (float)v;
    }
    for (int i = 0; i < points; i++) { /* to pixels */
        float x = xs[i], y = ys[i];
        xs[i] = m[0] * x + m[2] * y + m[4];
        ys[i] = m[1] * x + m[3] * y + m[5];
    }
    int first = 0;
    for (int ci = 0; ci < contours; ci++) {
        int last = (int)ft_u16(f, ends + (unsigned)ci * 2);
        if (last >= points || last < first) break;
        int count = last - first + 1;
        /* Start at an on-curve point (or between two off-curve ones). */
        int s = -1;
        for (int k = 0; k < count; k++)
            if (flag[first + k] & 1) {
                s = k;
                break;
            }
        float sx, sy;
        if (s >= 0) {
            sx = xs[first + s];
            sy = ys[first + s];
        } else {
            s = 0;
            sx = (xs[first] + xs[last]) / 2;
            sy = (ys[first] + ys[last]) / 2;
        }
        float px = sx, py = sy, cx = 0, cy = 0;
        int have_control = 0;
        for (int k = 1; k <= count; k++) {
            int idx = first + (s + k) % count;
            float x = xs[idx], y = ys[idx];
            if (flag[idx] & 1) {
                if (have_control) font_quad(px, py, cx, cy, x, y);
                else font_line(px, py, x, y);
                px = x;
                py = y;
                have_control = 0;
            } else {
                if (have_control) { /* two controls: an on-curve point between them */
                    float mx = (cx + x) / 2, my = (cy + y) / 2;
                    font_quad(px, py, cx, cy, mx, my);
                    px = mx;
                    py = my;
                }
                cx = x;
                cy = y;
                have_control = 1;
            }
        }
        if (have_control) font_quad(px, py, cx, cy, sx, sy);
        else font_line(px, py, sx, sy);
        first = last + 1;
    }
    free(flag);
    free(xs);
}


/* ---------------------------------------------------------------- drawing glyphs */

static int font_floor(float v) {
    int i = (int)v;
    return (float)i > v ? i - 1 : i;
}
static int font_ceil(float v) {
    int i = (int)v;
    return (float)i < v ? i + 1 : i;
}

/* One edge's share of coverage in a w-wide row grid `a` (rows w + 2 apart):
   signed area accumulation, as in font-rs. A pixel's coverage is later the
   running sum along its row. */
static void font_edge(float *a, int w, int h, FontSeg e) {
    float dir = 1;
    if (e.y0 > e.y1) {
        dir = -1;
        FontSeg t = {e.x1, e.y1, e.x0, e.y0};
        e = t;
    }
    if (!(e.y1 - e.y0 > 1e-6f)) return; /* (level, if only since it was moved here and rounded: nothing to add, and no slope) */
    float dxdy = (e.x1 - e.x0) / (e.y1 - e.y0), x = e.x0;
    int y0 = e.y0 < 0 ? 0 : (int)e.y0;
    if (e.y0 < 0) x -= e.y0 * dxdy;
    int y_end = font_ceil(e.y1);
    if (y_end > h) y_end = h;
    for (int y = y0; y < y_end; y++) {
        float *row = a + (size_t)y * (size_t)(w + 2);
        float top = (float)y > e.y0 ? (float)y : e.y0, bottom = (float)(y + 1) < e.y1 ? (float)(y + 1) : e.y1;
        float dy = bottom - top, xnext = x + dxdy * dy, d = dy * dir;
        float x0 = x < xnext ? x : xnext, x1 = x < xnext ? xnext : x;
        if (x0 < 0) x0 = 0;
        if (x1 < 0) x1 = 0;
        int x0i = font_floor(x0), x1i = font_ceil(x1);
        if (x1i > w) x1i = w;
        if (x0i > w) x0i = w;
        if (x1i <= x0i + 1) {
            float xmf = 0.5f * (x + xnext) - (float)x0i;
            row[x0i] += d - d * xmf;
            row[x0i + 1] += d * xmf;
        } else {
            float s = 1.0f / (x1 - x0), x0f = x0 - (float)x0i;
            float a0 = 0.5f * s * (1 - x0f) * (1 - x0f);
            float x1f = x1 - (float)x1i + 1;
            float am = 0.5f * s * x1f * x1f;
            row[x0i] += d * a0;
            if (x1i == x0i + 2) {
                row[x0i + 1] += d * (1 - a0 - am);
            } else {
                float a1 = s * (1.5f - x0f);
                row[x0i + 1] += d * (a1 - a0);
                for (int xi = x0i + 2; xi < x1i - 1; xi++) row[xi] += d * s;
                float a2 = a1 + (float)(x1i - x0i - 3) * s;
                row[x1i - 1] += d * (1 - a2 - am);
            }
            row[x1i] += d * am;
        }
        x = xnext;
    }
}

/* Drawn glyphs: 8-bit coverage, kept until the store fills up. */
typedef struct {
    unsigned key;        /* font, size, quarter-pixel offset; 0 = free */
    unsigned glyph;
    short left, top;     /* bitmap's top-left, from the pen on the baseline */
    unsigned short w, h;
    int at;              /* in glyph_store; -1 when blank */
} GlyphSlot;

#define GLYPH_SLOTS 8192
static GlyphSlot glyph_slots[GLYPH_SLOTS];
static int glyph_slots_used;
static unsigned char *glyph_store;
static int glyph_store_used;
/* (just under powers of two, as malloc's blocks are; most programs never
   fill the small one) */
#define GLYPH_STORE ((1 << 20) - 64)
#define GLYPH_STORE_BIG ((4 << 20) - 64)
static int glyph_store_size;

static unsigned glyph_hash(unsigned key, unsigned g) { return (key * 2654435761u ^ g * 40503u) & (GLYPH_SLOTS - 1); }

static GlyphSlot *font_render(int font_index, const Font *f, unsigned g, int size, int phase) {
    unsigned key = (unsigned)(font_index + 1) << 24 | (unsigned)(size & 0xFFFF) << 4 | (unsigned)phase;
    for (unsigned h = glyph_hash(key, g);; h = (h + 1) & (GLYPH_SLOTS - 1)) {
        GlyphSlot *slot = &glyph_slots[h];
        if (slot->key == key && slot->glyph == g) return slot;
        if (!slot->key) break;
    }
    if (!glyph_store) glyph_store = malloc((size_t)(glyph_store_size = GLYPH_STORE));
    if (!glyph_store) return NULL;
    GlyphSlot made = {key, g, 0, 0, 0, 0, -1};
    unsigned char *bits = NULL;
    float scale = (float)size / 64.0f / (float)f->units;
    float m[6] = {scale, 0, 0, -scale, (float)phase / 4.0f, 0};
    font_seg_count = 0;
    font_outline(f, g, m, 0);
    if (font_seg_count) {
        float minx = font_segs[0].x0, maxx = minx, miny = font_segs[0].y0, maxy = miny;
        for (int i = 0; i < font_seg_count; i++) {
            FontSeg *e = &font_segs[i];
            if (e->x0 < minx) minx = e->x0;
            if (e->x1 < minx) minx = e->x1;
            if (e->x0 > maxx) maxx = e->x0;
            if (e->x1 > maxx) maxx = e->x1;
            if (e->y0 < miny) miny = e->y0;
            if (e->y1 < miny) miny = e->y1;
            if (e->y0 > maxy) maxy = e->y0;
            if (e->y1 > maxy) maxy = e->y1;
        }
        int left = font_floor(minx), top = font_floor(miny);
        int w = font_ceil(maxx) - left, h = font_ceil(maxy) - top;
        if (w > 0 && h > 0 && w < 1024 && h < 1024) {
            float *acc = malloc(sizeof(float) * (size_t)(w + 2) * (size_t)h);
            bits = malloc((size_t)w * (size_t)h);
            if (acc && bits) {
                memset(acc, 0, sizeof(float) * (size_t)(w + 2) * (size_t)h);
                for (int i = 0; i < font_seg_count; i++) {
                    FontSeg e = font_segs[i];
                    e.x0 -= (float)left;
                    e.x1 -= (float)left;
                    e.y0 -= (float)top;
                    e.y1 -= (float)top;
                    font_edge(acc, w, h, e);
                }
                for (int y = 0; y < h; y++) {
                    float sum = 0, *row = acc + (size_t)y * (size_t)(w + 2);
                    for (int x = 0; x < w; x++) {
                        sum += row[x];
                        float c = sum < 0 ? -sum : sum;
                        if (c > 1) c = 1;
                        /* a little darker in the middle tones, as screens show text */
                        float boosted = c * (1.6f - 0.6f * c);
                        bits[y * w + x] = (unsigned char)(boosted * 255.0f + 0.5f);
                    }
                }
                made.left = (short)left;
                made.top = (short)top;
                made.w = (unsigned short)w;
                made.h = (unsigned short)h;
            } else {
                free(bits);
                bits = NULL;
            }
            free(acc);
        }
    }
    int need = bits ? made.w * made.h : 0;
    if (glyph_slots_used >= GLYPH_SLOTS * 3 / 4 || glyph_store_used + need > glyph_store_size) { /* full: start over */
        if (glyph_store_size < GLYPH_STORE_BIG) {
            unsigned char *bigger = malloc(GLYPH_STORE_BIG);
            if (bigger) {
                free(glyph_store);
                glyph_store = bigger;
                glyph_store_size = GLYPH_STORE_BIG;
            }
        }
        memset(glyph_slots, 0, sizeof(glyph_slots));
        glyph_slots_used = 0;
        glyph_store_used = 0;
    }
    if (bits && need <= glyph_store_size) {
        memcpy(glyph_store + glyph_store_used, bits, (size_t)need);
        made.at = glyph_store_used;
        glyph_store_used += need;
    }
    free(bits);
    unsigned h = glyph_hash(key, g);
    while (glyph_slots[h].key) h = (h + 1) & (GLYPH_SLOTS - 1);
    glyph_slots[h] = made;
    glyph_slots_used++;
    return &glyph_slots[h];
}

static void font_blend(canvas *c, int x, int y, const GlyphSlot *s, unsigned color) {
    if (s->at < 0) return;
    const unsigned char *src = glyph_store + s->at;
    unsigned cr = color >> 16 & 255, cg = color >> 8 & 255, cb = color & 255, opacity = 255 - (color >> 24);
    color &= 0xFFFFFF;
    for (int row = 0; row < s->h; row++) {
        int py = y + row;
        if (py < 0 || py >= c->height) continue;
        unsigned *line = c->pixels + (size_t)py * (size_t)c->stride;
        for (int col = 0; col < s->w; col++) {
            int px = x + col;
            unsigned a = src[row * s->w + col];
            if (opacity < 255) a = a * opacity / 255;
            if (!a || px < 0 || px >= c->width) continue;
            if (a == 255) {
                line[px] = color;
                continue;
            }
            unsigned d = line[px], inv = 255 - a;
            unsigned r = (cr * a + (d >> 16 & 255) * inv + 127) / 255;
            unsigned gg = (cg * a + (d >> 8 & 255) * inv + 127) / 255;
            unsigned b = (cb * a + (d & 255) * inv + 127) / 255;
            line[px] = r << 16 | gg << 8 | b;
        }
    }
}

/* The layers of a letter in colours: how many, and where the first is. */
static unsigned font_layers(const Font *f, unsigned g, unsigned *first) {
    unsigned low = 0, high = ft_u16(f, f->colr + 2), base = f->colr + ft_u32(f, f->colr + 4);
    while (low < high) {
        unsigned middle = (low + high) / 2, is = ft_u16(f, base + middle * 6);
        if (is == g) {
            *first = f->colr + ft_u32(f, f->colr + 8) + 4 * ft_u16(f, base + middle * 6 + 2);
            return ft_u16(f, base + middle * 6 + 4);
        }
        if (is < g) low = middle + 1;
        else high = middle;
    }
    return 0;
}

/* A colour of the font's; 0xFFFF is that of the text. */
static unsigned font_palette(const Font *f, unsigned i, unsigned text) {
    if (i == 0xFFFF || i >= ft_u16(f, f->cpal + 2)) return text;
    unsigned at = f->cpal + ft_u32(f, f->cpal + 8) + 4 * (i + ft_u16(f, f->cpal + 12));
    unsigned alpha = ft_u8(f, at + 3) * (255 - (text >> 24)) / 255;
    return (255 - alpha) << 24 | ft_u8(f, at + 2) << 16 | ft_u8(f, at + 1) << 8 | ft_u8(f, at);
}

/* Draw UTF-8 text with its baseline at y. */
static void font_draw(canvas *c, int x, int baseline, const char *s, int len, int face, int bold, int italic, int size,
                      unsigned color) {
    Font *f = font_get(face, bold, italic);
    if (!f || size < 64) {
        int cell = font_cell(size), ascent = cell * 2 * 13 / 16;
        draw_glyphs(c, x, baseline - ascent, s, len, cell, color & 0xFFFFFF, (bold ? GLYPH_BOLD : 0) | (italic ? GLYPH_ITALIC : 0));
        return;
    }
    if (size > 400 * 64) size = 400 * 64;
    if (baseline + size / 64 < 0 || baseline - size / 32 > c->height) return;
    long long pen = 0; /* 1/64 px */
    for (int i = 0; i < len;) {
        unsigned adv, g, code;
        const Font *used = font_next_glyph(f, s, len, &i, &code, &g, &adv);
        long long px64 = (long long)x * 64 + pen;
        int whole = (int)(px64 >> 6), phase = (int)((px64 & 63) + 8) / 16;
        if (phase == 4) {
            whole++;
            phase = 0;
        }
        if (whole > c->width) break;
        if (code != ' ' && g && whole > -size / 32) {
            unsigned layer, count = used->colr ? font_layers(used, g, &layer) : 0;
            if (!count) {
                GlyphSlot *slot = font_render((int)(used - font_table), used, g, size, phase);
                if (slot) font_blend(c, whole + slot->left, baseline + slot->top, slot, color);
            }
            for (unsigned k = 0; k < count && k < 64; k++) { /* one colour on top of the other */
                unsigned at = layer + k * 4, tint = font_palette(used, ft_u16(used, at + 2), color);
                GlyphSlot *slot = font_render((int)(used - font_table), used, ft_u16(used, at), size, phase);
                if (slot) font_blend(c, whole + slot->left, baseline + slot->top, slot, tint);
            }
        }
        pen += (long long)adv * size / used->units;
    }
}
