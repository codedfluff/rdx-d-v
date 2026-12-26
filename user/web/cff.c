/* web/cff.c - letters made of PostScript curves (OpenType fonts whose name
   ends in .otf): the 'CFF ' table and its small programs, one per letter.
   Included from web/font.c. */

typedef struct { unsigned at, end; } CffPart;

/* Entry i of an INDEX; an empty part if there is none. */
static CffPart cff_entry(const Font *f, unsigned index, unsigned i) {
    unsigned count = ft_u16(f, index), size = ft_u8(f, index + 2), base = index + 3, a = 0, b = 0;
    if (!index || i >= count || size < 1 || size > 4) return (CffPart){0, 0};
    for (unsigned k = 0; k < size; k++) {
        a = a << 8 | ft_u8(f, base + i * size + k);
        b = b << 8 | ft_u8(f, base + (i + 1) * size + k);
    }
    unsigned data = base + (count + 1) * size - 1;
    if (a < 1 || b < a || data + b > f->len || data + b < data) return (CffPart){0, 0};
    return (CffPart){data + a, data + b};
}

static unsigned cff_after(const Font *f, unsigned index) { /* what follows it */
    unsigned count = ft_u16(f, index), size = ft_u8(f, index + 2), last = 0;
    if (!count) return index + 2;
    if (size < 1 || size > 4) return 0;
    for (unsigned k = 0; k < size; k++) last = last << 8 | ft_u8(f, index + 3 + count * size + k);
    return index + 3 + (count + 1) * size - 1 + last;
}

/* The numbers in front of an operator of a DICT (12 x is 1200 + x): how many. */
static int cff_find(const Font *f, CffPart dict, int wanted, int out[2]) {
    int stack[48], n = 0;
    for (unsigned p = dict.at; p < dict.end;) {
        int b = (int)ft_u8(f, p++);
        if (b <= 21) {
            if (b == 12) b = 1200 + (int)ft_u8(f, p++);
            if (b == wanted) {
                for (int i = 0; i < 2 && i < n; i++) out[i] = stack[i];
                return n;
            }
            n = 0;
            continue;
        }
        int v = 0;
        if (b == 28) v = ft_s16(f, p), p += 2;
        else if (b == 29) v = (int)ft_u32(f, p), p += 4;
        else if (b == 30) while (p < dict.end && (ft_u8(f, p++) & 15) != 15) {}
        else if (b >= 32 && b <= 246) v = b - 139;
        else if (b >= 247 && b <= 250) v = (b - 247) * 256 + (int)ft_u8(f, p++) + 108;
        else if (b >= 251 && b <= 254) v = -(b - 251) * 256 - (int)ft_u8(f, p++) - 108;
        if (n < 48) stack[n++] = v;
    }
    return 0;
}

static unsigned cff_subroutines(const Font *f, CffPart dict) { /* (those of a Private DICT) */
    int private[2] = {0, 0}, subrs[2] = {0, 0};
    if (cff_find(f, dict, 18, private) < 2) return 0;
    unsigned at = f->cff + (unsigned)private[1];
    if (cff_find(f, (CffPart){at, at + (unsigned)private[0]}, 19, subrs) < 1) return 0;
    return at + (unsigned)subrs[0];
}

static int cff_parse(Font *f) {
    int v[2];
    unsigned names = f->cff + ft_u8(f, f->cff + 2), tops = cff_after(f, names), strings = cff_after(f, tops);
    CffPart top = cff_entry(f, tops, 0);
    f->cff_global = cff_after(f, strings);
    if (!top.at || cff_find(f, top, 17, v) < 1) return 0;
    f->cff_chars = f->cff + (unsigned)v[0];
    if (cff_find(f, top, 1236, v) >= 1) f->cff_dicts = f->cff + (unsigned)v[0];
    if (cff_find(f, top, 1237, v) >= 1) f->cff_select = f->cff + (unsigned)v[0];
    f->cff_local = cff_subroutines(f, top);
    return ft_u16(f, f->cff_chars) > 0;
}

/* Fonts for Chinese and the like have several sets of subroutines. */
static unsigned cff_local(const Font *f, unsigned g) {
    if (!f->cff_dicts || !f->cff_select) return f->cff_local;
    unsigned s = f->cff_select, which = 0;
    if (ft_u8(f, s) == 0) which = ft_u8(f, s + 1 + g);
    else if (ft_u8(f, s) == 3) {
        unsigned low = 0, high = ft_u16(f, s + 1);
        while (low + 1 < high) {
            unsigned middle = (low + high) / 2;
            if (ft_u16(f, s + 3 + middle * 3) <= g) low = middle;
            else high = middle;
        }
        which = ft_u8(f, s + 5 + low * 3);
    }
    return cff_subroutines(f, cff_entry(f, f->cff_dicts, which));
}

static void font_cubic(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3) {
    float ax = x0 - 2 * x1 + x2, ay = y0 - 2 * y1 + y2, bx = x1 - 2 * x2 + x3, by = y1 - 2 * y2 + y3;
    float a = ax * ax + ay * ay, b = bx * bx + by * by;
    int n = 1 + (int)(1.6f * font_sqrt(font_sqrt(a > b ? a : b)));
    if (n > 24) n = 24;
    float px = x0, py = y0;
    for (int i = 1; i <= n; i++) {
        float t = (float)i / (float)n, u = 1 - t, k0 = u * u * u, k1 = 3 * u * u * t, k2 = 3 * u * t * t, k3 = t * t * t;
        float x = k0 * x0 + k1 * x1 + k2 * x2 + k3 * x3, y = k0 * y0 + k1 * y1 + k2 * y2 + k3 * y3;
        font_line(px, py, x, y);
        px = x;
        py = y;
    }
}

typedef struct {
    const Font *f;
    const float *m;
    unsigned local;
    float s[64], x, y, px, py, sx, sy; /* the numbers; the pen, in font units and pixels; where the outline began */
    int n, hints, started, width_seen, steps, done;
} CffRun;

static void cff_to(CffRun *r, float dx, float dy) {
    r->x += dx;
    r->y += dy;
    r->px = r->m[0] * r->x + r->m[2] * r->y + r->m[4];
    r->py = r->m[1] * r->x + r->m[3] * r->y + r->m[5];
}

static void cff_close(CffRun *r) {
    if (r->started) font_line(r->px, r->py, r->sx, r->sy);
    r->started = 0;
}

static void cff_move(CffRun *r, float dx, float dy) {
    cff_close(r);
    cff_to(r, dx, dy);
    r->sx = r->px;
    r->sy = r->py;
    r->started = 1;
}

static void cff_line(CffRun *r, float dx, float dy) {
    float x = r->px, y = r->py;
    cff_to(r, dx, dy);
    font_line(x, y, r->px, r->py);
}

static void cff_curve(CffRun *r, float a, float b, float c, float d, float e, float g) {
    float p[6], x = r->px, y = r->py;
    cff_to(r, a, b), p[0] = r->px, p[1] = r->py;
    cff_to(r, c, d), p[2] = r->px, p[3] = r->py;
    cff_to(r, e, g), p[4] = r->px, p[5] = r->py;
    font_cubic(x, y, p[0], p[1], p[2], p[3], p[4], p[5]);
}

/* In front of the first numbers there may be the letter's width. */
static int cff_skip_width(CffRun *r, int extra) {
    int skip = !r->width_seen && extra;
    r->width_seen = 1;
    return skip;
}

static void cff_run(CffRun *r, CffPart code, int depth) {
    const Font *f = r->f;
    float *s = r->s;
    for (unsigned p = code.at; p < code.end && !r->done;) {
        if (++r->steps > 40000) { /* (a broken file must not take for ever) */
            r->done = 1;
            return;
        }
        int b = (int)ft_u8(f, p++), i = 0;
        if (b >= 32 || b == 28) {
            float v;
            if (b == 28) v = (float)ft_s16(f, p), p += 2;
            else if (b <= 246) v = (float)(b - 139);
            else if (b <= 250) v = (float)((b - 247) * 256 + (int)ft_u8(f, p++) + 108);
            else if (b <= 254) v = (float)(-(b - 251) * 256 - (int)ft_u8(f, p++) - 108);
            else v = (float)(int)ft_u32(f, p) / 65536.0f, p += 4;
            if (r->n < 64) s[r->n++] = v;
            continue;
        }
        int n = r->n;
        switch (b) {
        case 1: case 3: case 18: case 23:
            cff_skip_width(r, n & 1);
            r->hints += n / 2;
            break;
        case 19: case 20:
            cff_skip_width(r, n & 1);
            r->hints += n / 2;
            p += (unsigned)(r->hints + 7) / 8;
            break;
        case 21:
            i = cff_skip_width(r, n > 2);
            if (n - i >= 2) cff_move(r, s[i], s[i + 1]);
            break;
        case 22: case 4:
            i = cff_skip_width(r, n > 1);
            if (n - i >= 1) cff_move(r, b == 22 ? s[i] : 0, b == 22 ? 0 : s[i]);
            break;
        case 5:
            for (; i + 1 < n; i += 2) cff_line(r, s[i], s[i + 1]);
            break;
        case 6: case 7:
            for (int across = b == 6; i < n; i++, across = !across) cff_line(r, across ? s[i] : 0, across ? 0 : s[i]);
            break;
        case 8: case 24:
            for (; i + 5 < n; i += 6) cff_curve(r, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
            if (b == 24 && i + 1 < n) cff_line(r, s[i], s[i + 1]);
            break;
        case 25:
            for (; i + 7 < n; i += 2) cff_line(r, s[i], s[i + 1]);
            if (i + 5 < n) cff_curve(r, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
            break;
        case 26: case 27: {
            float more = n & 1 ? s[i++] : 0;
            for (; i + 3 < n; i += 4, more = 0) {
                if (b == 26) cff_curve(r, more, s[i], s[i + 1], s[i + 2], 0, s[i + 3]);
                else cff_curve(r, s[i], more, s[i + 1], s[i + 2], s[i + 3], 0);
            }
            break;
        }
        case 30: case 31:
            for (int across = b == 31; i + 3 < n; i += 4, across = !across) {
                float last = n - i == 5 ? s[i + 4] : 0;
                if (across) cff_curve(r, s[i], 0, s[i + 1], s[i + 2], last, s[i + 3]);
                else cff_curve(r, 0, s[i], s[i + 1], s[i + 2], s[i + 3], last);
            }
            break;
        case 10: case 29: {
            unsigned index = b == 10 ? r->local : f->cff_global, count = ft_u16(f, index);
            if (!n || !index || depth > 9) break;
            int which = (int)s[--r->n] + (count < 1240 ? 107 : count < 33900 ? 1131 : 32768);
            if (which >= 0) cff_run(r, cff_entry(f, index, (unsigned)which), depth + 1);
            continue; /* (the numbers stay) */
        }
        case 11: return;
        case 14:
            r->done = 1;
            break;
        case 12:
            b = (int)ft_u8(f, p++);
            if (b == 34 && n >= 7) {
                cff_curve(r, s[0], 0, s[1], s[2], s[3], 0);
                cff_curve(r, s[4], 0, s[5], -s[2], s[6], 0);
            } else if (b == 35 && n >= 12) {
                cff_curve(r, s[0], s[1], s[2], s[3], s[4], s[5]);
                cff_curve(r, s[6], s[7], s[8], s[9], s[10], s[11]);
            } else if (b == 36 && n >= 9) {
                cff_curve(r, s[0], s[1], s[2], s[3], s[4], 0);
                cff_curve(r, s[5], 0, s[6], s[7], s[8], -(s[1] + s[3] + s[7]));
            } else if (b == 37 && n >= 11) {
                float dx = s[0] + s[2] + s[4] + s[6] + s[8], dy = s[1] + s[3] + s[5] + s[7] + s[9];
                int wide = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy);
                cff_curve(r, s[0], s[1], s[2], s[3], s[4], s[5]);
                cff_curve(r, s[6], s[7], s[8], s[9], wide ? s[10] : -dx, wide ? -dy : s[10]);
            }
            break;
        }
        r->n = 0;
    }
}

static void cff_outline(const Font *f, unsigned g, const float m[6]) {
    static CffRun r;
    memset(&r, 0, sizeof(r));
    r.f = f;
    r.m = m;
    r.local = cff_local(f, g);
    cff_run(&r, cff_entry(f, f->cff_chars, g), 0);
    cff_close(&r);
}
